#include "analysis/persistent_arrays.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis {

namespace {

// The bits of a position that one height takes.
constexpr auto kBits = static_cast<std::size_t>(std::bit_width(kFanout - 1));

// The elements under an item of a node at the height.
[[nodiscard]] constexpr std::size_t span_of_item(std::size_t height) noexcept {
    return std::size_t{1} << (kBits * height);
}

}  // namespace

std::size_t PersistentArrays::Hash::operator()(std::uint32_t at) const noexcept {
    const Node& node = (*nodes_)[at];
    std::size_t hash = (std::size_t{node.height} << 8U) | node.count;
    for (const std::uint32_t item : std::span{node.items}.first(node.count)) {
        hash ^= item + std::size_t{0x9e3779b97f4a7c15} + (hash << 6U) + (hash >> 2U);
    }
    return hash;
}

bool PersistentArrays::Equal::operator()(std::uint32_t one, std::uint32_t other) const noexcept {
    return (*nodes_)[one] == (*nodes_)[other];
}

PersistentArrays::PersistentArrays()
    : nodes_{std::make_unique<std::vector<Node>>()}, interned_{0, Hash{*nodes_}, Equal{*nodes_}} {
    static_cast<void>(stored(0, {}));  // the empty array is number 0
}

// The node is added, then taken back where an equal one is there already.
ArrayRef PersistentArrays::stored(std::uint8_t height, std::span<const std::uint32_t> items) {
    Node node{.size = 0,
              .nonzero = 0,
              .height = height,
              .count = static_cast<std::uint8_t>(items.size()),
              .items = {}};
    std::ranges::copy(items, node.items.begin());
    for (const std::uint32_t item : items) {
        node.size += height == 0 ? 1U : (*nodes_)[item].size;
        node.nonzero +=
            height == 0 ? static_cast<std::uint32_t>(item != 0) : (*nodes_)[item].nonzero;
    }
    const auto next = static_cast<std::uint32_t>(nodes_->size());
    nodes_->push_back(node);
    const auto [found, added] = interned_.insert(next);
    if (!added) {
        nodes_->pop_back();
    }
    return ArrayRef{.index = *found};
}

// The leaves, then the nodes of each height above. A group of one is passed up as it is: an array
// of that length has no node above it.
ArrayRef PersistentArrays::make(std::span<const std::uint32_t> elements) {
    if (elements.empty()) {
        return {};
    }
    std::vector<std::uint32_t> level;
    for (std::size_t from = 0; from < elements.size(); from += kFanout) {
        const std::size_t count = std::min(kFanout, elements.size() - from);
        level.push_back(stored(0, elements.subspan(from, count)).index);
    }
    for (std::uint8_t height = 1; level.size() > 1; ++height) {
        std::vector<std::uint32_t> above;
        for (std::size_t from = 0; from < level.size(); from += kFanout) {
            const auto group =
                std::span{level}.subspan(from, std::min(kFanout, level.size() - from));
            above.push_back(group.size() == 1 ? group.front() : stored(height, group).index);
        }
        level = std::move(above);
    }
    return ArrayRef{.index = level.front()};
}

// At each height, the full children of it, all one node, and then the array of what is left.
ArrayRef PersistentArrays::filled(std::size_t size, std::uint32_t element) {
    if (size == 0) {
        return {};
    }
    const auto [at, added] = filled_.try_emplace({size, element});
    if (!added) {
        return at->second;
    }
    std::uint8_t height = 0;
    while (size > span_of_item(height + std::size_t{1})) {
        ++height;
    }
    std::array<std::uint32_t, kFanout> items{};
    items.fill(element);
    // What is left below the height reached, and the node of as many elements as one item there.
    std::optional<ArrayRef> rest;
    ArrayRef full{};
    const std::size_t low = height == 0 ? size : size % kFanout;
    if (low != 0) {
        rest = stored(0, std::span{items}.first(low));
    }
    if (height > 0) {
        full = stored(0, items);
    }
    for (std::uint8_t level = 1; level <= height; ++level) {
        const std::size_t value =
            level == height ? size : size % span_of_item(level + std::size_t{1});
        const std::size_t whole = value / span_of_item(level);
        items.fill(full.index);
        if (whole > 1 || (whole == 1 && rest)) {
            std::size_t count = whole;
            if (rest) {
                items.at(count++) = rest->index;
            }
            rest = stored(level, std::span{items}.first(count));
        } else if (whole == 1) {
            rest = full;
        }
        if (level < height) {
            items.fill(full.index);
            full = stored(level, items);
        }
    }
    at->second = rest.value_or(ArrayRef{});
    return at->second;
}

