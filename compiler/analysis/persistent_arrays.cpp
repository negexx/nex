#include "analysis/persistent_arrays.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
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

// The height of the node of an array of the size.
[[nodiscard]] constexpr std::size_t height_of(std::size_t size) noexcept {
    std::size_t height = 0;
    while (size > span_of_item(height + 1)) {
        ++height;
    }
    return height;
}

// The slots of the table of nodes when the first one is made.
constexpr std::size_t kFirstSlots = 16;

}  // namespace

std::size_t PersistentArrays::hash_of(const Node& node) noexcept {
    // The mixing of FlatMap: each item is multiplied in and its high half folded down, so that
    // items that differ a little give hashes that differ in the low bits too.
    constexpr std::uint64_t kMultiplier = 0x9e37'79b9'7f4a'7c15;
    constexpr unsigned kHalf = 32;
    std::uint64_t hash = (std::uint64_t{node.height} << 8U) | node.count;
    for (const std::uint32_t item : std::span{node.items}.first(node.count)) {
        hash = (hash ^ item) * kMultiplier;
        hash ^= hash >> kHalf;
    }
    return static_cast<std::size_t>(hash);
}

std::size_t PersistentArrays::slot_of(const Node& node) const noexcept {
    const std::size_t mask = table_.size() - 1;
    std::size_t slot = hash_of(node) & mask;
    while (table_[slot] != 0 && !((*nodes_)[table_[slot] - 1] == node)) {
        slot = (slot + 1) & mask;
    }
    return slot;
}

void PersistentArrays::grow_table() {
    // A power of two that is at least twice the nodes in number, whatever the table was.
    table_.assign(std::bit_ceil(std::max(kFirstSlots, 2 * (nodes_->size() + 1))), 0);
    for (std::size_t at = 0; at < nodes_->size(); ++at) {
        table_[slot_of((*nodes_)[at])] = static_cast<std::uint32_t>(at + 1);
    }
}

PersistentArrays::PersistentArrays() : nodes_{std::make_unique<std::vector<Node>>()} {
    static_cast<void>(stored(0, {}));  // the empty array is number 0
}

// The node is looked up where its hash probes to, and added where no equal one is there.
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
    // Half of the slots at most are taken, so a probe ends soon.
    if (2 * (nodes_->size() + 1) > table_.size()) {
        grow_table();
    }
    const std::size_t slot = slot_of(node);
    if (table_[slot] != 0) {
        return ArrayRef{.index = table_[slot] - 1};
    }
    nodes_->push_back(node);
    table_[slot] = static_cast<std::uint32_t>(nodes_->size());
    return ArrayRef{.index = static_cast<std::uint32_t>(nodes_->size() - 1)};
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
    // A node counts its elements in 32 bits, so the size of an array fits in one.
    const std::array<std::uint32_t, 2> key{static_cast<std::uint32_t>(size), element};
    if (const std::optional<ArrayRef> found = filled_.find(key)) {
        return *found;
    }
    const auto height = static_cast<std::uint8_t>(height_of(size));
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
    const ArrayRef made = rest.value_or(ArrayRef{});
    filled_.insert(key, made);
    return made;
}

