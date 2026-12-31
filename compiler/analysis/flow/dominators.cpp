#include "analysis/flow/dominators.hpp"

#include "analysis/flow/graph.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <numeric>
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
    std::pmr::vector<BlockId> blocks;        // by number
    std::pmr::vector<std::uint32_t> parent;  // by number; 0 for the entry
    // The predecessors of number n are predecessors[first[n]] up to predecessors[first[n + 1]],
    // in the order of the numbers that lead to it.
    std::pmr::vector<std::uint32_t> first;  // by number, and one past the last
    std::pmr::vector<std::uint32_t> predecessors;
};

// The bytes that the scratch of one tree may take from the stack.
constexpr std::size_t kScratchBytes = 4096;
// The bytes that the walk that numbers a tree may take from the stack: enough for 62 blocks.
constexpr std::size_t kWalkBytes = 512;

[[nodiscard]] DepthFirst depth_first(const Graph& graph, std::pmr::memory_resource* memory) {
    DepthFirst walk{.blocks = std::pmr::vector<BlockId>{memory},
                    .parent = std::pmr::vector<std::uint32_t>{memory},
                    .first = std::pmr::vector<std::uint32_t>{memory},
                    .predecessors = std::pmr::vector<std::uint32_t>{memory}};
    std::pmr::vector<std::optional<std::uint32_t>> numbers(graph.blocks.size(), memory);
    // Each block that is waiting, with the number of the block that led to it.
    std::pmr::vector<std::pair<BlockId, std::uint32_t>> waiting{memory};
    waiting.reserve(graph.blocks.size() + 1);
    walk.blocks.reserve(graph.blocks.size());
    walk.parent.reserve(graph.blocks.size());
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
        const Targets next = targets(graph.blocks[block.index].terminator);
        for (const BlockId target : next | std::views::reverse) {
            waiting.emplace_back(target, number);
        }
    }
    // Counted, then summed to where each list ends, then filled from the back.
    walk.first.resize(walk.blocks.size() + 1);
    for (const BlockId block : walk.blocks) {
        for (const BlockId target : targets(graph.blocks[block.index].terminator)) {
            if (const std::optional<std::uint32_t> to = numbers[target.index]) {
                ++walk.first[*to];
            }
        }
    }
    std::partial_sum(walk.first.begin(), walk.first.end(), walk.first.begin());
    walk.predecessors.resize(walk.first.back());
    for (auto from = static_cast<std::uint32_t>(walk.blocks.size()); from-- > 0;) {
        const Targets next = targets(graph.blocks[walk.blocks[from].index].terminator);
        for (const BlockId target : next | std::views::reverse) {
            if (const std::optional<std::uint32_t> to = numbers[target.index]) {
                walk.predecessors[--walk.first[*to]] = from;
            }
        }
    }
    return walk;
}

// The forest of the numbers that are linked so far, which finds on the way from a number to its
// root the one with the smallest semidominator. Each path that is walked is shortened.
class Forest {
public:
    Forest(std::size_t size, std::pmr::memory_resource* memory)
        : semi_(size, memory), best_(size, memory), ancestor_(size, memory), path_{memory} {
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

    std::pmr::vector<std::uint32_t> semi_;
    std::pmr::vector<std::uint32_t> best_;
    std::pmr::vector<std::optional<std::uint32_t>> ancestor_;
    std::pmr::vector<std::uint32_t> path_;
};

// The immediate dominator of each number; that of the entry is the entry itself.
[[nodiscard]] std::pmr::vector<std::uint32_t>
immediate_dominators(const DepthFirst& walk, std::pmr::memory_resource* memory) {
    const auto size = static_cast<std::uint32_t>(walk.blocks.size());
    Forest forest{size, memory};
    std::pmr::vector<std::uint32_t> immediate(size, memory);
    // The numbers that wait for each semidominator, as lists: 0 ends one, as the entry never waits.
    std::pmr::vector<std::uint32_t> waits(size, memory);  // by semidominator: the first
    std::pmr::vector<std::uint32_t> next(size, memory);   // by number: the one after it
    for (std::uint32_t at = size; at-- > 1;) {
        for (std::uint32_t edge = walk.first[at]; edge < walk.first[at + 1]; ++edge) {
            const std::uint32_t from = walk.predecessors[edge];
            forest.lower_semi(at, forest.semi(forest.evaluate(from)));
        }
        next[at] = waits[forest.semi(at)];
        waits[forest.semi(at)] = at;
        const std::uint32_t parent = walk.parent[at];
        forest.link(parent, at);
        for (std::uint32_t waiting = waits[parent]; waiting != 0; waiting = next[waiting]) {
            const std::uint32_t least = forest.evaluate(waiting);
            immediate[waiting] = forest.semi(least) < forest.semi(waiting) ? least : parent;
        }
        waits[parent] = 0;
    }
    for (std::uint32_t at = 1; at < size; ++at) {
        if (immediate[at] != forest.semi(at)) {
            immediate[at] = immediate[immediate[at]];
        }
    }
    return immediate;
}

}  // namespace

