#include "analysis/ownership/ownership.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/modes.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/loans.hpp"
#include "analysis/ownership/moves.hpp"
#include "analysis/ownership/mutability.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "frontend/diagnostic_list.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nex::analysis::ownership {
namespace {

using Place = std::pair<std::uint32_t, std::uint32_t>;

// Where the access is that the violation refuses, which it may report at the operand around it.
[[nodiscard]] Place access_of(const detail::Violation& violation) {
    return detail::span_key(violation.access.value_or(violation.at));
}

// Drops the violations whose access is one of the places.
void drop_at(std::vector<detail::Violation>& violations, const std::set<Place>& places) {
    std::erase_if(violations, [&places](const detail::Violation& violation) {
        return places.contains(access_of(violation));
    });
}

// How many moves are worked out past the limit at least, so that the note of a small limit counts
// each of them right.
constexpr std::size_t kMovesPastLimit = 256;

// How many moves check_moves is to work out beside that many findings of the others. The merge
// drops at most one move for each of those, and what it keeps is within the limit: of the others,
// only the first ones up to the limit can stand before a move that is kept. So the limit, twice, is
// enough. What is past the bound is counted without being worked out: a value whose only bad use
// is at one of the others is then still counted once.
[[nodiscard]] constexpr std::size_t moves_to_find(std::size_t limit, std::size_t others) noexcept {
    const std::size_t more = std::min(others, std::max(limit, kMovesPastLimit));
    const std::size_t most = std::numeric_limits<std::size_t>::max();
    return limit > most - more ? most : limit + more;
}

// The findings of every checker on one graph, in source order, one for each access that more than
// one of them refuses: a use that is refused for itself (NX0210, NX0211, NX0208), then what is not
// mutable (NX0207), then an edit or a move under a live view (NX0201), then a move of what is lent
// (NX0203), then a use of what was moved, then a view that outlives its owner (NX0202), then a
// returned view of another origin (NX0205), then a read under a live ViewMut (NX0209), then any
// other access to what is lent (NX0204). An NX0202 is dropped too where the value that is handed
// over has a use of the same owner after its move. The limit counts what is left, and a live view
// is explained only for what it keeps.
[[nodiscard]] detail::Findings findings_of(const flow::Graph& graph,
                                           const names::Resolution& resolution,
                                           const Analysis& analysis, detail::ViewTypes views,
                                           std::size_t limit, detail::Classify classify) {
    // For all the checkers below, which refer to it.
    const detail::GraphFacts facts = detail::facts_of(graph);
    std::vector<detail::Violation> mutations = detail::check_mutability(graph, analysis, facts);
    // All of them, so that one which is dropped below is not counted as left out.
    const detail::FieldMoves fields = detail::field_moves_of(analysis);
    detail::Loans checker{graph, analysis, resolution, facts, classify, fields};
    std::vector<detail::Violation> loans = checker.conflicts();
    if (mutations.empty() && loans.empty()) {
        detail::Findings moves =
            detail::check_moves(graph, facts, resolution, limit, fields, views);
        detail::suggest_replace(graph, analysis, facts, views, moves.kept);
        return moves;
    }
    detail::Findings found =
        detail::check_moves(graph, facts, resolution,
                            moves_to_find(limit, mutations.size() + loans.size()), fields, views);

    // From the first in rank to the last. What is refused for itself is known past the limit too,
    // so none of it is counted beside another report of its access. The loans have one report for
    // each access already.
    std::set<Place> taken{std::from_range, found.refused | std::views::transform(detail::span_key)};
    drop_at(mutations, taken);
    drop_at(loans, taken);
    taken = {std::from_range, mutations | std::views::transform(access_of)};
    drop_at(loans, taken);
    for (const detail::Violation& loan : loans) {
        if (loan.code == analysis::detail::kViewedOwner ||
            loan.code == analysis::detail::kUseAfterMove) {
            taken.insert(access_of(loan));
        }
    }
    drop_at(found.kept, taken);
    taken = {std::from_range, found.kept | std::views::transform(access_of)};
    drop_at(loans, taken);
    checker.drop_moved(loans, found.kept | std::views::filter([](const detail::Violation& move) {
                                  return move.code == analysis::detail::kUseAfterMove;
                              }) | std::views::transform(&detail::Violation::at) |
                                  std::ranges::to<std::vector>());

    detail::Findings merged{.kept = std::move(found.kept),
                            .left_out = found.left_out,
                            .first_left_out = found.first_left_out,
                            .refused = {}};
    std::ranges::move(mutations, std::back_inserter(merged.kept));
    std::ranges::move(loans, std::back_inserter(merged.kept));
    std::ranges::stable_sort(merged.kept, {},
                             [](const detail::Violation& violation) { return violation.at.begin; });
    detail::keep_first(merged, limit);
    for (detail::Violation& violation : merged.kept) {
        checker.explain(violation);
    }
    detail::suggest_replace(graph, analysis, facts, views, merged.kept);
    return merged;
}

// What check gives, and how many of the errors that it keeps are conservative.
struct Checked {
    std::vector<Diagnostic> diagnostics;
    std::size_t disjoint_fields{};
    std::size_t several_origins{};
};

[[nodiscard]] std::expected<Checked, std::string>
check_graphs(const SourceMap& map, const names::Package& package,
             const names::Resolution& resolution, const Analysis& analysis,
             std::size_t max_diagnostics, detail::Classify classify) {
    // kNoDiagnosticLimit is 0, which is also what remains once the limit is reached.
    const std::size_t limit = max_diagnostics == kNoDiagnosticLimit
                                  ? std::numeric_limits<std::size_t>::max()
                                  : max_diagnostics;
    std::vector<Diagnostic> diagnostics;
    std::size_t disjoint_fields = 0;
    std::size_t several_origins = 0;
    std::size_t left_out = 0;
    std::optional<Span> first_left_out;
    std::optional<std::string> fault;
    flow::detail::Modes modes{map, package, resolution, analysis};
    flow::visit_graphs(map, package, resolution, analysis, [&](const flow::Graph& graph) {
        if (fault) {
            return;
        }
        fault = flow::fault_of(graph, map, resolution, analysis.types);
        if (fault) {
            return;
        }
        detail::Findings found = findings_of(graph, resolution, analysis, {analysis.types, modes},
                                             limit - diagnostics.size(), classify);
        for (detail::Violation& violation : found.kept) {
            diagnostics.push_back({.code = violation.code,
                                   .severity = Severity::error,
                                   .message = std::move(violation.message),
                                   .primary = violation.at,
                                   .related = std::move(violation.related),
                                   .help = std::move(violation.help)});
            std::size_t& cause = violation.code == analysis::detail::kOtherOrigin ? several_origins
                                                                                  : disjoint_fields;
            cause += violation.conservative ? 1U : 0U;
        }
        left_out += found.left_out;
        if (!first_left_out) {
            first_left_out = found.first_left_out;
        }
    });
    if (fault) {
        return std::unexpected(std::move(*fault));
    }
    if (first_left_out) {
        diagnostics.push_back(analysis::detail::not_reported_note(left_out, *first_left_out));
    }
    return Checked{.diagnostics = std::move(diagnostics),
                   .disjoint_fields = disjoint_fields,
                   .several_origins = several_origins};
}

}  // namespace

std::expected<std::vector<Diagnostic>, std::string>
check(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
      const Analysis& analysis, std::size_t max_diagnostics) {
    return check_graphs(map, package, resolution, analysis, max_diagnostics, detail::Classify::no)
        .transform([](Checked checked) { return std::move(checked.diagnostics); });
}

std::expected<Rejections, std::string> count_rejections(const SourceMap& map,
                                                        const names::Package& package,
                                                        const names::Resolution& resolution,
                                                        const Analysis& analysis) {
    return check_graphs(map, package, resolution, analysis, kNoDiagnosticLimit,
                        detail::Classify::yes)
        .transform([](Checked checked) {
            return Rejections{.diagnostics = std::move(checked.diagnostics),
                              .disjoint_fields = checked.disjoint_fields,
                              .several_origins = checked.several_origins};
        });
}

}  // namespace nex::analysis::ownership
