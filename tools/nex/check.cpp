#include "nex/check.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "frontend/detail/syntax_ids.hpp"
#include "frontend/diagnostic_list.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/render.hpp"
#include "names/resolution.hpp"
#include "nex/package_load.hpp"
#include "nex/pipeline.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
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

// The exit status for a usage error.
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

// A run that printed a form.
[[nodiscard]] CheckRun printed(std::string text) {
    return CheckRun{.status = 0, .out = std::move(text), .err = {}};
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
        if (symbol && analysis::says_static(analysis, *symbol)) {
            return names::PrintedOrigin{.static_data = true};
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
            return printed(names::render_dependencies(package, resolution, analysis.impl_edges));
        case Emit::cfg:
            return emit_graphs(map, package, resolution, analysis);
        case Emit::instances:
            return printed(analysis::render_instances(analysis, resolution));
        case Emit::ir:
            return emit_ir(map, package, resolution, analysis, max_errors);
    }
    std::unreachable();
}

// The most diagnostics that the request reports.
[[nodiscard]] constexpr std::size_t max_errors_of(const Request& request) noexcept {
    return request.max_errors.value_or(kDefaultMaxDiagnostics);
}

// How the request checks its package. Only the typed IR needs the values of the constants.
[[nodiscard]] constexpr PipelineOptions pipeline_options(const Request& request) noexcept {
    return PipelineOptions{.max_errors = max_errors_of(request),
                           .json = request.json,
                           .keep_constants = request.emit == Emit::ir};
}

// The run of a checked package. A printed form replaces the diagnostics only when there is no
// error.
[[nodiscard]] CheckRun answer(std::expected<std::unique_ptr<Checked>, CheckRun> result,
                              const Request& request) {
    if (!result) {
        return std::move(result.error());
    }
    const Checked& checked = **result;
    // The rules of @export are those of the language, though the lowering holds them.
    std::expected<std::vector<Diagnostic>, std::string> exports =
        lower::check_exports(checked.loaded.map, checked.package, checked.resolution,
                             checked.analysis, max_errors_of(request));
    if (!exports) {
        return internal_error(exports.error());
    }
    if (request.emit && exports->empty()) {
        return emit_form(*request.emit, checked.loaded.map, checked.package, checked.resolution,
                         checked.analysis, max_errors_of(request));
    }
    std::vector<Diagnostic> found = checked.analysis.diagnostics;
    std::ranges::move(*exports, std::back_inserter(found));
    return finish(checked.loaded.map, found, request.json);
}

}  // namespace

CheckRun run_check(std::span<const std::string_view> args, std::uintmax_t limit) {
    const std::expected<Request, std::string> request = parse_request(args);
    if (!request) {
        return CheckRun{.status = kUsageStatus,
                        .out = {},
                        .err = std::format("nex: {}\n{}", request.error(), kUsageLine)};
    }
    return answer(check_path(request->path, pipeline_options(*request), limit), *request);
}

CheckRun check_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size,
                      std::uintmax_t limit, bool json) {
    const Request request{.path = path, .json = json, .max_errors = {}, .emit = {}};
    return answer(
        check_loaded(load_stream(path, input, measured_size, limit), pipeline_options(request)),
        request);
}

}  // namespace nex