Targets targets(const Terminator& end) noexcept {
    if (const auto* jump = std::get_if<Jump>(&end)) {
        return Targets{jump->target};
    }
    if (const auto* branch = std::get_if<Branch>(&end)) {
        return {branch->on_true, branch->on_false};
    }
    if (const auto* test = std::get_if<CaseTest>(&end)) {
        return {test->on_match, test->on_other};
    }
    return {};
}

std::vector<BlockId> successors(const Terminator& end) {
    const Targets next = targets(end);
    return {next.begin(), next.end()};
}

Dominators::Dominators(const Graph& graph)
    : immediate_(graph.blocks.size()), first_child_(graph.blocks.size() + 1),
      pre_(graph.blocks.size()), post_(graph.blocks.size()) {
    // What only the making of the tree needs: on the stack for a small graph, else one block.
    std::array<std::byte, kScratchBytes> buffer{};
    std::pmr::monotonic_buffer_resource memory{buffer.data(), buffer.size()};
    const DepthFirst walk = depth_first(graph, &memory);
    const std::pmr::vector<std::uint32_t> immediate = immediate_dominators(walk, &memory);
    for (std::size_t at = 1; at < walk.blocks.size(); ++at) {
        const BlockId block = walk.blocks[at];
        const BlockId above = walk.blocks[immediate[at]];
        immediate_[block.index] = above;
        ++first_child_[above.index];
    }
    std::partial_sum(first_child_.begin(), first_child_.end(), first_child_.begin());
    children_.resize(first_child_.back());
    // From the back, so that the children of each are in the order of their numbers.
    for (std::size_t at = walk.blocks.size(); at-- > 1;) {
        const BlockId block = walk.blocks[at];
        children_[--first_child_[walk.blocks[immediate[at]].index]] = block;
    }
    number();
}

void Dominators::number() {
    if (immediate_.empty()) {
        return;
    }
    std::uint32_t clock = 0;
    // A block that is waiting, and whether its children are done.
    using Waiting = std::pair<BlockId, bool>;
    const std::size_t most = children_.size() + 2;
    // On the stack for a small tree, else one block of the heap of just that size.
    std::array<std::byte, kWalkBytes> buffer{};
    std::pmr::monotonic_buffer_resource scratch{buffer.data(), buffer.size()};
    std::pmr::memory_resource* const memory =
        most * sizeof(Waiting) < kWalkBytes ? &scratch : std::pmr::new_delete_resource();
    std::pmr::vector<Waiting> waiting{memory};
    preorder_.reserve(children_.size() + 1);
    waiting.reserve(most);
    waiting.emplace_back(BlockId{.index = 0}, false);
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
        for (const BlockId child : children(block) | std::views::reverse) {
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
    return std::span{children_}.subspan(first_child_[block.index],
                                        first_child_[block.index + 1] - first_child_[block.index]);
}

}  // namespace nex::analysis::flow::detail