// Only the last child that is kept differs from a child of the array or from an array of zeros, so
// one way down is made anew.
ArrayRef PersistentArrays::resized(ArrayRef array, std::size_t size) {
    if (size == 0) {
        return {};
    }
    const auto child_of = [this](ArrayRef parent, std::size_t at) {
        return ArrayRef{.index = std::span{node(parent).items}[at]};
    };
    // The place of the item that leads on, among the items of an array of this height and size.
    const auto last_kept = [this](ArrayRef from, std::size_t height, std::size_t target) {
        const std::size_t held = node(from).height < height ? 1 : node(from).count;
        return std::min(held, ((target - 1) / span_of_item(height)) + 1) - 1;
    };
    std::array<std::pair<ArrayRef, std::size_t>, kMaxPath> path{};  // each with the size it gets
    std::size_t length = 0;
    ArrayRef next = array;
    std::size_t target = size;
    while (true) {
        const std::size_t height = height_of(target);
        // An array that is higher than the one to make holds it in its first child.
        while (node(next).height > height) {
            next = child_of(next, 0);
        }
        if (node(next).size == target || height == 0) {
            break;
        }
        path.at(length++) = {next, target};
        const std::size_t at = last_kept(next, height, target);
        if (node(next).height == height) {
            next = child_of(next, at);
        }
        target = std::min(span_of_item(height), target - (at * span_of_item(height)));
    }

    std::array<std::uint32_t, kFanout> items{};
    ArrayRef made = next;
    if (node(next).size != target) {
        std::ranges::copy(
            std::span{node(next).items}.first(std::min<std::size_t>(node(next).count, target)),
            items.begin());
        made = stored(0, std::span{items}.first(target));
    }
    for (const auto& [from, outer] : std::span{path}.first(length) | std::views::reverse) {
        const std::size_t height = height_of(outer);
        const std::size_t below = span_of_item(height);
        const std::size_t count = (outer + below - 1) / below;
        const std::size_t at = last_kept(from, height, outer);
        items = {};
        std::ranges::copy(std::span{node(from).items}.first(at), items.begin());
        items.at(at) = made.index;
        for (std::size_t after = at + 1; after < count; ++after) {
            items.at(after) = filled(std::min(below, outer - (after * below)), 0).index;
        }
        made = stored(static_cast<std::uint8_t>(height), std::span{items}.first(count));
    }
    return made;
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
    std::array<std::pair<Node, std::size_t>, kMaxPath> path{};
    std::size_t length = 0;
    ArrayRef next = array;
    std::size_t left = position;
    while (true) {
        const Node copy = node(next);
        const std::size_t below = span_of_item(copy.height);
        path.at(length++) = {copy, left / below};
        if (copy.height == 0) {
            break;
        }
        next = ArrayRef{.index = copy.items.at(left / below)};
        left %= below;
    }
    ArrayRef made{};
    std::uint32_t item = element;
    for (auto& [copy, child] : std::span{path}.first(length) | std::views::reverse) {
        copy.items.at(child) = item;
        made = stored(copy.height, std::span{copy.items}.first(copy.count));
        item = made.index;
    }
    return made;
}

std::optional<ArrayRef> PersistentArrays::open_merge(std::span<const ArrayRef> arrays,
                                                     std::vector<Merging>& stack) const {
    assert(arrays.size() <= kFanout);
    Merging frame{};
    for (const ArrayRef part : arrays) {
        if (node(part).nonzero != 0) {
            frame.arrays.at(frame.held++) = part;
        }
    }
    if (frame.held < 2) {
        return frame.held == 0 ? arrays.front() : frame.arrays.front();
    }
    stack.reserve(node(frame.arrays.front()).height + std::size_t{1});
    stack.push_back(frame);
    return std::nullopt;
}

std::optional<ArrayRef> PersistentArrays::open_children(std::span<const ArrayRef> arrays,
                                                        std::size_t at,
                                                        std::vector<Merging>& stack) const {
    const auto child = [this, at](ArrayRef part) {
        return ArrayRef{.index = std::span{node(part).items}[at]};
    };
    const auto has_elements = [this, &child](ArrayRef part) {
        return node(child(part)).nonzero != 0;
    };
    const auto first = std::ranges::find_if(arrays, has_elements);
    if (first == arrays.end()) {
        return child(arrays.front());  // of zeros, as every other of them
    }
    const auto second = std::find_if(std::next(first), arrays.end(), has_elements);
    if (second == arrays.end()) {
        return child(*first);
    }
    Merging frame{};
    frame.arrays.at(frame.held++) = child(*first);
    for (auto part = second; part != arrays.end(); ++part) {
        if (has_elements(*part)) {
            frame.arrays.at(frame.held++) = child(*part);
        }
    }
    stack.push_back(frame);
    return std::nullopt;
}

