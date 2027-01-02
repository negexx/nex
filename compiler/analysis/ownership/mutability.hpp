// Mutable places (reference, Access modes and call sites, and Forming a ViewMut; ADR 0017; ADR
// 0019): what is assigned, passed for editing or viewed by a ViewMut must allow it (NX0207). A rule
// on each such instruction, with no solver. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/walk.hpp"

#include <vector>

namespace nex::analysis::ownership::detail {

// The violations of a graph that verifies, in the blocks that are reached, in source order and one
// for each place in the source. The analysis is that of the graph: it gives the types, and the
// declared type of a field, which the graph does not have where a ViewMut is formed of one.
[[nodiscard]] std::vector<Violation>
check_mutability(const flow::Graph& graph, const Analysis& analysis, const GraphFacts& facts);

// Gives each violation that has a replaceable move its hint to use `replace`, where the place of
// the move may be changed and what it holds is no view (ADR 0055).
void suggest_replace(const flow::Graph& graph, const Analysis& analysis, const GraphFacts& facts,
                     ViewTypes views, std::vector<Violation>& found);

}  // namespace nex::analysis::ownership::detail
