#include "nex/check.hpp"

#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"
#include "support/utf8.hpp"

#include <algorithm>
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
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The exit status for a diagnostic with severity error, and for a usage error.
constexpr int kDiagnosticStatus = 1;
constexpr int kUsageStatus = 2;

// The last line of every usage error.
constexpr std::string_view kUsageLine{"usage: nex check [--json] <file>\n"};

// The arguments of one check: the file, and whether the JSON document is wanted.
struct Request {
    std::string path;
    bool json = false;
};

// Parses the arguments after the program name: check, then --json or nothing, then the file. Any
// other arrangement fails with the reason, as one sentence.
[[nodiscard]] std::expected<Request, std::string>
parse_request(std::span<const std::string_view> args) {
    if (args.empty()) {
        return std::unexpected(std::string{"missing command"});
    }
    if (args.front() != "check") {
        return std::unexpected(std::format("unknown command '{}'", args.front()));
    }
    Request request;
    std::optional<std::string_view> path;
    for (const std::string_view argument : args.subspan(1)) {
        if (argument == "--json") {
            if (request.json) {
                return std::unexpected(std::string{"--json given more than once"});
            }
            if (path) {
                return std::unexpected(std::string{"--json must come before the file"});
            }
            request.json = true;
        } else if (argument.starts_with('-')) {
            return std::unexpected(std::format("unknown option '{}'", argument));
        } else if (path) {
            return std::unexpected(std::string{"more than one file given"});
        } else {
            path = argument;
        }
    }
    if (!path) {
        return std::unexpected(std::string{"missing file"});
    }
    request.path = std::string(*path);
    return request;
}

// The NX0001 diagnostic for a file that cannot be read, with the reason: the system's, or
// "not a regular file".
[[nodiscard]] Diagnostic cannot_read(std::string_view path, std::string_view reason) {
    return Diagnostic{
        .code = codes::kCannotReadFile,
        .severity = Severity::error,
        .message = std::format("cannot read {}: {}", path, reason),
        .primary = PathOnly{.path = std::string(path)},
        .related = {},
        .help = std::nullopt,
    };
}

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

// The NX0101 diagnostic for the lead byte of an ill-formed sequence: a range of one byte.
[[nodiscard]] Diagnostic malformed_utf8(FileId file, std::size_t offset) {
    const auto begin = static_cast<std::uint32_t>(offset);
    return Diagnostic{
        .code = codes::kMalformedToken,
        .severity = Severity::error,
        .message = "invalid UTF-8 byte sequence",
        .primary = Span{.file = file, .begin = begin, .end = begin + 1U},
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

// What the check of one file found: the source map that holds its text, and the diagnostics.
struct CheckedFile {
    SourceMap map;
    std::vector<Diagnostic> diagnostics;
};

// Reads the file and checks that its text is valid UTF-8. Only a regular file is opened, and a
// file larger than limit bytes is reported without being read.
[[nodiscard]] CheckedFile check_file(std::string_view path, std::uintmax_t limit) {
    CheckedFile checked;
    const fs::path file{path};
    std::error_code error;
    const fs::file_status status = fs::status(file, error);
    if (error) {
        checked.diagnostics.push_back(cannot_read(path, error.message()));
        return checked;
    }
    if (status.type() == fs::file_type::directory) {
        const std::error_code reason = std::make_error_code(std::errc::is_a_directory);
        checked.diagnostics.push_back(cannot_read(path, reason.message()));
        return checked;
    }
    // A device, a FIFO or a socket is never opened: opening a FIFO can block, and a device has no
    // size to check against the limit.
    if (status.type() != fs::file_type::regular && status.type() != fs::file_type::not_found) {
        checked.diagnostics.push_back(cannot_read(path, "not a regular file"));
        return checked;
    }
    errno = 0;
    std::ifstream input{file, std::ios::binary};
    if (!input.is_open()) {
        checked.diagnostics.push_back(cannot_read(path, last_error().message()));
        return checked;
    }
    const std::expected<std::uintmax_t, std::error_code> size = stream_size(input);
    if (!size) {
        checked.diagnostics.push_back(cannot_read(path, size.error().message()));
        return checked;
    }
    if (*size > limit) {
        checked.diagnostics.push_back(too_large(path, *size, limit));
        return checked;
    }
    std::expected<std::string, ReadError> text = read_bounded(input, limit);
    if (!text) {
        if (const auto* too_big = std::get_if<TextTooLarge>(&text.error())) {
            checked.diagnostics.push_back(too_large(path, too_big->size, limit));
        } else {
            const std::error_code& io_error = std::get<std::error_code>(text.error());
            checked.diagnostics.push_back(cannot_read(path, io_error.message()));
        }
        return checked;
    }
    const std::optional<std::size_t> invalid = first_invalid_utf8(*text);
    const std::size_t text_size = text->size();
    const std::expected<FileId, SourceError> id =
        checked.map.add(std::string(path), std::move(*text));
    if (!id) {
        // Only a text too large for 32-bit offsets fails here: the file grew after its size was
        // read.
        checked.diagnostics.push_back(too_large(path, text_size, kSourceSizeLimit));
        return checked;
    }
    if (invalid) {
        checked.diagnostics.push_back(malformed_utf8(*id, *invalid));
    }
    return checked;
}

[[nodiscard]] bool has_error(std::span<const Diagnostic> diagnostics) noexcept {
    return std::ranges::any_of(diagnostics, [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

}  // namespace

std::expected<std::string, ReadError> read_bounded(std::istream& input, std::uintmax_t limit) {
    std::string text;
    std::array<char, 64UZ * 1024UZ> chunk{};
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
    return text;
}

CheckRun run_check(std::span<const std::string_view> args, std::uintmax_t limit) {
    const std::expected<Request, std::string> request = parse_request(args);
    if (!request) {
        return CheckRun{.status = kUsageStatus,
                        .out = {},
                        .err = std::format("nex: {}\n{}", request.error(), kUsageLine)};
    }
    const CheckedFile checked = check_file(request->path, limit);
    CheckRun run{
        .status = has_error(checked.diagnostics) ? kDiagnosticStatus : 0, .out = {}, .err = {}};
    if (request->json) {
        run.out = render_json(checked.map, checked.diagnostics);
    } else {
        run.err = render_text(checked.map, checked.diagnostics);
    }
    return run;
}

std::optional<Diagnostic> too_large_diagnostic(std::string_view path, std::uintmax_t size) {
    if (fits_in_offsets(size)) {
        return std::nullopt;
    }
    return too_large(path, size, kSourceSizeLimit);
}

}  // namespace nex
