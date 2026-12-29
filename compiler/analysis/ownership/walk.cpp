#include "analysis/ownership/walk.hpp"

#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {

Edges edges_of(const flow::Graph& graph, const std::vector<bool>& reached) {
    const std::size_t count = graph.blocks.size();
    // By BlockId, and one past the last: where the list of the block starts.
    std::vector<std::uint32_t> first_successor(count + 1);
    std::vector<std::uint32_t> first_predecessor(count + 1);
    std::vector<flow::BlockId> targeted;
    // No terminator has more than two targets.
    targeted.reserve(2 * count);
    for (std::uint32_t block = 0; block < count; ++block) {
        if (reached[block]) {
            const flow::detail::Targets next =
                flow::detail::targets(graph.blocks[block].terminator);
            for (const flow::BlockId to : next) {
                targeted.push_back(to);
                ++first_predecessor[to.index + 1];
            }
        }
        first_successor[block + 1] = static_cast<std::uint32_t>(targeted.size());
    }
    std::partial_sum(first_predecessor.begin(), first_predecessor.end(), first_predecessor.begin());
    std::vector<flow::BlockId> leading(targeted.size());
    std::vector<std::uint32_t> filled(first_predecessor);
    BlockLists successors{std::move(first_successor), std::move(targeted)};
    for (std::uint32_t block = 0; block < count; ++block) {
        for (const flow::BlockId to : successors[block]) {
            leading[filled[to.index]++] = {.index = block};
        }
    }
    Edges edges{.successors = std::move(successors),
                .predecessors = {std::move(first_predecessor), std::move(leading)},
                .order = std::vector<std::uint32_t>(count),
                .blocks = {}};

    struct Visit {
        flow::BlockId block;
        std::size_t next{};
    };

    std::vector<bool> entered(count);
    std::vector<Visit> open;
    // Neither is longer than the blocks are many, and growing step by step allocates each time.
    open.reserve(count);
    edges.blocks.reserve(count);
    open.push_back({.block = {.index = 0}});
    entered[0] = true;
    while (!open.empty()) {
        Visit& visit = open.back();
        const std::span<const flow::BlockId> next = edges.successors[visit.block.index];
        if (visit.next == next.size()) {
            edges.blocks.push_back(visit.block);
            open.pop_back();
            continue;
        }
        const flow::BlockId to = next[visit.next++];
        if (!entered[to.index]) {
            entered[to.index] = true;
            open.push_back({.block = to});
        }
    }
    std::ranges::reverse(edges.blocks);
    for (std::uint32_t at = 0; at < edges.blocks.size(); ++at) {
        edges.order[edges.blocks[at].index] = at;
    }
    return edges;
}

GraphFacts facts_of(const flow::Graph& graph) {
    std::vector<bool> reached = flow::reachable(graph);
    Edges edges = edges_of(graph, reached);
    return {.reached = std::move(reached), .edges = std::move(edges)};
}

Span span_at(const flow::Graph& graph, Point point) {
    const flow::Block& block = graph.blocks[point.block];
    return point.at < block.instructions.size() ? block.instructions[point.at].span
                                                : block.terminator_span;
}

[[nodiscard]] std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>
source_order(const flow::Graph& graph, Point point) {
    return {span_at(graph, point).begin, point.block, point.at};
}

}  // namespace nex::analysis::ownership::detail
