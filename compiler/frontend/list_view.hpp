// A read-only view of a list that a tree stores in a compact local form (list elements without
// what the tree knows once, such as its file), and the iterator of that view. The tree rebuilds
// each element as it is read, with a codec. See SyntaxTree::list.
//
// A codec is a type with
//   Local  the stored type,
//   Value  the type that an element is read as,
//   static constexpr Value decode(const Local&, FileId) noexcept.
#pragma once

#include "support/source_map.hpp"

#include <compare>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <span>

namespace nex {

// The iterator of a LocalList: a position in the stored elements and the tree's file, both held by
// value. It looks at the tree's storage and at nothing in the view, so it stays valid when the view
// it came from is gone (a temporary view, a view that went out of scope). Like a pointer into a
// std::vector, it is invalidated by a change to the tree, and by nothing else.
//
// It gives the element by value, built with the codec, so it is a random-access iterator in the
// sense of the std::ranges concepts but not a Cpp17 one (the reference is not an lvalue), and it
// has no member type names: the difference type is the result of the difference of two iterators,
// and the value type is given by the specialization of std::indirectly_readable_traits below.
//
// Use the std::ranges forms with it and with a view: std::ranges::next, prev, advance, distance and
// the algorithms. The legacy std::next and std::advance read std::iterator_traits, which for this
// iterator says "input iterator" (the reference is not an lvalue), so they step one at a time
// where the ranges forms jump.
template <typename Codec> class LocalListIterator {
public:
    using Stored = std::span<const typename Codec::Local>::iterator;
    // What operator* and operator[] give: the element, by value, rebuilt with the file.
    using Reference = Codec::Value;

    constexpr LocalListIterator() noexcept = default;

    constexpr LocalListIterator(Stored position, FileId file) noexcept
        : position_{position}, file_{file} {}

    [[nodiscard]] constexpr Reference operator*() const noexcept {
        return Codec::decode(*position_, file_);
    }

    [[nodiscard]] constexpr Reference operator[](std::ptrdiff_t offset) const noexcept {
        return Codec::decode(position_[offset], file_);
    }

    constexpr LocalListIterator& operator++() noexcept {
        ++position_;
        return *this;
    }

    constexpr LocalListIterator operator++(int) noexcept {
        const LocalListIterator before = *this;
        ++position_;
        return before;
    }

    constexpr LocalListIterator& operator--() noexcept {
        --position_;
        return *this;
    }

    constexpr LocalListIterator operator--(int) noexcept {
        const LocalListIterator before = *this;
        --position_;
        return before;
    }

    constexpr LocalListIterator& operator+=(std::ptrdiff_t offset) noexcept {
        position_ += offset;
        return *this;
    }

    constexpr LocalListIterator& operator-=(std::ptrdiff_t offset) noexcept {
        position_ -= offset;
        return *this;
    }

    [[nodiscard]] friend constexpr LocalListIterator operator+(LocalListIterator iterator,
                                                               std::ptrdiff_t offset) noexcept {
        iterator += offset;
        return iterator;
    }

    [[nodiscard]] friend constexpr LocalListIterator
    operator+(std::ptrdiff_t offset, LocalListIterator iterator) noexcept {
        iterator += offset;
        return iterator;
    }

    [[nodiscard]] friend constexpr LocalListIterator operator-(LocalListIterator iterator,
                                                               std::ptrdiff_t offset) noexcept {
        iterator -= offset;
        return iterator;
    }

    [[nodiscard]] friend constexpr std::ptrdiff_t
    operator-(const LocalListIterator& left, const LocalListIterator& right) noexcept {
        return left.position_ - right.position_;
    }

    [[nodiscard]] friend constexpr bool operator==(const LocalListIterator& left,
                                                   const LocalListIterator& right) noexcept {
        return left.position_ == right.position_;
    }

    [[nodiscard]] friend constexpr std::strong_ordering
    operator<=>(const LocalListIterator& left, const LocalListIterator& right) noexcept {
        return left.position_ <=> right.position_;
    }

private:
    Stored position_{};
    FileId file_{};
};

// A read-only view of a list that the tree stores in a compact local form and rebuilds as an
// element is read: a random-access, sized, borrowed range of Codec::Value elements, which it gives
// by value and so cannot be written through. The codec turns a stored Codec::Local into a
// Codec::Value with the tree's file. The view and its iterators look at the tree's storage, so an
// add to the tree or a rollback may invalidate them, as for a std::span. Nothing else does: an
// iterator does not depend on the view that gave it, so `auto it = tree.list(h).begin()` and
// std::ranges::find(tree.list(h), x) are fine.
//
// The view is a std::ranges::subrange of two such iterators. A subrange is a borrowed range
// already, so this needs no enable_borrowed_range specialization of ours, and it has the members
// of a view (empty, size, front, back, operator[]).
template <typename Codec>
using LocalList = std::ranges::subrange<LocalListIterator<Codec>, LocalListIterator<Codec>,
                                        std::ranges::subrange_kind::sized>;

// The view of the stored elements of one list.
template <typename Codec>
[[nodiscard]] constexpr LocalList<Codec> local_list(std::span<const typename Codec::Local> stored,
                                                    FileId file) noexcept {
    return LocalList<Codec>{LocalListIterator<Codec>{stored.begin(), file},
                            LocalListIterator<Codec>{stored.end(), file}};
}

}  // namespace nex

// The value type of an iterator of a list view is the value of its codec. The standard lets a
// program specialize this trait for its own iterator, which names no member type in the iterator.
namespace std {

template <typename Codec>
struct indirectly_readable_traits<nex::LocalListIterator<Codec>>
    : indirectly_readable_traits<const typename Codec::Value*> {};

}  // namespace std
