#include "nex/check.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/ownership.hpp"
#include "frontend/detail/syntax_ids.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/parser.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/render.hpp"
#include "names/resolution.hpp"
#include "names/resolve.hpp"
#include "nex/native_path.hpp"
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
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
constexpr std::string_view kUsageLine{
    "usage: nex check [--json] [--max-errors=<n>] [--emit=interface|deps|cfg|instances|ir] "
    "<path>\n"};

// The options. The two that take a value are written up to it.
constexpr std::string_view kJsonOption{"--json"};
constexpr std::string_view kMaxErrorsOption{"--max-errors="};
constexpr std::string_view kEmitOption{"--emit="};

// The printed form that --emit asks for.
enum class Emit : std::uint8_t {
    interface,
    deps,
    cfg,
    instances,
    ir,
};

// The arguments of one check: the path, whether the JSON document is wanted, the most diagnostics
// to report, and the form to print. The path is a view of an argument, so a Request is valid only
// while the arguments it was parsed from are.
struct Request {
    std::string_view path;
    bool json = false;
    std::optional<std::size_t> max_errors;
    std::optional<Emit> emit;
};

// The value of --max-errors: decimal digits only, of a number that std::size_t holds.
[[nodiscard]] constexpr std::optional<std::size_t> count_of(std::string_view text) noexcept {
    std::size_t value = 0;
    const char* const end = std::to_address(text.end());
    const auto [stop, error] = std::from_chars(std::to_address(text.begin()), end, value);
    if (error != std::errc{} || stop != end) {
        return std::nullopt;
    }
    return value;
}

static_assert(count_of("42") == 42U && !count_of("4x") && !count_of(""));

// The value of --emit: the name of a printed form.
[[nodiscard]] constexpr std::optional<Emit> emit_of(std::string_view text) noexcept {
    if (text == "interface") {
        return Emit::interface;
    }
    if (text == "deps") {
        return Emit::deps;
    }
    if (text == "cfg") {
        return Emit::cfg;
    }
    if (text == "instances") {
        return Emit::instances;
    }
    if (text == "ir") {
        return Emit::ir;
    }
    return std::nullopt;
}

// Why the option cannot be taken where it stands: it was given before, or the file was. option is
// the argument up to its '=', if it has one.
[[nodiscard]] std::optional<std::string> misplaced(std::string_view option, bool given,
                                                   bool after_file) {
    const std::string_view name = option.substr(0, option.find('='));
    if (given) {
        return std::format("{} given more than once", name);
    }
    if (after_file) {
        return std::format("{} must come before the file", name);
    }
    return std::nullopt;
}

// Takes one option, an argument that starts with '-', into the request, or gives the reason it
// cannot, as one sentence.
[[nodiscard]] std::expected<void, std::string> take_option(std::string_view argument,
                                                           bool after_file, Request& request) {
    if (argument == kJsonOption) {
        if (auto reason = misplaced(kJsonOption, request.json, after_file)) {
            return std::unexpected(std::move(*reason));
        }
        request.json = true;
    } else if (argument.starts_with(kMaxErrorsOption)) {
        if (auto reason = misplaced(kMaxErrorsOption, request.max_errors.has_value(), after_file)) {
            return std::unexpected(std::move(*reason));
        }
        const std::string_view value = argument.substr(kMaxErrorsOption.size());
        request.max_errors = count_of(value);
        if (!request.max_errors) {
            return std::unexpected(std::format("invalid value for --max-errors: '{}'", value));
        }
    } else if (argument.starts_with(kEmitOption)) {
        if (auto reason = misplaced(kEmitOption, request.emit.has_value(), after_file)) {
            return std::unexpected(std::move(*reason));
        }
        const std::string_view value = argument.substr(kEmitOption.size());
        request.emit = emit_of(value);
        if (!request.emit) {
            return std::unexpected(std::format("invalid value for --emit: '{}'", value));
        }
    } else {
        return std::unexpected(std::format("unknown option '{}'", argument));
    }
    return {};
}

