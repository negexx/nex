#include "nex/check.hpp"

#include "frontend/diagnostic_list.hpp"
#include "frontend/parser.hpp"
#include "nex/native_path.hpp"
#include "nex/package_load.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <iosfwd>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The exit status for a diagnostic with severity error, and for a usage error.
constexpr int kDiagnosticStatus = 1;
constexpr int kUsageStatus = 2;

// The last line of every usage error.
constexpr std::string_view kUsageLine{"usage: nex check [--json] [--max-errors=<n>] <file>\n"};

// The option that sets the most diagnostics to report, up to its value.
constexpr std::string_view kMaxErrorsOption{"--max-errors="};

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

// The package that the path names: a directory is a package, and anything else is one file on its
// own, so that a path that does not exist is NX0001.
[[nodiscard]] LoadedPackage load_path(std::string_view path, std::uintmax_t limit) {
    if (const std::expected<fs::path, std::error_code> native = native_path(path)) {
        std::error_code error;
        if (fs::is_directory(*native, error)) {
            return load_directory(path, *native, limit);
        }
    }
    return load_file(path, limit);
}

// The lexical and syntax diagnostics of every module, in module order: at most max_errors of each
// file and then the parser's note, each file in ascending order of offset.
[[nodiscard]] std::vector<Diagnostic> parse_modules(const LoadedPackage& package,
                                                    std::size_t max_errors) {
    std::vector<Diagnostic> diagnostics;
    for (const LoadedModule& loaded : package.modules) {
        std::expected<ParseResult, SourceError> parsed =
            parse(package.map, loaded.file, max_errors);
        // Cannot happen: parse fails only for a stale or invalid FileId, and the map holds this
        // one.
        if (!parsed) {
            diagnostics.push_back(cannot_read(loaded.path, to_string(parsed.error())));
            continue;
        }
        std::ranges::move(parsed->diagnostics, std::back_inserter(diagnostics));
    }
    return diagnostics;
}

[[nodiscard]] constexpr bool has_error(std::span<const Diagnostic> diagnostics) noexcept {
    return std::ranges::any_of(diagnostics, [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

// The status and the streams of a finished check: the JSON document on standard output, or the text
// on standard error.
[[nodiscard]] CheckRun finish(const SourceMap& map, std::span<const Diagnostic> diagnostics,
                              bool json) {
    CheckRun run{.status = has_error(diagnostics) ? kDiagnosticStatus : 0, .out = {}, .err = {}};
    if (json) {
        run.out = render_json(map, diagnostics);
    } else {
        run.err = render_text(map, diagnostics);
    }
    return run;
}

// Stages 1 and 2: what reading the package reported, or else what parsing its modules did.
[[nodiscard]] CheckRun check_package(const LoadedPackage& package, bool json,
                                     std::size_t max_errors) {
    if (!package.diagnostics.empty()) {
        return finish(package.map, package.diagnostics, json);
    }
    return finish(package.map, parse_modules(package, max_errors), json);
}

}  // namespace

CheckRun run_check(std::span<const std::string_view> args, std::uintmax_t limit) {
    const std::expected<Request, std::string> request = parse_request(args);
    if (!request) {
        return CheckRun{.status = kUsageStatus,
                        .out = {},
                        .err = std::format("nex: {}\n{}", request.error(), kUsageLine)};
    }
    return check_package(load_path(request->path, limit), request->json, request->max_errors);
}

CheckRun check_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size,
                      std::uintmax_t limit, bool json) {
    return check_package(load_stream(path, input, measured_size, limit), json,
                         kDefaultMaxDiagnostics);
}

}  // namespace nex
