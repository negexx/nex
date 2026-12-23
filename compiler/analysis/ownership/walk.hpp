// The positions of a graph that the ownership walks share: a point of a block, the edges between
// the blocks that are reached, and the order of the source. Internal to nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <tuple>
#include <vector>

namespace nex::analysis::ownership::detail {

// An instruction of a block, or its terminator, which comes after them all.
struct Point {
    std::uint32_t block{};
    std::uint32_t at{};

    friend bool operator==(const Point&, const Point&) = default;
};

// The edges between the blocks that are reached, and a reverse postorder of them.
struct Edges {
    std::vector<std::vector<flow::BlockId>> successors;
    std::vector<std::vector<flow::BlockId>> predecessors;
    std::vector<std::uint32_t> order;  // by BlockId: its place in blocks
    std::vector<flow::BlockId> blocks;
};

[[nodiscard]] Edges edges_of(const flow::Graph& graph, const std::vector<bool>& reached);

// The source span of the instruction at a point, or of the terminator of its block.
[[nodiscard]] Span span_at(const flow::Graph& graph, Point point);

// The order of the source, and of the graph where two places start at the same one.
[[nodiscard]] std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>
source_order(const flow::Graph& graph, Point point);

}  // namespace nex::analysis::ownership::detail
