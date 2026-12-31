// Arrays of numbers as hash-consed tries, which hold the type arguments of a TypeTable. The shape
// of an array follows from its length alone: up to kFanout elements are one node, and a longer one
// has a node whose children are the arrays of its first kFanout to the h elements, of the next ones
// and so on. Every node is interned, so equal arrays have equal handles and share what is equal in
// them. Nothing recurses, and the numbers are given in the order of creation.
#pragma once

#include "analysis/flat_map.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace nex::analysis {

inline constexpr std::size_t kFanout = 16;

// The nodes on a path from the node of an array down to a leaf, at most, one for each height: a
// size fits in 32 bits, and each height takes as many of them as number an item.
inline constexpr std::size_t kMaxPath =
    (32 + static_cast<std::size_t>(std::bit_width(kFanout - 1)) - 1) /
    static_cast<std::size_t>(std::bit_width(kFanout - 1));

// An array of PersistentArrays. The default is the empty one.
struct ArrayRef {
    std::uint32_t index{};

    friend auto operator<=>(const ArrayRef&, const ArrayRef&) = default;
};

// What stands for two elements that both arrays hold at one place, and whether they go together.
struct Combined {
    std::uint32_t element{};
    bool fits{};
};

// A merge of two arrays, and whether all that was combined for it goes together.
struct Merged {
    ArrayRef array;
    bool fits{true};
};

// The merges made with one combine, by the two arrays in their order.
using MergeMemo = FlatMap<2, Merged>;  // by the numbers of the two

class PersistentArrays {
public:
    // One node of an array: elements at height 0, the numbers of its children above it.
    struct Node {
        std::uint32_t size{};     // the elements of the array
        std::uint32_t nonzero{};  // those of them that are not 0
        std::uint8_t height{};
        std::uint8_t count{};  // the items in use
        std::array<std::uint32_t, kFanout> items{};

        friend bool operator==(const Node&, const Node&) = default;
    };

    PersistentArrays();

    // O(elements).
    [[nodiscard]] ArrayRef make(std::span<const std::uint32_t> elements);
    // So many times the element. O(height), and found once for each.
    [[nodiscard]] ArrayRef filled(std::size_t size, std::uint32_t element);
    [[nodiscard]] std::uint32_t at(ArrayRef array, std::size_t position) const noexcept;
    // A copy of the path to the position. O(kFanout * height).
    [[nodiscard]] ArrayRef set(ArrayRef array, std::size_t position, std::uint32_t element);

    // The array of the size with these elements first: zeros follow where it is longer than they
    // are, and those past the size are dropped. O(kFanout * height).
    [[nodiscard]] ArrayRef resized(ArrayRef array, std::size_t size);

    // The array whose node has these items: elements at height 0, and above it the numbers of
    // arrays of the sizes that the shape asks there.
    [[nodiscard]] ArrayRef stored(std::uint8_t height, std::span<const std::uint32_t> items);

    // The reference is valid until the next call that adds a node.
    [[nodiscard]] const Node& node(ArrayRef array) const noexcept { return (*nodes_)[array.index]; }

    // The nodes made so far, the empty array's among them: the numbers in use are those below it.
    [[nodiscard]] std::size_t count() const noexcept { return nodes_->size(); }

    // The pairs of nodes that restrict has kept.
    [[nodiscard]] std::size_t restrictions() const noexcept { return restricted_.size(); }

    // Merges arrays of one length, at least one and at most kFanout, in one pass. Where one alone
    // has an element that is not 0, the result takes it, and where several do, combine(earlier,
    // later) of them in the order of the arrays. A part that all but one array hold as 0 is taken
    // as it is.
    template <class Combine>
        requires std::invocable<Combine&, std::uint32_t, std::uint32_t>
    [[nodiscard]] ArrayRef merge(std::span<const ArrayRef> arrays, Combine combine);

