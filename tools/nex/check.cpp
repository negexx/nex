#include "nex/check.hpp"

#include "frontend/diagnostic_list.hpp"
#include "frontend/parser.hpp"
#include "nex/native_path.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <istream>
#include <memory>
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

// The reason of an NX0001 for a file that ended before its measured size and left no system reason.
constexpr std::string_view kEndedEarlyReason{"the file ended before its measured size"};

// The last line of every usage error.
constexpr std::string_view kUsageLine{"usage: nex check [--json] [--max-errors=<n>] <file>\n"};

// The option that sets the most diagnostics to report, up to its value.
constexpr std::string_view kMaxErrorsOption{"--max-errors="};

// The bytes asked of the stream at a time. A read stops at most one chunk beyond the limit.
constexpr std::size_t kChunkBytes = 64UZ * 1024UZ;

// The arguments of one check: the file, whether the JSON document is wanted, and the most
// diagnostics to report. The path is a view of an argument, so a Request is valid only while the
// arguments it was parsed from are.
struct Request {
    std::string_view path;
    bool json = false;
    std::size_t max_errors = kDefaultMaxDiagnostics;
};

// The value of --max-errors: decimal digits only, of a number that std::size_t holds.
[[nodiscard]] std::optional<std::size_t> count_of(std::string_view text) noexcept {
    std::size_t value = 0;
    const char* const end = std::to_address(text.end());
    const auto [stop, error] = std::from_chars(std::to_address(text.begin()), end, value);
    if (error != std::errc{} || stop != end) {
        return std::nullopt;
    }
    return value;
}

