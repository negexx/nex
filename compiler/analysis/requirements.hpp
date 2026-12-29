// What the search over the needs of constants and lengths keeps: the groups that are typed
// together, what was read too early and the stacks of the search. needs.hpp says what a node needs,
// and requirements.cpp types the nodes in that order. Internal to nex_analysis.
#pragma once

#include "analysis/flat_map.hpp"
#include "analysis/needs.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

// The node as the key of a FlatMap.
[[nodiscard]] constexpr std::array<std::uint32_t, 3> need_key(NeedNode node) noexcept {
    return {std::to_underlying(node.kind), node.id, node.at};
}

// A part of a component of needs that is typed together: a member, or those on a cycle of what
// typing needs, which is then broken.
struct NeedGroup {
    std::vector<NeedNode> members;
    bool broken{};
};

// What was read before it was typed, each with the node whose typing or evaluation read it.
using Misses = std::vector<std::pair<NeedNode, NeedNode>>;

// Tarjan's stacks over the graph of needs: the nodes in the order reached, which numbers them.
struct NeedSearch {
    struct Reached {
        std::vector<NeedArc> arcs;
        std::size_t next{};
        std::uint32_t lowest{};
    };

    std::vector<NeedNode> nodes;
    std::vector<Reached> reached;
    FlatMap<3, std::uint32_t> numbers;  // by need_key
    std::vector<std::uint32_t> open;    // Tarjan's stack, in number order
    std::vector<std::uint32_t> path;    // the calls
};

}  // namespace nex::analysis::detail
