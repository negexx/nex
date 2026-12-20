#include "analysis/flow/dominators.hpp"

#include "analysis/flow/graph.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

// The reached blocks, numbered from the entry in the order of a depth-first walk, and the tree of
// that walk. A number stands for a block in all that follows.
struct DepthFirst {
    std::vector<BlockId> blocks;                           // by number
    std::vector<std::uint32_t> parent;                     // by number; 0 for the entry
    std::vector<std::vector<std::uint32_t>> predecessors;  // by number
};

[[nodiscard]] DepthFirst depth_first(const Graph& graph) {
    DepthFirst walk;
    std::vector<std::optional<std::uint32_t>> numbers(graph.blocks.size());
    // Each block that is waiting, with the number of the block that led to it.
    std::vector<std::pair<BlockId, std::uint32_t>> waiting;
    if (!graph.blocks.empty()) {
        waiting.emplace_back(BlockId{.index = 0}, 0U);
    }
    while (!waiting.empty()) {
        const auto [block, from] = waiting.back();
        waiting.pop_back();
        if (numbers[block.index]) {
            continue;
        }
        const auto number = static_cast<std::uint32_t>(walk.blocks.size());
        numbers[block.index] = number;
        walk.blocks.push_back(block);
        walk.parent.push_back(from);
        const std::vector<BlockId> next = successors(graph.blocks[block.index].terminator);
        for (const BlockId target : next | std::views::reverse) {
            waiting.emplace_back(target, number);
        }
    }
    walk.predecessors.resize(walk.blocks.size());
    for (std::uint32_t from = 0; from < walk.blocks.size(); ++from) {
        for (const BlockId target : successors(graph.blocks[walk.blocks[from].index].terminator)) {
            if (const std::optional<std::uint32_t> to = numbers[target.index]) {
                walk.predecessors[*to].push_back(from);
            }
        }
    }
    return walk;
}

// The forest of the numbers that are linked so far, which finds on the way from a number to its
// root the one with the smallest semidominator. Each path that is walked is shortened.
class Forest {
public:
    explicit Forest(std::size_t size) : semi_(size), best_(size), ancestor_(size) {
        for (std::uint32_t at = 0; at < size; ++at) {
            semi_[at] = at;
            best_[at] = at;
        }
    }

    [[nodiscard]] std::uint32_t semi(std::uint32_t number) const noexcept { return semi_[number]; }

    void lower_semi(std::uint32_t number, std::uint32_t candidate) noexcept {
        semi_[number] = std::min(semi_[number], candidate);
    }

    void link(std::uint32_t parent, std::uint32_t child) noexcept { ancestor_[child] = parent; }

    // The number with the smallest semidominator from here up to, not with, the root.
    [[nodiscard]] std::uint32_t evaluate(std::uint32_t number) {
        if (!ancestor_[number]) {
            return number;
        }
        path_.clear();
        for (std::uint32_t at = number; ancestor_[parent_of(at)]; at = parent_of(at)) {
            path_.push_back(at);
        }
        // From the top of the path down, so that each takes what is above it already.
        for (const std::uint32_t at : path_ | std::views::reverse) {
            const std::uint32_t above = parent_of(at);
            if (semi_[best_[above]] < semi_[best_[at]]) {
                best_[at] = best_[above];
            }
            ancestor_[at] = ancestor_[above];
        }
        return best_[number];
    }

private:
    // Only of a number that has one.
    [[nodiscard]] std::uint32_t parent_of(std::uint32_t number) const noexcept {
        return ancestor_[number].value_or(number);
    }

    std::vector<std::uint32_t> semi_;
    std::vector<std::uint32_t> best_;
    std::vector<std::optional<std::uint32_t>> ancestor_;
    std::vector<std::uint32_t> path_;
};

// The immediate dominator of each number; that of the entry is the entry itself.
[[nodiscard]] std::vector<std::uint32_t> immediate_dominators(const DepthFirst& walk) {
    const auto size = static_cast<std::uint32_t>(walk.blocks.size());
    Forest forest{size};
    std::vector<std::uint32_t> immediate(size);
    std::vector<std::vector<std::uint32_t>> bucket(size);  // by semidominator
    for (std::uint32_t at = size; at-- > 1;) {
        for (const std::uint32_t from : walk.predecessors[at]) {
            forest.lower_semi(at, forest.semi(forest.evaluate(from)));
        }
        bucket[forest.semi(at)].push_back(at);
        const std::uint32_t parent = walk.parent[at];
        forest.link(parent, at);
        for (const std::uint32_t waiting : bucket[parent]) {
            const std::uint32_t least = forest.evaluate(waiting);
            immediate[waiting] = forest.semi(least) < forest.semi(waiting) ? least : parent;
        }
        bucket[parent].clear();
    }
    for (std::uint32_t at = 1; at < size; ++at) {
        if (immediate[at] != forest.semi(at)) {
            immediate[at] = immediate[immediate[at]];
        }
    }
    return immediate;
}

}  // namespace

std::vector<BlockId> successors(const Terminator& end) {
    if (const auto* jump = std::get_if<Jump>(&end)) {
        return {jump->target};
    }
    if (const auto* branch = std::get_if<Branch>(&end)) {
        return {branch->on_true, branch->on_false};
    }
    if (const auto* test = std::get_if<CaseTest>(&end)) {
        return {test->on_match, test->on_other};
    }
    return {};
}

Dominators::Dominators(const Graph& graph)
    : immediate_(graph.blocks.size()), children_(graph.blocks.size()), pre_(graph.blocks.size()),
      post_(graph.blocks.size()) {
    const DepthFirst walk = depth_first(graph);
    const std::vector<std::uint32_t> immediate = immediate_dominators(walk);
    for (std::size_t at = 1; at < walk.blocks.size(); ++at) {
        const BlockId block = walk.blocks[at];
        const BlockId above = walk.blocks[immediate[at]];
        immediate_[block.index] = above;
        children_[above.index].push_back(block);
    }
    number();
}

void Dominators::number() {
    if (immediate_.empty()) {
        return;
    }
    std::uint32_t clock = 0;
    // A block that is waiting, and whether its children are done.
    std::vector<std::pair<BlockId, bool>> waiting{{BlockId{.index = 0}, false}};
    while (!waiting.empty()) {
        const auto [block, done] = waiting.back();
        waiting.pop_back();
        if (done) {
            post_[block.index] = ++clock;
            continue;
        }
        pre_[block.index] = ++clock;
        preorder_.push_back(block);
        waiting.emplace_back(block, true);
        for (const BlockId child : children_[block.index] | std::views::reverse) {
            waiting.emplace_back(child, false);
        }
    }
}

bool Dominators::reached(BlockId block) const noexcept { return pre_[block.index] != 0; }

bool Dominators::dominates(BlockId a, BlockId b) const noexcept {
    return pre_[a.index] <= pre_[b.index] && post_[b.index] <= post_[a.index];
}

std::optional<BlockId> Dominators::immediate(BlockId block) const noexcept {
    return immediate_[block.index];
}

std::span<const BlockId> Dominators::preorder() const noexcept { return preorder_; }

std::span<const BlockId> Dominators::children(BlockId block) const noexcept {
    return children_[block.index];
}

}  // namespace nex::analysis::flow::detail
