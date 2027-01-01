#include "analysis/context.hpp"

#include "analysis/analysis.hpp"
#include "analysis/declarations.hpp"
#include "analysis/sparse_runs.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "frontend/token.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out) {
    return Diagnostic{
        .code = kErrorsNotReported,
        .severity = Severity::note,
        .message = left_out == 1 ? std::string{"1 further error was not reported"}
                                 : std::format("{} further errors were not reported", left_out),
        .primary = first_left_out,
        .related = {},
        .help = std::nullopt,
    };
}

namespace {

void order_diagnostics(Context& context) {
    std::ranges::stable_sort(context.reports, {}, [](const Report& report) noexcept {
        return std::tuple{report.module, report.at.begin};
    });
    const std::size_t limit = context.options.max_diagnostics;
    const std::size_t kept = limit == kNoDiagnosticLimit ? context.reports.size()
                                                         : std::min(limit, context.reports.size());
    std::vector<Diagnostic>& diagnostics = context.result.diagnostics;
    diagnostics.reserve(kept + 1);
    for (std::size_t at = 0; at < kept; ++at) {
        Report& report = context.reports[at];
        auto* own = std::get_if<std::string>(&report.message);
        diagnostics.push_back(
            Diagnostic{.code = report.code,
                       .severity = Severity::error,
                       .message = own != nullptr ? std::move(*own)
                                                 : std::string(std::get<1>(report.message).get()),
                       .primary = report.at,
                       .related = std::move(report.related),
                       .help = std::nullopt});
    }
    if (kept < context.reports.size()) {
        diagnostics.push_back(
            not_reported_note(context.reports.size() - kept, context.reports[kept].at));
    }
    context.reports.clear();
}

// Where a report goes: held while a handler is typed that may be typed again.
[[nodiscard]] std::vector<Report>& sink(Context& context) noexcept {
    return context.muted != 0 ? context.held : context.reports;
}

// The symbols of the functions, and of the methods of structs, enums and impls, in ascending
// order. The methods of impls are numbered after every other one, so this is not the order of
// declaration.
[[nodiscard]] std::vector<names::SymbolId>
functions_with_bodies(const names::Package& package, const names::Resolution& resolution) {
    std::vector<names::SymbolId> functions;
    functions.reserve(std::ranges::fold_left(
        package.modules, std::size_t{}, [](std::size_t count, const names::ParsedModule& parsed) {
            return count + parsed.tree.fn_count();
        }));
    for (std::uint32_t at = 0; at < resolution.symbols.size(); ++at) {
        const names::Symbol& symbol = resolution.symbols[at];
        const bool function =
            symbol.kind == names::SymbolKind::function && std::holds_alternative<FnId>(symbol.site);
        // The site of a method of an interface is a SigId.
        const bool method = symbol.kind == names::SymbolKind::method &&
                            std::holds_alternative<MemberId>(symbol.site);
        if (function || method) {
            functions.push_back(names::SymbolId{.index = at});
        }
    }
    return functions;
}

}  // namespace

Context make_context(const SourceMap& map, const names::Package& package,
                     const names::Resolution& resolution, const Options& options) {
    Context context{.map = map,
                    .package = package,
                    .resolution = resolution,
                    .queries = names::Queries{map, package, resolution},
                    .options = options,
                    .result = {},
                    .declared = {},
                    .reports = {},
                    .held = {},
                    .markers = {},
                    .mismatches = {},
                    .unfixed = {},
                    .uncopied = {},
                    .walker = {},
                    .units = {},
                    .pending = {},
                    .unreached_arms = {},
                    .mistyped_lengths = {},
                    .failed_length = {},
                    .said_cycles = {},
                    .constraints = {},
                    .conformances = {},
                    .uses = {},
                    .drops = {},
                    .conditioned = {},
                    .type_steps = {},
                    .type_arguments = {}};
    // Who reads the finished tables cannot intern, and may have to name a type that they leave
    // open, or that of a length, which a range with no bound has nowhere else.
    static_cast<void>(context.result.types.of(TypeKind::handed_off));
    static_cast<void>(context.result.types.of(TypeKind::usize));
    context.result.modules.reserve(package.modules.size());
    context.declared.written.reserve(package.modules.size());
    for (const names::ParsedModule& parsed : package.modules) {
        context.result.modules.push_back(ModuleTypes{
            .expressions = std::vector<std::optional<ExprInfo>>(parsed.tree.expr_count()),
            .targets = TargetTable{parsed.tree.expr_count()},
            .patterns = std::vector<std::optional<Target>>(parsed.tree.pattern_count()),
            .paths = SparseRuns<SegmentInfo>{parsed.tree.expr_count()},
            .bindings = BindingTable{{.statements = parsed.tree.stmt_count(),
                                      .patterns = parsed.tree.pattern_count(),
                                      .functions = parsed.tree.fn_count()}},
            .generic_uses = {},
            .generic_types = {}});
        context.declared.written.emplace_back(parsed.tree.type_count());
    }
    context.declared.functions = FnTable{functions_with_bodies(package, resolution)};
    context.declared.symbols.resize(resolution.symbols.size());
    context.early.pending.resize(resolution.symbols.size());
    context.early.unchecked.resize(resolution.symbols.size());
    return context;
}