std::pair<std::size_t, std::uint32_t>
PersistentArrays::element_after(ArrayRef array, std::size_t skipped) const noexcept {
    const Node* found = &node(array);
    std::size_t left = skipped;
    std::size_t place = 0;
    std::size_t item = 0;
    while (found->height > 0) {
        const Node* child = &node(ArrayRef{.index = std::span{found->items}[item]});
        if (left >= child->nonzero) {
            left -= child->nonzero;
            ++item;
            continue;
        }
        place += item * span_of_item(found->height);
        found = child;
        item = 0;
    }
    while (std::span{found->items}[item] == 0 || left > 0) {
        left -= std::span{found->items}[item] == 0 ? 0U : 1U;
        ++item;
    }
    return {place + item, std::span{found->items}[item]};
}

ArrayRef PersistentArrays::restrict_sparse(ArrayRef array, ArrayRef mask) {
    const std::size_t held = node(array).nonzero;
    std::array<std::pair<std::size_t, std::uint32_t>, kFanout> kept{};  // places and elements
    std::size_t count = 0;
    for (std::size_t skipped = 0; skipped < held; ++skipped) {
        const auto [place, element] = element_after(array, skipped);
        if (at(mask, place) != 0) {
            std::span{kept}[count++] = {place, element};
        }
    }
    if (count == held) {
        return array;
    }
    ArrayRef made = filled(node(array).size, 0);
    for (const auto& [place, element] : std::span{kept}.first(count)) {
        made = set(made, place, element);
    }
    return made;
}

std::optional<ArrayRef> PersistentArrays::restrict_directly(ArrayRef array, ArrayRef mask) {
    const std::uint32_t size = node(array).size;
    if (node(array).nonzero == 0 || node(mask).nonzero == size) {
        return array;
    }
    if (node(mask).nonzero == 0) {
        return mask;  // of the same length, so it is the array of as many zeros
    }
    if (node(array).nonzero <= kFanout) {
        return restrict_sparse(array, mask);
    }
    return restricted_.find({array.index, mask.index});
}

ArrayRef PersistentArrays::restrict(ArrayRef array, ArrayRef mask) {
    if (const std::optional<ArrayRef> found = restrict_directly(array, mask)) {
        return *found;
    }

    struct Frame {
        ArrayRef array;
        ArrayRef mask;
        std::array<std::uint32_t, kFanout> items{};
        std::size_t next{};    // the items found
        std::size_t walked{};  // the items that had to be gone down into
    };

    // At most one frame for each height.
    std::array<Frame, kMaxPath> stack{};
    stack.front() = Frame{.array = array, .mask = mask};
    std::size_t depth = 1;
    std::optional<ArrayRef> found;
    while (depth > 0) {
        Frame& frame = stack.at(depth - 1);
        if (found) {
            frame.items.at(frame.next++) = found->index;
            found.reset();
        }
        const std::uint8_t height = node(frame.array).height;
        const std::size_t count = node(frame.array).count;
        if (height > 0 && frame.next < count) {
            const ArrayRef of{.index = node(frame.array).items.at(frame.next)};
            const ArrayRef by{.index = node(frame.mask).items.at(frame.next)};
            found = restrict_directly(of, by);
            if (!found) {
                ++frame.walked;
                stack.at(depth++) = Frame{.array = of, .mask = by};
            }
            continue;
        }
        if (height == 0) {
            for (std::size_t at = 0; at < count; ++at) {
                frame.items.at(at) =
                    node(frame.mask).items.at(at) != 0 ? node(frame.array).items.at(at) : 0;
            }
        }
        found = stored(height, std::span{frame.items}.first(count));
        if (frame.walked > 1) {
            restricted_.insert({frame.array.index, frame.mask.index}, *found);
        }
        --depth;
    }
    return found.value_or(ArrayRef{});
}

}  // namespace nex::analysis