// Parses the arguments after the program name: check, then the options --json,
// --max-errors=<n> and --emit=<form> in any order, each at most once, then the file. --emit and
// --json exclude each other. Any other arrangement fails with the reason, as one sentence.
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
    for (const std::string_view argument : args.subspan(1)) {
        if (argument.starts_with('-')) {
            if (auto taken = take_option(argument, path.has_value(), request); !taken) {
                return std::unexpected(std::move(taken.error()));
            }
        } else if (path) {
            return std::unexpected("more than one file given");
        } else {
            path = argument;
        }
    }
    if (request.emit && request.json) {
        return std::unexpected("--emit cannot be used with --json");
    }
    if (!path) {
        return std::unexpected("missing file");
    }
    request.path = *path;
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

// What parsing every module of a package gave: the trees, and the lexical and syntax diagnostics in
// module order.
struct ParsedPackage {
    std::vector<names::ParsedModule> modules;
    std::vector<Diagnostic> diagnostics;
};

// Parses every module: at most max_errors diagnostics of each file and then the parser's note, each
// file in ascending order of offset.
[[nodiscard]] ParsedPackage parse_modules(const LoadedPackage& package, std::size_t max_errors) {
    ParsedPackage all;
    all.modules.reserve(package.modules.size());
    for (const LoadedModule& loaded : package.modules) {
        std::expected<ParseResult, SourceError> parsed =
            parse(package.map, loaded.file, max_errors);
        // Cannot happen: parse fails only for a stale or invalid FileId, and the map holds this
        // one.
        if (!parsed) {
            all.diagnostics.push_back(cannot_read(loaded.path, to_string(parsed.error())));
            continue;
        }
        std::ranges::move(parsed->diagnostics, std::back_inserter(all.diagnostics));
        all.modules.push_back(
            names::ParsedModule{.path = loaded.path, .tree = std::move(parsed->tree)});
    }
    return all;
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

// A run that printed a form.
[[nodiscard]] CheckRun printed(std::string text) {
    return CheckRun{.status = 0, .out = std::move(text), .err = {}};
}

// A run that a fault of this compiler ended, and not one of the package.
[[nodiscard]] CheckRun internal_error(std::string_view problem) {
    return CheckRun{.status = kInternalStatus,
                    .out = {},
                    .err = std::format("nex: internal error: {}\n", problem)};
}

// The control-flow graphs of a package with no error. One that does not verify is a fault of this
// compiler, and not of the package.
[[nodiscard]] CheckRun emit_graphs(const SourceMap& map, const names::Package& package,
                                   const names::Resolution& resolution,
                                   const analysis::Analysis& analysis) {
    const analysis::flow::GraphSet graphs =
        analysis::flow::build_graphs(map, package, resolution, analysis);
    std::expected<std::string, std::string> text =
        analysis::flow::emit_cfg(graphs, map, resolution, analysis.types);
    if (!text) {
        return internal_error(text.error());
    }
    return printed(std::move(*text));
}

// The typed IR of what is lowered. Each function that is not lowered yet is an error, and the IR of
// the others is printed beside the errors.
[[nodiscard]] CheckRun emit_ir(const SourceMap& map, const names::Package& package,
                               const names::Resolution& resolution,
                               const analysis::Analysis& analysis, std::size_t max_errors) {
    const std::expected<lower::Lowered, std::string> lowered =
        lower::lower(map, package, resolution, analysis, {.max_diagnostics = max_errors});
    if (!lowered) {
        return internal_error(lowered.error());
    }
    CheckRun run = finish(map, lowered->diagnostics, false);
    run.out = ir::print(lowered->module);
    return run;
}

// The declared interface, where each signature says the origin that was checked, written or not.
[[nodiscard]] CheckRun emit_interface(const SourceMap& map, const names::Package& package,
                                      const names::Resolution& resolution,
                                      const analysis::Analysis& analysis) {
    const names::Queries queries{map, package, resolution};
    const auto origin_of = [&](names::ModuleId module,
                               names::SymbolSite site) -> std::optional<names::PrintedOrigin> {
        std::optional<names::SymbolId> symbol;
        if (const auto* fn = std::get_if<FnId>(&site)) {
            if (const auto signature = queries.function(module, *fn)) {
                symbol = signature->symbol;
            }
        } else {
            symbol = queries.declared(module, names::SymbolKind::method, site);
        }
        const auto found = symbol ? analysis.origins.find(*symbol) : analysis.origins.end();
        if (found == analysis.origins.end()) {
            return std::nullopt;
        }
        return names::PrintedOrigin{.parameter = found->second.parameter,
                                    .self = found->second.self};
    };
    return printed(names::render_interface(map, package, resolution, origin_of));
}

// The printed form that --emit asks for, of a package with no error.
[[nodiscard]] CheckRun emit_form(Emit form, const SourceMap& map, const names::Package& package,
                                 const names::Resolution& resolution,
                                 const analysis::Analysis& analysis, std::size_t max_errors) {
    switch (form) {
        case Emit::interface:
            return emit_interface(map, package, resolution, analysis);
        case Emit::deps:
            return printed(names::render_dependencies(package, resolution));
        case Emit::cfg:
            return emit_graphs(map, package, resolution, analysis);
        case Emit::instances:
            return printed(analysis::render_instances(analysis, resolution));
        case Emit::ir:
            return emit_ir(map, package, resolution, analysis, max_errors);
    }
    std::unreachable();
}

// The names of a package whose files all parsed, then its types when the names have no error, and
// then its ownership when the types have none. The limit on diagnostics is one for the package. A
// printed form replaces the diagnostics only when there is no error.
[[nodiscard]] CheckRun check_semantics(const LoadedPackage& loaded,
                                       std::vector<names::ParsedModule> modules,
                                       const Request& request, std::size_t max_errors) {
    const names::Package package = names::make_package(std::move(modules), loaded.standalone);
    const names::Resolution resolution = names::resolve(loaded.map, package, max_errors);
    if (has_error(resolution.diagnostics)) {
        return finish(loaded.map, resolution.diagnostics, request.json);
    }
    analysis::Options options;
    options.max_diagnostics = max_errors;
    options.keep_constants = request.emit == Emit::ir;
    const analysis::Analysis analysis = analysis::analyze(loaded.map, package, resolution, options);
    if (has_error(analysis.diagnostics)) {
        return finish(loaded.map, analysis.diagnostics, request.json);
    }
    const std::expected<std::vector<Diagnostic>, std::string> owned =
        analysis::ownership::check(loaded.map, package, resolution, analysis, max_errors);
    if (!owned) {
        return internal_error(owned.error());
    }
    if (has_error(*owned)) {
        return finish(loaded.map, *owned, request.json);
    }
    if (request.emit) {
        return emit_form(*request.emit, loaded.map, package, resolution, analysis, max_errors);
    }
    return finish(loaded.map, analysis.diagnostics, request.json);
}

// Every stage: what reading the package reported, or else what parsing its modules did, or else
// what resolving its names did, or else what checking its types did, or else what checking its
// ownership did.
[[nodiscard]] CheckRun check_package(const LoadedPackage& package, const Request& request) {
    if (!package.diagnostics.empty()) {
        return finish(package.map, package.diagnostics, request.json);
    }
    const std::size_t max_errors = request.max_errors.value_or(kDefaultMaxDiagnostics);
    ParsedPackage parsed = parse_modules(package, max_errors);
    if (!parsed.diagnostics.empty()) {
        return finish(package.map, parsed.diagnostics, request.json);
    }
    return check_semantics(package, std::move(parsed.modules), request, max_errors);
}

}  // namespace

CheckRun run_check(std::span<const std::string_view> args, std::uintmax_t limit) {
    const std::expected<Request, std::string> request = parse_request(args);
    if (!request) {
        return CheckRun{.status = kUsageStatus,
                        .out = {},
                        .err = std::format("nex: {}\n{}", request.error(), kUsageLine)};
    }
    return check_package(load_path(request->path, limit), *request);
}

CheckRun check_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size,
                      std::uintmax_t limit, bool json) {
    return check_package(load_stream(path, input, measured_size, limit),
                         Request{.path = path, .json = json, .max_errors = {}, .emit = {}});
}

}  // namespace nex