const SyntaxTree& tree(const Context& context, names::ModuleId module) noexcept {
    return context.package.get().modules[module.index].tree;
}

std::string_view spelling(const Context& context, Span span) noexcept {
    // The trees of a package are parses of files of the map.
    const std::string_view text = context.map.get().text(span.file).value_or(std::string_view{});
    return text.substr(span.begin, span.end - span.begin);
}

void report(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
            std::string message, Placement placement) {
    context.result.signatures_rejected =
        context.result.signatures_rejected || placement == Placement::signature;
    sink(context).push_back(Report{
        .module = module, .code = code, .at = at, .message = std::move(message), .related = {}});
}

void report_shared(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                   const std::string& message) {
    sink(context).push_back(Report{
        .module = module, .code = code, .at = at, .message = std::cref(message), .related = {}});
}

void report_related(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                    std::string message, std::vector<RelatedLocation> related) {
    sink(context).push_back(Report{.module = module,
                                   .code = code,
                                   .at = at,
                                   .message = std::move(message),
                                   .related = std::move(related)});
}

namespace {

// Lists the types of the structs with a drop block, once every type is interned. The self of the
// block is the only one that a struct is the parent of.
void list_drop_blocks(Context& context) {
    const std::vector<names::Symbol>& symbols = context.resolution.get().symbols;
    std::vector<names::SymbolId> structs;
    for (const names::Symbol& symbol : symbols) {
        if (symbol.kind == names::SymbolKind::self_value && symbol.parent &&
            symbols[symbol.parent->index].kind == names::SymbolKind::struct_type) {
            structs.push_back(*symbol.parent);
        }
    }
    if (structs.empty()) {
        return;
    }
    std::ranges::sort(structs);
    const TypeTable& types = context.result.types;
    for (std::uint32_t index = 0; index < types.size(); ++index) {
        const TypeData& data = types.get({.index = index});
        if (data.kind == TypeKind::structure && data.symbol &&
            std::ranges::binary_search(structs, *data.symbol)) {
            context.result.with_drop_block.push_back({.index = index});
        }
    }
}

}  // namespace

Analysis finish(Context context) {
    order_diagnostics(context);
    list_drop_blocks(context);
    context.result.unreached_arms = std::move(context.unreached_arms);
    context.result.declared = std::move(context.declared.symbols);
    context.result.payloads = std::move(context.declared.payloads);
    return std::move(context.result);
}

std::span<const names::NameUse> uses_within(const Context& context, names::ModuleId module,
                                            Span range) {
    const std::span<const names::NameUse> uses =
        context.resolution.get().modules[module.index].uses;
    const auto begin_of = [](const names::NameUse& use) noexcept { return use.name.begin; };
    const auto first = std::ranges::lower_bound(uses, range.begin, {}, begin_of);
    const auto last = std::ranges::lower_bound(first, uses.end(), range.end, {}, begin_of);
    return {first, last};
}

Span token_in(const Context& context, Span gap, TokenKind token) {
    SourceMap map;
    if (const auto file = map.add("operator", std::string{spelling(context, gap)})) {
        if (const auto lexed = lex(map, *file)) {
            const auto found = std::ranges::find(lexed->tokens, token, &Token::kind);
            if (found != lexed->tokens.end()) {
                return Span{.file = gap.file,
                            .begin = gap.begin + found->begin,
                            .end = gap.begin + found->end};
            }
        }
    }
    return gap;
}

}  // namespace nex::analysis::detail
