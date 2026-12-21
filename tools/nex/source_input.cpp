#include "nex/source_input.hpp"

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <istream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The reason of an NX0001 for a file that ended before its measured size and left no system reason.
constexpr std::string_view kEndedEarlyReason{"the file ended before its measured size"};

// The bytes asked of the stream at a time. A read stops at most one chunk beyond the limit.
constexpr std::size_t kChunkBytes = 64UZ * 1024UZ;

// The NX0002 diagnostic for a file whose text is size bytes or more, against a limit of limit
// bytes. The size is the measured size of the file, or the bytes read when the limit was passed.
[[nodiscard]] Diagnostic too_large(std::string_view path, std::uintmax_t size,
                                   std::uintmax_t limit) {
    return Diagnostic{
        .code = codes::kSourceTooLarge,
        .severity = Severity::error,
        .message = std::format("{} is too large: {} bytes, the limit is {}", path, size, limit),
        .primary = PathOnly{.path = std::string(path)},
        .related = {},
        .help = std::nullopt,
    };
}

// The reason of the last failed stream operation, as the C library recorded it in errno. Each
// operation that can fail clears errno first, so a value from earlier is never reported.
[[nodiscard]] std::error_code last_error() noexcept {
    const int code = errno;
    if (code == 0) {
        return std::make_error_code(std::errc::io_error);
    }
    return std::error_code{code, std::generic_category()};
}

// The size of an open file in bytes, found by seeking to its end and back, or the reason the
// seek failed. The size comes from the stream, not from std::filesystem::file_size, whose MSVC
// implementation trips clang-analyzer's enum range check.
[[nodiscard]] std::expected<std::uintmax_t, std::error_code> stream_size(std::ifstream& input) {
    errno = 0;
    input.seekg(0, std::ios::end);
    const std::streamoff end = input.tellg();
    if (!input || end < 0) {
        return std::unexpected(last_error());
    }
    errno = 0;
    input.seekg(0, std::ios::beg);
    if (!input) {
        return std::unexpected(last_error());
    }
    return static_cast<std::uintmax_t>(end);
}

// The NX0001 or NX0002 diagnostic for a read that did not give the text.
[[nodiscard]] Diagnostic read_failure(std::string_view path, const ReadError& error,
                                      std::uintmax_t limit) {
    if (const auto* too_big = std::get_if<TextTooLarge>(&error)) {
        return too_large(path, too_big->size, limit);
    }
    if (std::holds_alternative<TextEndedEarly>(error)) {
        return cannot_read(path, kEndedEarlyReason);
    }
    return cannot_read(path, std::get<std::error_code>(error).message());
}

}  // namespace

std::expected<std::string, Diagnostic> read_text_bytes(std::string_view path, std::istream& input,
                                                       std::uintmax_t size, std::uintmax_t limit) {
    if (size > limit) {
        return std::unexpected(too_large(path, size, limit));
    }
    std::expected<std::string, ReadError> text = read_bounded(input, size, limit);
    if (!text) {
        return std::unexpected(read_failure(path, text.error(), limit));
    }
    return std::move(*text);
}

std::expected<FileId, Diagnostic> add_text(std::string_view path, std::string text,
                                           SourceMap& map) {
    // A caller may set a limit above the offset bound, so enforce that bound before the text is
    // indexed.
    const std::size_t text_size = text.size();
    if (auto oversized = too_large_diagnostic(path, text_size)) {
        return std::unexpected(std::move(*oversized));
    }
    const std::expected<FileId, SourceError> id = map.add(std::string(path), std::move(text));
    if (!id) {
        return std::unexpected(too_large(path, text_size, kSourceSizeLimit));
    }
    return *id;
}

std::expected<FileId, Diagnostic> read_text(std::string_view path, std::istream& input,
                                            std::uintmax_t size, std::uintmax_t limit,
                                            SourceMap& map) {
    std::expected<std::string, Diagnostic> text = read_text_bytes(path, input, size, limit);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    return add_text(path, std::move(*text), map);
}

std::expected<std::uintmax_t, Diagnostic> open_source(std::string_view path, const fs::path& file,
                                                      std::ifstream& input) {
    std::error_code error;
    const fs::file_status status = fs::status(file, error);
    if (error) {
        return std::unexpected(cannot_read(path, error.message()));
    }
    if (status.type() == fs::file_type::directory) {
        const std::error_code reason = std::make_error_code(std::errc::is_a_directory);
        return std::unexpected(cannot_read(path, reason.message()));
    }
    // Advisory: a device, a FIFO or a socket is not opened, because opening a FIFO can block and a
    // device has no size to check against the limit. A file that is replaced by one between this
    // check and the open is not covered.
    if (status.type() != fs::file_type::regular && status.type() != fs::file_type::not_found) {
        return std::unexpected(cannot_read(path, "not a regular file"));
    }
    errno = 0;
    input.open(file, std::ios::binary);
    if (!input.is_open()) {
        return std::unexpected(cannot_read(path, last_error().message()));
    }
    const std::expected<std::uintmax_t, std::error_code> size = stream_size(input);
    if (!size) {
        return std::unexpected(cannot_read(path, size.error().message()));
    }
    return *size;
}

std::expected<FileId, Diagnostic> read_source(std::string_view path, const fs::path& file,
                                              std::uintmax_t limit, SourceMap& map) {
    std::ifstream input;
    std::expected<std::uintmax_t, Diagnostic> size = open_source(path, file, input);
    if (!size) {
        return std::unexpected(std::move(size.error()));
    }
    return read_text(path, input, *size, limit, map);
}

Diagnostic cannot_read(std::string_view path, std::string_view reason) {
    return Diagnostic{
        .code = codes::kCannotReadFile,
        .severity = Severity::error,
        .message = std::format("cannot read {}: {}", path, reason),
        .primary = PathOnly{.path = std::string(path)},
        .related = {},
        .help = std::nullopt,
    };
}

std::expected<std::string, ReadError>
read_bounded(std::istream& input, std::uintmax_t expected_size, std::uintmax_t limit) {
    std::string text;
    // The size is a hint. A stream may shrink or grow, and an over-limit hint is untrusted.
    if (expected_size <= limit && fits_in_offsets(expected_size)) {
        text.reserve(expected_size);
    }
    std::array<char, kChunkBytes> chunk{};
    while (input) {
        errno = 0;
        input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::uintmax_t>(input.gcount());
        const std::uintmax_t held = text.size();
        // held never exceeds limit, so limit - held cannot wrap. A chunk that would pass the limit
        // is discarded, so the text kept never exceeds the limit.
        if (got > limit - held) {
            return std::unexpected(ReadError{TextTooLarge{.size = held + got}});
        }
        text.append(chunk.data(), static_cast<std::size_t>(got));
    }
    if (input.bad()) {
        return std::unexpected(ReadError{last_error()});
    }
    // A short read that sets eofbit and failbit but not badbit is what the MSVC file buffer does
    // after an I/O error, such as a locked byte range, so only the size tells it from the end of
    // the file. The reason is the one the C library recorded, or a fixed text when it recorded
    // none.
    if (text.size() < expected_size) {
        if (errno != 0) {
            return std::unexpected(ReadError{last_error()});
        }
        return std::unexpected(
            ReadError{TextEndedEarly{.size = text.size(), .expected_size = expected_size}});
    }
    return text;
}

std::optional<Diagnostic> too_large_diagnostic(std::string_view path, std::uintmax_t size) {
    if (fits_in_offsets(size)) {
        return std::nullopt;
    }
    return too_large(path, size, kSourceSizeLimit);
}

}  // namespace nex