// Parses the arguments after the program name: check, then the options --json and
// --max-errors=<n> in either order, each at most once, then the file. Any other arrangement fails
// with the reason, as one sentence.
[[nodiscard]] std::expected<Request, std::string>
parse_request(std::span<const std::string_view> args) {
    if (args.empty()) {
        return std::unexpected("missing command");
    }
    if (args.front() != "check") {
        return std::unexpected(std::format("unknown command '{}'", args.front()));
    }
    Request request;
    std::optional<std::string_view> path;
    std::optional<std::size_t> max_errors;
    for (const std::string_view argument : args.subspan(1)) {
        if (argument == "--json") {
            if (request.json) {
                return std::unexpected("--json given more than once");
            }
            if (path) {
                return std::unexpected("--json must come before the file");
            }
            request.json = true;
        } else if (argument.starts_with(kMaxErrorsOption)) {
            if (max_errors) {
                return std::unexpected("--max-errors given more than once");
            }
            if (path) {
                return std::unexpected("--max-errors must come before the file");
            }
            const std::string_view value = argument.substr(kMaxErrorsOption.size());
            max_errors = count_of(value);
            if (!max_errors) {
                return std::unexpected(std::format("invalid value for --max-errors: '{}'", value));
            }
        } else if (argument.starts_with('-')) {
            return std::unexpected(std::format("unknown option '{}'", argument));
        } else if (path) {
            return std::unexpected("more than one file given");
        } else {
            path = argument;
        }
    }
    if (!path) {
        return std::unexpected("missing file");
    }
    request.path = *path;
    request.max_errors = max_errors.value_or(kDefaultMaxDiagnostics);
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

// Checks the text of an open file whose size was measured as size bytes: a file larger than limit
// bytes is reported without being read, and the text of one that is read is parsed, so its
// diagnostics are the lexical and syntax diagnostics of the parser, in ascending order of offset,
// at most max_errors of them and then the parser's note.
[[nodiscard]] CheckedFile check_text(std::string_view path, std::istream& input,
                                     std::uintmax_t size, std::uintmax_t limit,
                                     std::size_t max_errors) {
    CheckedFile checked;
    if (size > limit) {
        checked.diagnostics.push_back(too_large(path, size, limit));
        return checked;
    }
    std::expected<std::string, ReadError> text = read_bounded(input, size, limit);
    if (!text) {
        checked.diagnostics.push_back(read_failure(path, text.error(), limit));
        return checked;
    }
    // A caller may set a limit above the offset bound, so enforce that bound before the text is
    // indexed.
    const std::size_t text_size = text->size();
    if (auto oversized = too_large_diagnostic(path, text_size)) {
        checked.diagnostics.push_back(std::move(*oversized));
        return checked;
    }
    const std::expected<FileId, SourceError> id =
        checked.map.add(std::string(path), std::move(*text));
    if (!id) {
        checked.diagnostics.push_back(too_large(path, text_size, kSourceSizeLimit));
        return checked;
    }
    std::expected<ParseResult, SourceError> parsed = parse(checked.map, *id, max_errors);
    // Cannot happen: parse fails only for a stale or invalid FileId, and id was just added.
    if (!parsed) {
        checked.diagnostics.push_back(cannot_read(path, to_string(parsed.error())));
        return checked;
    }
    checked.diagnostics = std::move(parsed->diagnostics);
    return checked;
}

// Reads the file and checks its text. Only a regular file is opened, and a
// file larger than limit bytes is reported without being read.
[[nodiscard]] CheckedFile check_file(std::string_view path, std::uintmax_t limit,
                                     std::size_t max_errors) {
    CheckedFile checked;
    const std::expected<fs::path, std::error_code> file = native_path(path);
    if (!file) {
        checked.diagnostics.push_back(cannot_read(path, file.error().message()));
        return checked;
    }
    std::error_code error;
    const fs::file_status status = fs::status(*file, error);
    if (error) {
        checked.diagnostics.push_back(cannot_read(path, error.message()));
        return checked;
    }
    if (status.type() == fs::file_type::directory) {
        const std::error_code reason = std::make_error_code(std::errc::is_a_directory);
        checked.diagnostics.push_back(cannot_read(path, reason.message()));
        return checked;
    }
    // Advisory: a device, a FIFO or a socket is not opened, because opening a FIFO can block and a
    // device has no size to check against the limit. A file that is replaced by one between this
    // check and the open is not covered.
    if (status.type() != fs::file_type::regular && status.type() != fs::file_type::not_found) {
        checked.diagnostics.push_back(cannot_read(path, "not a regular file"));
        return checked;
    }
    errno = 0;
    std::ifstream input{*file, std::ios::binary};
    if (!input.is_open()) {
        checked.diagnostics.push_back(cannot_read(path, last_error().message()));
        return checked;
    }
    const std::expected<std::uintmax_t, std::error_code> size = stream_size(input);
    if (!size) {
        checked.diagnostics.push_back(cannot_read(path, size.error().message()));
        return checked;
    }
    return check_text(path, input, *size, limit, max_errors);
}

[[nodiscard]] constexpr bool has_error(std::span<const Diagnostic> diagnostics) noexcept {
    return std::ranges::any_of(diagnostics, [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

// The status and the streams of a finished check: the JSON document on standard output, or the text
// on standard error.
[[nodiscard]] CheckRun finish(const CheckedFile& checked, bool json) {
    CheckRun run{
        .status = has_error(checked.diagnostics) ? kDiagnosticStatus : 0, .out = {}, .err = {}};
    if (json) {
        run.out = render_json(checked.map, checked.diagnostics);
    } else {
        run.err = render_text(checked.map, checked.diagnostics);
    }
    return run;
}

}  // namespace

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

CheckRun run_check(std::span<const std::string_view> args, std::uintmax_t limit) {
    const std::expected<Request, std::string> request = parse_request(args);
    if (!request) {
        return CheckRun{.status = kUsageStatus,
                        .out = {},
                        .err = std::format("nex: {}\n{}", request.error(), kUsageLine)};
    }
    return finish(check_file(request->path, limit, request->max_errors), request->json);
}

CheckRun check_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size,
                      std::uintmax_t limit, bool json) {
    return finish(check_text(path, input, measured_size, limit, kDefaultMaxDiagnostics), json);
}

std::optional<Diagnostic> too_large_diagnostic(std::string_view path, std::uintmax_t size) {
    if (fits_in_offsets(size)) {
        return std::nullopt;
    }
    return too_large(path, size, kSourceSizeLimit);
}

}  // namespace nex
