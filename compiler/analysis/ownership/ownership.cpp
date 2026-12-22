#include "analysis/ownership/ownership.hpp"

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/modes.hpp"
#include "analysis/ownership/moves.hpp"
#include "analysis/ownership/mutability.hpp"
#include "frontend/diagnostic_list.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nex::analysis::ownership {
namespace {

// The findings of every checker on one graph, in source order, one for each access that more than
// one of them refuses: a use that is refused for itself (NX0210, NX0211, NX0208), then what is not
// mutable (NX0207), then a use of what was moved. The limit counts what is left.
[[nodiscard]] detail::Findings findings_of(const flow::Graph& graph,
                                           const names::Resolution& resolution,
                                           const Analysis& analysis, detail::ViewTypes views,
                                           std::size_t limit) {
    std::vector<detail::Violation> mutations = detail::check_mutability(graph, analysis);
    if (mutations.empty()) {
        return detail::check_moves(graph, resolution, limit, views);
    }
    // The merge drops at most one move for each mutation, so this many moves are enough to fill the
    // limit, and the cost stays bounded by it. What is past this bound is counted without being
    // worked out: a value whose only bad use is at a mutation is then still counted once.
    const std::size_t most = std::numeric_limits<std::size_t>::max();
    const std::size_t bound = limit > most - mutations.size() ? most : limit + mutations.size();
    detail::Findings found = detail::check_moves(graph, resolution, bound, views);

    const auto place = [](Span at) { return std::pair{at.begin, at.end}; };
    // All of these are known, so none of them is counted beside a mutation at its place.
    std::erase_if(mutations, [&found, &place](const detail::Violation& mutation) {
        return std::ranges::binary_search(found.refused, place(mutation.at), {}, place);
    });
    // A move that is at the place of what is left is a use of what was moved. Both lists are in the
    // order of where their places begin.
    const auto outranked = [&mutations, &place](const detail::Violation& move) {
        const auto at = std::ranges::lower_bound(
            mutations, place(move.at), {},
            [&place](const detail::Violation& mutation) { return place(mutation.at); });
        return at != mutations.end() && place(at->at) == place(move.at);
    };
    detail::Findings merged{.kept = {},
                            .left_out = found.left_out,
                            .first_left_out = found.first_left_out,
                            .refused = {}};
    std::ranges::copy_if(found.kept, std::back_inserter(merged.kept),
                         [&outranked](const detail::Violation& move) { return !outranked(move); });
    std::ranges::copy(mutations, std::back_inserter(merged.kept));
    std::ranges::stable_sort(merged.kept, {},
                             [](const detail::Violation& violation) { return violation.at.begin; });
    if (merged.kept.size() > limit) {
        merged.left_out += merged.kept.size() - limit;
        const Span cut = merged.kept[limit].at;
        if (!merged.first_left_out || cut.begin < merged.first_left_out->begin) {
            merged.first_left_out = cut;
        }
        merged.kept.erase(merged.kept.begin() + static_cast<std::ptrdiff_t>(limit),
                          merged.kept.end());
    }
    return merged;
}

}  // namespace

std::expected<std::vector<Diagnostic>, std::string>
check(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
      const Analysis& analysis, std::size_t max_diagnostics) {
    // kNoDiagnosticLimit is 0, which is also what remains once the limit is reached.
    const std::size_t limit = max_diagnostics == kNoDiagnosticLimit
                                  ? std::numeric_limits<std::size_t>::max()
                                  : max_diagnostics;
    std::vector<Diagnostic> diagnostics;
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
                                             limit - diagnostics.size());
        for (detail::Violation& violation : found.kept) {
            diagnostics.push_back({.code = violation.code,
                                   .severity = Severity::error,
                                   .message = std::move(violation.message),
                                   .primary = violation.at,
                                   .related = std::move(violation.related),
                                   .help = std::nullopt});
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
    return diagnostics;
}

}  // namespace nex::analysis::ownership
