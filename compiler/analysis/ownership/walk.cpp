#include "analysis/ownership/walk.hpp"

#include "analysis/flow/dominators.hpp"
#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

namespace nex::analysis::ownership::detail {

Edges edges_of(const flow::Graph& graph, const std::vector<bool>& reached) {
    const std::size_t count = graph.blocks.size();
    Edges edges{.successors = std::vector<std::vector<flow::BlockId>>(count),
                .predecessors = std::vector<std::vector<flow::BlockId>>(count),
                .order = std::vector<std::uint32_t>(count),
                .blocks = {}};
    for (std::uint32_t block = 0; block < count; ++block) {
        if (!reached[block]) {
            continue;
        }
        edges.successors[block] = flow::detail::successors(graph.blocks[block].terminator);
        for (const flow::BlockId next : edges.successors[block]) {
            edges.predecessors[next.index].push_back({.index = block});
        }
    }

    struct Visit {
        flow::BlockId block;
        std::size_t next{};
    };

    std::vector<bool> entered(count);
    std::vector<Visit> open{{.block = {.index = 0}}};
    entered[0] = true;
    while (!open.empty()) {
        Visit& visit = open.back();
        const std::vector<flow::BlockId>& next = edges.successors[visit.block.index];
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
