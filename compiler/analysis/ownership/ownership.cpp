#include "analysis/ownership/ownership.hpp"

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/moves.hpp"
#include "frontend/diagnostic_list.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <expected>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nex::analysis::ownership {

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
    flow::visit_graphs(map, package, resolution, analysis, [&](const flow::Graph& graph) {
        if (fault) {
            return;
        }
        fault = flow::fault_of(graph, map, resolution, analysis.types);
        if (fault) {
            return;
        }
        detail::Findings found = detail::check_moves(graph, resolution, limit - diagnostics.size());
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
