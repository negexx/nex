// Arrays of numbers as hash-consed tries, which hold the type arguments of a TypeTable. The shape
// of an array follows from its length alone: up to kFanout elements are one node, and a longer one
// has a node whose children are the arrays of its first kFanout to the h elements, of the next ones
// and so on. Every node is interned, so equal arrays have equal handles and share what is equal in
// them. Nothing recurses, and the numbers are given in the order of creation.
#pragma once

#include <algorithm>
#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

namespace nex::analysis {

inline constexpr std::size_t kFanout = 16;

// An array of PersistentArrays. The default is the empty one.
struct ArrayRef {
    std::uint32_t index{};

    friend auto operator<=>(const ArrayRef&, const ArrayRef&) = default;
};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and unordered_set allocate on move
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

    // The array whose node has these items: elements at height 0, and above it the numbers of
    // arrays of the sizes that the shape asks there.
    [[nodiscard]] ArrayRef stored(std::uint8_t height, std::span<const std::uint32_t> items);

    // The reference is valid until the next call that adds a node.
    [[nodiscard]] const Node& node(ArrayRef array) const noexcept { return (*nodes_)[array.index]; }

    // The nodes made so far, the empty array's among them: the numbers in use are those below it.
    [[nodiscard]] std::size_t count() const noexcept { return nodes_->size(); }

    // Merges arrays of one length, at least one, in one pass. Where one alone has an element that
    // is not 0, the result takes it, and where several do, combine(earlier, later) of them in the
    // order of the arrays. A part that all but one array hold as 0 is taken as it is.
    template <class Combine>
        requires std::invocable<Combine&, std::uint32_t, std::uint32_t>
    [[nodiscard]] ArrayRef merge(std::span<const ArrayRef> arrays, Combine combine);

    // The array where the mask, of the same length, is not 0, and 0 elsewhere. A part that the mask
    // keeps whole is taken as it is, and each other pair of nodes is restricted once.
    [[nodiscard]] ArrayRef restrict(ArrayRef array, ArrayRef mask);

private:
    // The set holds the numbers of the nodes, each of which it reads where they are stored.
    class Hash {
    public:
        explicit Hash(const std::vector<Node>& nodes) noexcept : nodes_{&nodes} {}

        [[nodiscard]] std::size_t operator()(std::uint32_t at) const noexcept;

    private:
        const std::vector<Node>* nodes_;
    };

    class Equal {
    public:
        explicit Equal(const std::vector<Node>& nodes) noexcept : nodes_{&nodes} {}

        [[nodiscard]] bool operator()(std::uint32_t one, std::uint32_t other) const noexcept;

    private:
        const std::vector<Node>* nodes_;
    };

    // The parts of a merge that is under way, at most one for each height.
    struct Merging {
        std::vector<ArrayRef> arrays;  // those with an element that is not 0, two or more
        std::array<std::uint32_t, kFanout> items{};
        std::size_t next{};  // the items found
    };

    // The result where no more than one of the arrays has anything, and else a frame for them.
    [[nodiscard]] std::optional<ArrayRef> open_merge(std::vector<ArrayRef> arrays,
                                                     std::vector<Merging>& stack) const;
    // The arrays under the item at the place of each of these.
    [[nodiscard]] std::vector<ArrayRef> children_at(std::span<const ArrayRef> arrays,
                                                    std::size_t at) const;

    // The items of a frame over leaves, place by place.
    template <class Combine>
    void combine_elements(Merging& frame, std::size_t count, Combine& combine) const;

    // Held apart, so that moving the store moves no node that the set reads.
    std::unique_ptr<std::vector<Node>> nodes_;
    std::unordered_set<std::uint32_t, Hash, Equal> interned_;
    std::map<std::pair<std::size_t, std::uint32_t>, ArrayRef> filled_;  // by size and element
    std::map<std::pair<ArrayRef, ArrayRef>, ArrayRef> restricted_;      // by array and mask
};

template <class Combine>
void PersistentArrays::combine_elements(Merging& frame, std::size_t count, Combine& combine) const {
    for (std::size_t at = 0; at < count; ++at) {
        std::uint32_t merged = 0;
        for (const ArrayRef part : frame.arrays) {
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
    std::optional<ArrayRef> found = open_merge({arrays.begin(), arrays.end()}, stack);
    while (!stack.empty()) {
        Merging& frame = stack.back();
        if (found) {
            std::span{frame.items}[frame.next++] = found->index;
            found.reset();
        }
        const std::uint8_t height = node(frame.arrays.front()).height;
        const std::size_t count = node(frame.arrays.front()).count;
        if (height > 0 && frame.next < count) {
            found =
                open_merge(children_at(frame.arrays, frame.next), stack);  // may move the frames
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

}  // namespace nex::analysis
