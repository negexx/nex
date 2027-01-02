// Uses of a value after it was moved (reference, Implicit transfer sites to Take arguments of
// failing calls) and what is not allowed with a value (places.hpp), on one graph. Internal to
// nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/walk.hpp"
#include "names/resolution.hpp"

#include <cstddef>
#include <optional>

namespace nex::analysis::ownership::detail {

// The violations of a graph that verifies. Each move is reported once: at the first use that it
// reaches in source order, or at the move itself where a loop brings it back there. A move that is
// not allowed is reported where it is, and moves nothing. Without views nothing is refused for
// them.
//
// At most limit are kept, and none when it is 0: kNoDiagnosticLimit is for the caller to translate.
// Rejected moves and misused values are taken together, in the order of the first bad place. A
// misused value that the limit leaves out counts once, as what it would report is not worked out.
[[nodiscard]] Findings check_moves(const flow::Graph& graph, const names::Resolution& resolution,
                                   std::size_t limit, FieldMoves fields,
                                   std::optional<ViewTypes> views = std::nullopt);

// The same, with the facts of the graph already found.
[[nodiscard]] Findings check_moves(const flow::Graph& graph, const GraphFacts& facts,
                                   const names::Resolution& resolution, std::size_t limit,
                                   FieldMoves fields, std::optional<ViewTypes> views);

}  // namespace nex::analysis::ownership::detail