    // Merges two arrays of one length. Where one alone has an element that is not 0, the result
    // takes it, and where both do, combine(first, second) of them. What a pair of nodes gives is
    // kept in the memo, whose merges are all of this combine, so each pair is walked once. Equal
    // arrays are walked too: combine need not give an element back.
    template <class Combine>
        requires std::is_invocable_r_v<Combined, Combine&, std::uint32_t, std::uint32_t>
    [[nodiscard]] Merged merge(ArrayRef first, ArrayRef second, MergeMemo& memo, Combine combine);

    // The array where the mask, of the same length, is not 0, and 0 elsewhere. A part that the mask
    // keeps whole is taken as it is, and a part with at most kFanout elements that are not 0 is
    // found by their places. A pair of nodes is kept where its walk goes down into several
    // children, so it is made once; any other costs O(kFanout * height) to make again.
    [[nodiscard]] ArrayRef restrict(ArrayRef array, ArrayRef mask);

private:
    // The hash of a node, from what it holds.
    [[nodiscard]] static std::size_t hash_of(const Node& node) noexcept;
    // The slot of the table that holds a node equal to this one, or else the free one where it
    // goes. The slots are a power of two in number, and not all taken.
    [[nodiscard]] std::size_t slot_of(const Node& node) const noexcept;
    void grow_table();

    // The parts of a merge that is under way, at most one for each height.
    struct Merging {
        // Those with an element that is not 0, two or more: the first held of them.
        std::array<ArrayRef, kFanout> arrays{};
        std::size_t held{};
        std::array<std::uint32_t, kFanout> items{};
        std::size_t next{};  // the items found
    };

    [[nodiscard]] static std::span<const ArrayRef> parts_of(const Merging& frame) noexcept {
        return std::span{frame.arrays}.first(frame.held);
    }

    // restrict of the two nodes where one of them decides it, where the array holds few elements
    // or where the pair has been restricted; else nullopt.
    [[nodiscard]] std::optional<ArrayRef> restrict_directly(ArrayRef array, ArrayRef mask);
    // restrict for an array with at most kFanout elements that are not 0: they are looked up in
    // the mask one by one. Nothing is kept of the pair, whose walk costs no more than what it
    // holds.
    [[nodiscard]] ArrayRef restrict_sparse(ArrayRef array, ArrayRef mask);
    // The place and the value of the element that is not 0 after so many of them.
    [[nodiscard]] std::pair<std::size_t, std::uint32_t>
    element_after(ArrayRef array, std::size_t skipped) const noexcept;

    // The result where no more than one of the arrays has anything, and else the first frame, with
    // room in the stack for one of each height.
    [[nodiscard]] std::optional<ArrayRef> open_merge(std::span<const ArrayRef> arrays,
                                                     std::vector<Merging>& stack) const;
    // open_merge of the arrays under the item at this place of each of these.
    [[nodiscard]] std::optional<ArrayRef> open_children(std::span<const ArrayRef> arrays,
                                                        std::size_t at,
                                                        std::vector<Merging>& stack) const;

    // The elements of two leaves merged into items; whether all that was combined fits.
    template <class Combine>
    [[nodiscard]] bool merge_leaves(ArrayRef first, ArrayRef second, std::span<std::uint32_t> items,
                                    Combine& combine) const;

    // The items of a frame over leaves, place by place.
    template <class Combine>
    void combine_elements(Merging& frame, std::size_t count, Combine& combine) const;

    // Held apart, so that moving the store moves no node that the table reads.
    std::unique_ptr<std::vector<Node>> nodes_;
    // The interned nodes: the number of a node plus 1 in the slot that its hash probes to, or 0
    // where free. An open table of numbers holds a node for little more than the node, where a set
    // of them holds each in a node of its own (a table of many instances has millions of them).
    std::vector<std::uint32_t> table_;
    FlatMap<2, ArrayRef> filled_;      // by size and element
    FlatMap<2, ArrayRef> restricted_;  // by array and mask
};

template <class Combine>
void PersistentArrays::combine_elements(Merging& frame, std::size_t count, Combine& combine) const {
    for (std::size_t at = 0; at < count; ++at) {
        std::uint32_t merged = 0;
        for (const ArrayRef part : parts_of(frame)) {
            const std::uint32_t element = std::span{node(part).items}[at];
            if (element != 0) {
                merged = merged == 0 ? element : combine(merged, element);
            }
        }
        std::span{frame.items}[at] = merged;
    }
}