std::uint32_t PersistentArrays::at(ArrayRef array, std::size_t position) const noexcept {
    const Node* found = &node(array);
    std::size_t left = position;
    while (found->height > 0) {
        const std::size_t below = span_of_item(found->height);
        found = &node(ArrayRef{.index = std::span{found->items}[left / below]});
        left %= below;
    }
    return std::span{found->items}[left];
}

ArrayRef PersistentArrays::set(ArrayRef array, std::size_t position, std::uint32_t element) {
    // The nodes on the way down, each with the item that leads on.
    std::vector<std::pair<Node, std::size_t>> path;
    ArrayRef next = array;
    std::size_t left = position;
    while (true) {
        const Node copy = node(next);
        const std::size_t below = span_of_item(copy.height);
        path.emplace_back(copy, left / below);
        if (copy.height == 0) {
            break;
        }
        next = ArrayRef{.index = copy.items.at(left / below)};
        left %= below;
    }
    ArrayRef made{};
    std::uint32_t item = element;
    for (auto& [copy, child] : path | std::views::reverse) {
        copy.items.at(child) = item;
        made = stored(copy.height, std::span{copy.items}.first(copy.count));
        item = made.index;
    }
    return made;
}

std::optional<ArrayRef> PersistentArrays::open_merge(std::vector<ArrayRef> arrays,
                                                     std::vector<Merging>& stack) const {
    const ArrayRef first = arrays.front();
    std::erase_if(arrays, [this](ArrayRef part) { return node(part).nonzero == 0; });
    if (arrays.size() < 2) {
        return arrays.empty() ? first : arrays.front();
    }
    stack.push_back(Merging{.arrays = std::move(arrays)});
    return std::nullopt;
}

std::vector<ArrayRef> PersistentArrays::children_at(std::span<const ArrayRef> arrays,
                                                    std::size_t at) const {
    std::vector<ArrayRef> children;
    children.reserve(arrays.size());
    for (const ArrayRef part : arrays) {
        children.push_back(ArrayRef{.index = std::span{node(part).items}[at]});
    }
    return children;
}

ArrayRef PersistentArrays::restrict(ArrayRef array, ArrayRef mask) {
    struct Frame {
        ArrayRef array;
        ArrayRef mask;
        std::array<std::uint32_t, kFanout> items{};
        std::size_t next{};  // the items found
    };

    std::vector<Frame> stack;
    // The result where the whole of one of the two decides it, and else a frame.
    const auto open = [this, &stack](ArrayRef of, ArrayRef by) -> std::optional<ArrayRef> {
        const std::uint32_t size = node(of).size;
        if (node(of).nonzero == 0 || node(by).nonzero == size) {
            return of;
        }
        if (node(by).nonzero == 0) {
            return filled(size, 0);
        }
        if (const auto known = restricted_.find({of, by}); known != restricted_.end()) {
            return known->second;
        }
        stack.push_back(Frame{.array = of, .mask = by});
        return std::nullopt;
    };
    std::optional<ArrayRef> found = open(array, mask);
    while (!stack.empty()) {
        Frame& frame = stack.back();
        if (found) {
            frame.items.at(frame.next++) = found->index;
            found.reset();
        }
        const std::uint8_t height = node(frame.array).height;
        const std::size_t count = node(frame.array).count;
        if (height > 0 && frame.next < count) {
            const ArrayRef of{.index = node(frame.array).items.at(frame.next)};
            const ArrayRef by{.index = node(frame.mask).items.at(frame.next)};
            found = open(of, by);  // may move the frames
            continue;
        }
        if (height == 0) {
            for (std::size_t at = 0; at < count; ++at) {
                frame.items.at(at) =
                    node(frame.mask).items.at(at) != 0 ? node(frame.array).items.at(at) : 0;
            }
        }
        found = stored(height, std::span{frame.items}.first(count));
        restricted_.emplace(std::pair{frame.array, frame.mask}, *found);
        stack.pop_back();
    }
    return found.value_or(ArrayRef{});
}

}  // namespace nex::analysis
