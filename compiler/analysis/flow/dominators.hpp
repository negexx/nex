// The order of the blocks of a graph: where each terminator leads, and which block dominates
// which. The targets of the terminators must exist.
#pragma once

#include "analysis/flow/graph.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <vector>

namespace nex::analysis::flow::detail {

// The blocks that a terminator leads to, in the order it names them: none, one or two. It holds
// them itself, so that a walk of the edges allocates nothing.
class Targets {
public:
    constexpr Targets() noexcept = default;

    constexpr explicit Targets(BlockId only) noexcept : blocks_{only}, size_{1} {}

    constexpr Targets(BlockId first, BlockId second) noexcept : blocks_{first, second}, size_{2} {}

    [[nodiscard]] constexpr const BlockId* begin() const noexcept { return blocks_.data(); }

    [[nodiscard]] constexpr const BlockId* end() const noexcept {
        return std::next(begin(), static_cast<std::ptrdiff_t>(size_));
    }

    [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }

private:
    std::array<BlockId, 2> blocks_{};
    std::size_t size_{};
};

[[nodiscard]] Targets targets(const Terminator& end) noexcept;
// The same blocks as a vector, for who keeps them.
[[nodiscard]] std::vector<BlockId> successors(const Terminator& end);

// The dominator tree of the blocks reached from the entry, by iterative Lengauer–Tarjan (the
// simple version, with path compression done in a loop), numbered by an iterative walk.
class Dominators {
public:
    explicit Dominators(const Graph& graph);
    [[nodiscard]] bool reached(BlockId block) const noexcept;
    // Whether a dominates b; both reached. O(1) by pre and post numbers.
    [[nodiscard]] bool dominates(BlockId a, BlockId b) const noexcept;
    // None for the entry and for a block that is not reached.
    [[nodiscard]] std::optional<BlockId> immediate(BlockId block) const noexcept;
    // The reached blocks in a preorder of the tree, and the children of each.
    [[nodiscard]] std::span<const BlockId> preorder() const noexcept;
    [[nodiscard]] std::span<const BlockId> children(BlockId block) const noexcept;

private:
    // Fills the preorder and the pre and post numbers from the children.
    void number();

    std::vector<std::optional<BlockId>> immediate_;  // by BlockId
    // The children of block b are children_[first_child_[b]] up to children_[first_child_[b + 1]].
    std::vector<std::uint32_t> first_child_;  // by BlockId, and one past the last
    std::vector<BlockId> children_;
    std::vector<BlockId> preorder_;
    std::vector<std::uint32_t> pre_;   // by BlockId; 0 for a block that is not reached
    std::vector<std::uint32_t> post_;  // by BlockId
};

}  // namespace nex::analysis::flow::detail
