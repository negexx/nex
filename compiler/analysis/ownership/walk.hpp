// What the ownership walks share of a graph and of its source: a point of a block, how many values
// are taken at a time and the bit of each (kBatch, bit_of), the key of a span (span_key), whether a
// place goes through an element (through_element), the edges between the blocks that are reached,
// the facts of a graph that its checkers all read (GraphFacts), and the order of the source.
// Internal to nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {

// An instruction of a block, or its terminator, which comes after them all.
struct Point {
    std::uint32_t block{};
    std::uint32_t at{};

    friend bool operator==(const Point&, const Point&) = default;
    // By block, then by the place in it.
    friend auto operator<=>(const Point&, const Point&) = default;
};

// How many an analysis with one bit for each of its values takes at a time.
inline constexpr std::size_t kBatch = 64;

[[nodiscard]] constexpr std::uint64_t bit_of(std::size_t at) noexcept {
    return std::uint64_t{1} << at;
}

// Where a span begins and ends, to compare and to order spans by. The file is left out.
[[nodiscard]] constexpr std::pair<std::uint32_t, std::uint32_t> span_key(Span at) noexcept {
    return {at.begin, at.end};
}

// Whether the path of the place starts at an element of its root.
[[nodiscard]] constexpr bool through_element(const flow::Place& place) noexcept {
    return !place.projections.empty() &&
           place.projections.front().kind == flow::ProjectionKind::element;
}

// A list of blocks for each block, all of them in one array, so that no block has one of its own.
class BlockLists {
public:
    // Where the list of each block starts in the items, by BlockId, and one past the last.
    BlockLists(std::vector<std::uint32_t> first, std::vector<flow::BlockId> items) noexcept
        : first_{std::move(first)}, items_{std::move(items)} {}

    // The blocks that have a list.
    [[nodiscard]] std::size_t size() const noexcept { return first_.size() - 1; }

    [[nodiscard]] std::span<const flow::BlockId> operator[](std::size_t block) const noexcept {
        return std::span{items_}.subspan(first_[block], first_[block + 1] - first_[block]);
    }

private:
    std::vector<std::uint32_t> first_;
    std::vector<flow::BlockId> items_;
};

// The edges between the blocks that are reached, and a reverse postorder of them.
struct Edges {
    BlockLists successors;
    BlockLists predecessors;           // of a block, in the order of the blocks that lead to it
    std::vector<std::uint32_t> order;  // by BlockId: its place in blocks
    std::vector<flow::BlockId> blocks;
};

[[nodiscard]] Edges edges_of(const flow::Graph& graph, const std::vector<bool>& reached);

// What the checkers of one graph all read of it, found once for them. They refer to it, so it
// outlives them.
struct GraphFacts {
    std::vector<bool> reached;  // by BlockId
    Edges edges;                // between the blocks that are reached
};

[[nodiscard]] GraphFacts facts_of(const flow::Graph& graph);

// The source span of the instruction at a point, or of the terminator of its block.
[[nodiscard]] Span span_at(const flow::Graph& graph, Point point);

// The order of the source, and of the graph where two places start at the same one.
[[nodiscard]] std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>
source_order(const flow::Graph& graph, Point point);

}  // namespace nex::analysis::ownership::detail
