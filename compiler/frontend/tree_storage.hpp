// The storage of a syntax tree that is not a node: the helpers that its vectors share, and the
// handle and the pool of a list.
//
// A list (the segments of a path, the arguments of a type, the items of an import list) is not
// kept in the node that names it. The tree has one pool for each kind of list, one contiguous
// vector of the stored elements of every list of that kind, and the node holds a ListId: where its
// list starts in the pool and how many elements it has. The empty list has no storage: it is the
// default handle. A pool only grows at its end and is cut back at its end, which is what makes a
// rollback of the tree cheap.
//
// A kind of list is a ListKind<Tag, Codec>: a tag type that only names the kind (declare it with
// `struct Tag;`) and the codec of its elements. ListId<Kind> is a type of its own for each kind,
// and the tree has one pool for each kind, so
//   - two kinds never share a handle type or a pool, even when they hold the same element type or
//     use the same codec: the tags differ, and a handle of one kind does not convert to the handle
//     of another;
//   - a kind that has no pool in the tree's tuple does not compile.
// What a handle does not tell is which tree it came from, or whether the tree has been rolled back
// past it: that is the tree's contains(), for the tree at hand. A codec has
//   Local  the stored type,
//   Value  the type that an element is read as,
//   static constexpr Local encode(const Value&) noexcept,
// and, when Local is not Value, a decode for the view (see list_view.hpp).
#pragma once

#include "frontend/list_view.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <span>
#include <tuple>
#include <type_traits>
#include <vector>

namespace nex {

namespace tree_storage {

// The number of elements, as a count that a handle or a mark holds. The tree has fewer than 2^32.
template <typename Element>
[[nodiscard]] constexpr std::uint32_t count_of(std::span<const Element> elements) noexcept {
    return static_cast<std::uint32_t>(elements.size());
}

// Removes the elements after the first `size`; a size beyond the end removes nothing.
template <typename Element> void truncate(std::vector<Element>& elements, std::uint32_t size) {
    const std::size_t keep = std::min<std::size_t>(size, elements.size());
    elements.erase(std::next(elements.begin(), static_cast<std::ptrdiff_t>(keep)), elements.end());
}

// Makes room in a vector for that many more elements, doubling a full vector. The growth of
// std::vector differs between standard libraries (1.5 in MSVC's, 2 in libstdc++), and the growth
// of every arena and pool of a tree is what its allocations are. Doubling gives every build the
// same number: 1 + log2(n) for a vector that ends with n elements.
template <typename Element> void make_room(std::vector<Element>& elements, std::size_t extra) {
    const std::size_t needed = elements.size() + extra;
    if (needed > elements.capacity()) {
        elements.reserve(std::max(needed, 2 * elements.capacity()));
    }
}

// The position of a type in a std::tuple of types. It is the size of the tuple when the type is not
// there, which the caller rejects.
template <typename T, typename Tuple> struct IndexIn;

template <typename T, typename... Ts> struct IndexIn<T, std::tuple<Ts...>> {
    [[nodiscard]] static consteval std::size_t find() noexcept {
        const std::array<bool, sizeof...(Ts)> same{std::is_same_v<T, Ts>...};
        return static_cast<std::size_t>(std::ranges::find(same, true) - same.begin());
    }
};

}  // namespace tree_storage

// A kind of list: the tag that names it and the codec of its elements.
template <typename Tag, typename ElementCodec> struct ListKind {
    using Codec = ElementCodec;
};

// A handle to a list of one tree, read with SyntaxTree::list. Like an ID, a handle means something
// only with its tree.
template <typename Kind> struct ListId {
    std::uint32_t first{};
    std::uint32_t count{};

    friend bool operator==(const ListId&, const ListId&) = default;
    friend std::strong_ordering operator<=>(const ListId&, const ListId&) = default;
};

// Stores an ID as it is: the codec of a list of IDs.
template <typename Id> struct IdCodec {
    using Local = Id;
    using Value = Id;

    [[nodiscard]] static constexpr Local encode(const Value& id) noexcept { return id; }
};

// The pool of the lists of one kind.
template <typename Kind> class ListPool {
public:
    using Handle = ListId<Kind>;
    using Codec = Kind::Codec;
    using Local = Codec::Local;
    using Value = Codec::Value;

    // The number of stored elements, the mark of the pool.
    [[nodiscard]] constexpr std::uint32_t size() const noexcept {
        return tree_storage::count_of(std::span{elements_});
    }

    // True when the list lies inside the pool.
    [[nodiscard]] constexpr bool contains(Handle handle) const noexcept {
        return std::uint64_t{handle.first} + handle.count <= elements_.size();
    }

    // Copies the elements to the end of the pool and returns the handle. No elements, no storage.
    [[nodiscard]] Handle append(std::span<const Value> values) {
        if (values.empty()) {
            return Handle{};
        }
        const Handle handle{.first = size(), .count = static_cast<std::uint32_t>(values.size())};
        tree_storage::make_room(elements_, values.size());
        for (const Value& value : values) {
            elements_.push_back(Codec::encode(value));
        }
        return handle;
    }

    // Cuts the pool back to `size` elements, or leaves it alone when it is shorter.
    void truncate(std::uint32_t size) { tree_storage::truncate(elements_, size); }

    // The elements of a list: a std::span when they are stored as they are read, and the view of
    // list_view.hpp, which builds each with the file, when they are not.
    [[nodiscard]] auto view(Handle handle, [[maybe_unused]] FileId file) const noexcept {
        const std::span<const Local> stored =
            std::span<const Local>{elements_}.subspan(handle.first, handle.count);
        if constexpr (std::same_as<Local, Value>) {
            return stored;
        } else {
            return local_list<Codec>(stored, file);
        }
    }

private:
    std::vector<Local> elements_;
};

}  // namespace nex
