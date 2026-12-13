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
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The largest byte offset: a file of this size or smaller is addressed by 32-bit offsets.
constexpr std::uintmax_t kMaxOffset = std::numeric_limits<std::uint32_t>::max();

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

// The NX0001 diagnostic for a file that cannot be read, with the reason the system gave.
[[nodiscard]] Diagnostic cannot_read(std::string_view path, const std::error_code& reason) {
    return Diagnostic{
        .code = codes::kCannotReadFile,
        .severity = Severity::error,
        .message = std::format("cannot read {}: {}", path, reason.message()),
        .primary = PathOnly{.path = std::string(path)},
        .related = {},
        .help = std::nullopt,
    };
}

// The NX0002 diagnostic for a file of size bytes that a 32-bit offset cannot address.
[[nodiscard]] Diagnostic too_large(std::string_view path, std::uintmax_t size) {
    return Diagnostic{
        .code = codes::kSourceTooLarge,
        .severity = Severity::error,
        .message =
            std::format("{} is too large: {} bytes, the limit is {}", path, size, kMaxOffset),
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

// The reason of the last failed stream operation, as the C library recorded it in errno.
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
    input.seekg(0, std::ios::end);
    const std::streamoff end = input.tellg();
    input.seekg(0, std::ios::beg);
    if (!input || end < 0) {
        return std::unexpected(last_error());
    }
    return static_cast<std::uintmax_t>(end);
}

// The bytes of an open file from its start, read in binary, or the reason the read failed.
[[nodiscard]] std::expected<std::string, std::error_code> read_stream(std::ifstream& input) {
    std::string text;
    std::array<char, 64UZ * 1024UZ> chunk{};
    while (input) {
        input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        text.append(chunk.data(), static_cast<std::size_t>(input.gcount()));
    }
    if (input.bad()) {
        return std::unexpected(last_error());
    }
    return text;
}

// What the check of one file found: the source map that holds its text, and the diagnostics.
struct CheckedFile {
    SourceMap map;
    std::vector<Diagnostic> diagnostics;
};

// Reads the file and checks that its text is valid UTF-8. A file that is too large is not read.
[[nodiscard]] CheckedFile check_file(std::string_view path) {
    CheckedFile checked;
    const fs::path file{path};
    std::error_code error;
    if (fs::is_directory(file, error)) {
        const std::error_code reason = std::make_error_code(std::errc::is_a_directory);
        checked.diagnostics.push_back(cannot_read(path, reason));
        return checked;
    }
    if (error) {
        checked.diagnostics.push_back(cannot_read(path, error));
        return checked;
    }
    std::ifstream input{file, std::ios::binary};
    if (!input.is_open()) {
        checked.diagnostics.push_back(cannot_read(path, last_error()));
        return checked;
    }
    const std::expected<std::uintmax_t, std::error_code> size = stream_size(input);
    if (!size) {
        checked.diagnostics.push_back(cannot_read(path, size.error()));
        return checked;
    }
    if (std::optional<Diagnostic> too_big = too_large_diagnostic(path, *size)) {
        checked.diagnostics.push_back(*std::move(too_big));
        return checked;
    }
    std::expected<std::string, std::error_code> text = read_stream(input);
    if (!text) {
        checked.diagnostics.push_back(cannot_read(path, text.error()));
        return checked;
    }
    const std::optional<std::size_t> invalid = first_invalid_utf8(*text);
    const std::size_t text_size = text->size();
    const std::expected<FileId, SourceError> id =
        checked.map.add(std::string(path), std::move(*text));
    if (!id) {
        // Only a text too large for 32-bit offsets fails here: the file grew after its size was
        // read.
        checked.diagnostics.push_back(too_large(path, text_size));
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

CheckRun run_check(std::span<const std::string_view> args) {
    const std::expected<Request, std::string> request = parse_request(args);
    if (!request) {
        return CheckRun{.status = kUsageStatus,
                        .out = {},
                        .err = std::format("nex: {}\n{}", request.error(), kUsageLine)};
    }
    const CheckedFile checked = check_file(request->path);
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
    return too_large(path, size);
}

}  // namespace nex
