#include "analysis/context.hpp"

#include "analysis/analysis.hpp"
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
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

// Every diagnostic of the checker has a span.
[[nodiscard]] std::uint32_t begin_offset(const Report& report) noexcept {
    const Span* span = std::get_if<Span>(&report.diagnostic.primary);
    return span != nullptr ? span->begin : 0;
}

[[nodiscard]] Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out) {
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

void order_diagnostics(Context& context) {
    std::ranges::stable_sort(context.reports, {}, [](const Report& report) noexcept {
        return std::tuple{report.module, begin_offset(report)};
    });
    const std::size_t limit = context.options.max_diagnostics;
    const std::size_t kept = limit == kNoDiagnosticLimit ? context.reports.size()
                                                         : std::min(limit, context.reports.size());
    std::vector<Diagnostic>& diagnostics = context.result.diagnostics;
    diagnostics.reserve(kept + 1);
    for (std::size_t at = 0; at < kept; ++at) {
        Report& report = context.reports[at];
        if (report.shared) {
            report.diagnostic.message = report.shared->get();
        }
        diagnostics.push_back(std::move(report.diagnostic));
    }
    if (kept < context.reports.size()) {
        diagnostics.push_back(not_reported_note(context.reports.size() - kept,
                                                context.reports[kept].diagnostic.primary));
    }
    context.reports.clear();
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
                    .mismatches = {},
                    .computed_length = {},
                    .units = {},
                    .pending = {},
                    .resolve_units = {},
                    .unreached_arms = {},
                    .mistyped_lengths = {},
                    .failed_length = {},
                    .said_cycles = {}};
    // Who reads the finished tables cannot intern, and may have to name a type that they leave
    // open, or that of a length, which a range with no bound has nowhere else.
    static_cast<void>(context.result.types.of(TypeKind::handed_off));
    static_cast<void>(context.result.types.of(TypeKind::usize));
    context.result.modules.reserve(package.modules.size());
    context.declared.written.reserve(package.modules.size());
    for (const names::ParsedModule& parsed : package.modules) {
        context.result.modules.push_back(ModuleTypes{
            .expressions = std::vector<std::optional<ExprInfo>>(parsed.tree.expr_count()),
            .targets = std::vector<std::optional<Target>>(parsed.tree.expr_count()),
            .patterns = std::vector<std::optional<Target>>(parsed.tree.pattern_count()),
            .paths = {},
            .bindings = {}});
        context.declared.written.emplace_back(parsed.tree.type_count());
    }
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
    context.reports.push_back(Report{.module = module,
                                     .diagnostic = Diagnostic{.code = code,
                                                              .severity = Severity::error,
                                                              .message = std::move(message),
                                                              .primary = at,
                                                              .related = {},
                                                              .help = std::nullopt}});
}

void report_shared(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                   const std::string& message) {
    report(context, module, code, at, std::string{});
    context.reports.back().shared = message;
}

Analysis finish(Context context) {
    order_diagnostics(context);
    std::ranges::stable_sort(context.result.handoffs, {}, [](const Handoff& handoff) noexcept {
        return std::tuple{handoff.module, handoff.at.begin};
    });
    context.result.unreached_arms = std::move(context.unreached_arms);
    context.result.declared = std::move(context.declared.symbols);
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