template <class Combine>
    requires std::invocable<Combine&, std::uint32_t, std::uint32_t>
ArrayRef PersistentArrays::merge(std::span<const ArrayRef> arrays, Combine combine) {
    std::vector<Merging> stack;
    std::optional<ArrayRef> found = open_merge(arrays, stack);
    while (!stack.empty()) {
        Merging& frame = stack.back();
        if (found) {
            std::span{frame.items}[frame.next++] = found->index;
            found.reset();
        }
        const std::uint8_t height = node(frame.arrays.front()).height;
        const std::size_t count = node(frame.arrays.front()).count;
        if (height > 0 && frame.next < count) {
            found = open_children(parts_of(frame), frame.next, stack);
            continue;
        }
        if (height == 0) {
            combine_elements(frame, count, combine);
        }
        found = stored(height, std::span{frame.items}.first(count));
        stack.pop_back();
    }
    return found.value_or(ArrayRef{});
}

template <class Combine>
    requires std::is_invocable_r_v<Combined, Combine&, std::uint32_t, std::uint32_t>
Merged PersistentArrays::merge(ArrayRef first, ArrayRef second, MergeMemo& memo, Combine combine) {
    // The parts of a merge that is under way, at most one for each height.
    struct Frame {
        ArrayRef first;
        ArrayRef second;
        std::array<std::uint32_t, kFanout> items{};
        std::size_t next{};  // the items found
        bool fits{true};
    };

    std::array<Frame, kMaxPath> stack{};
    std::size_t depth = 0;
    // The result where one side has nothing or the pair has been merged, and else a frame.
    const auto open = [this, &stack, &depth, &memo](ArrayRef one,
                                                    ArrayRef other) -> std::optional<Merged> {
        if (node(other).nonzero == 0) {
            return Merged{.array = one};
        }
        if (node(one).nonzero == 0) {
            return Merged{.array = other};
        }
        if (const std::optional<Merged> known = memo.find({one.index, other.index})) {
            return known;
        }
        stack.at(depth++) = Frame{.first = one, .second = other};
        return std::nullopt;
    };
    std::optional<Merged> found = open(first, second);
    while (depth > 0) {
        Frame& frame = stack.at(depth - 1);
        if (found) {
            std::span{frame.items}[frame.next++] = found->array.index;
            frame.fits = frame.fits && found->fits;
            found.reset();
        }
        const std::uint8_t height = node(frame.first).height;
        const std::size_t count = node(frame.first).count;
        if (height > 0 && frame.next < count) {
            const ArrayRef one{.index = std::span{node(frame.first).items}[frame.next]};
            const ArrayRef other{.index = std::span{node(frame.second).items}[frame.next]};
            found = open(one, other);
            continue;
        }
        if (height == 0) {
            const bool fits = merge_leaves(frame.first, frame.second,
                                           std::span{frame.items}.first(count), combine);
            frame.fits = frame.fits && fits;
        }
        found = Merged{.array = stored(height, std::span{frame.items}.first(count)),
                       .fits = frame.fits};
        memo.insert({frame.first.index, frame.second.index}, *found);
        --depth;
    }
    return found.value_or(Merged{});
}

template <class Combine>
bool PersistentArrays::merge_leaves(ArrayRef first, ArrayRef second, std::span<std::uint32_t> items,
                                    Combine& combine) const {
    bool fits = true;
    for (std::size_t at = 0; at < items.size(); ++at) {
        const std::uint32_t one = std::span{node(first).items}[at];
        const std::uint32_t other = std::span{node(second).items}[at];
        if (one == 0 || other == 0) {
            items[at] = one == 0 ? other : one;
            continue;
        }
        const Combined made = combine(one, other);
        items[at] = made.element;
        fits = fits && made.fits;
    }
    return fits;
}

}  // namespace nex::analysis
