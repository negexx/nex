// The strongly connected components of a graph: the cycles of declarations and of constants.
// Internal to nex_analysis and nex_lower.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace nex::analysis::detail {

// The nodes that each node reaches by one arc.
using Graph = std::vector<std::vector<std::uint32_t>>;
using Components = std::vector<std::vector<std::uint32_t>>;

// Tarjan's algorithm with its own stack of calls. A component comes after every component that one
// of its nodes reaches.
[[nodiscard]] Components strongly_connected(const Graph& graph);

// Whether the component is on a cycle: more than one node, or one with an arc to itself.
[[nodiscard]] bool is_cycle(const Graph& graph, std::span<const std::uint32_t> component);

}  // namespace nex::analysis::detail
