// A C++ stand-in for the proposed Nex Deque<T>: one ring of pointer, head, length and capacity.
// No Nex compiler takes part.
#pragma once

#include "../buffer/bench.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>

namespace deq {

// How a position past the end of the block returns to its start.
enum class Wrap : std::uint8_t {
    subtract,  // compare and subtract: any capacity
    mask,      // bit mask: the capacity is a power of two
};

// Elements are relocated and copied as bytes, and every growing call reports failure, as
// `throws(AllocError)` would.
// NOLINTBEGIN(cppcoreguidelines-no-malloc): this type is the container that is being measured.
template <class T, Wrap How> class Ring {
public:
    static_assert(std::is_trivially_copyable_v<T>);

    Ring() = default;
    Ring(const Ring&) = delete;
    Ring(Ring&&) = delete;
    Ring& operator=(const Ring&) = delete;
    Ring& operator=(Ring&&) = delete;

    ~Ring() { std::free(static_cast<void*>(block_.data())); }

    [[nodiscard]] std::size_t size() const { return len_; }

    [[nodiscard]] std::size_t capacity() const { return block_.size(); }

    [[nodiscard]] const T* storage() const { return block_.data(); }

    [[nodiscard]] const T& at(std::size_t index) const {
        bench::require(index < len_);
        return block_[slot(index)];
    }

    // The contiguous elements from `start`.
    [[nodiscard]] std::span<const T> run(std::size_t start) const {
        bench::require(start <= len_);
        if (start == len_) {
            return {};
        }
        const std::size_t first = slot(start);
        return block_.subspan(first, std::min(len_ - start, capacity() - first));
    }

    [[nodiscard]] bool reserve(std::size_t additional) {
        return capacity() - len_ >= additional || grow_by_realloc(next_capacity(additional));
    }

    [[nodiscard]] bool push_back(const T& value) {
        if (len_ == capacity() && !grow_by_realloc(next_capacity(1))) {
            return false;
        }
        push_back_unchecked(value);
        return true;
    }

    [[nodiscard]] bool push_front(const T& value) {
        if (len_ == capacity() && !grow_by_realloc(next_capacity(1))) {
            return false;
        }
        head_ = (head_ == 0 ? capacity() : head_) - 1;
        block_[head_] = value;
        ++len_;
        return true;
    }

    void push_back_reserved(const T& value) {
        bench::require(len_ < capacity());
        push_back_unchecked(value);
    }

    // Not part of the proposed API: the cost of the capacity check is what it shows.
    void push_back_unchecked(const T& value) {
        block_[slot(len_)] = value;
        ++len_;
    }

    [[nodiscard]] std::optional<T> pop_front() {
        if (len_ == 0) {
            return std::nullopt;
        }
        const T value = block_[head_];
        head_ = slot(1);
        if (--len_ == 0) {
            head_ = 0;
        }
        return value;
    }

    [[nodiscard]] std::optional<T> pop_back() {
        if (len_ == 0) {
            return std::nullopt;
        }
        const T value = block_[slot(len_ - 1)];
        if (--len_ == 0) {
            head_ = 0;
        }
        return value;
    }

    void remove_front(std::size_t count) {
        bench::require(count <= len_);
        head_ = slot(count);
        len_ -= count;
        if (len_ == 0) {
            head_ = 0;
        }
    }

    [[nodiscard]] bool append(std::span<const T> source) {
        if (!reserve(source.size())) {
            return false;
        }
        if (source.empty()) {
            return true;
        }
        const std::size_t tail = slot(len_);
        const std::size_t first = std::min(source.size(), capacity() - tail);
        copy(block_.subspan(tail), source.first(first));
        copy(block_, source.subspan(first));
        len_ += source.size();
        return true;
    }

    void clear() {
        head_ = 0;
        len_ = 0;
    }

    // Benchmark setup only: moves the live range without touching the elements.
    void place(std::size_t head, std::size_t len) {
        bench::require(head < capacity() && len <= capacity());
        head_ = head;
        len_ = len;
    }

    // Grows the block, then moves the smaller of the two pieces when wrapped. `next` is at least
    // twice the capacity, so no move overlaps.
    [[nodiscard]] bool grow_by_realloc(std::size_t next) {
        bench::require(next >= 2 * capacity() && next >= len_);
        const std::size_t old = capacity();
        void* const fresh = std::realloc(static_cast<void*>(block_.data()), next * sizeof(T));
        if (fresh == nullptr) {
            return false;
        }
        block_ = std::span<T>(static_cast<T*>(fresh), next);
        if (head_ + len_ <= old) {
            return true;
        }
        const std::size_t front = old - head_;
        const std::size_t wrapped = len_ - front;
        if (wrapped <= front) {
            copy(block_.subspan(old), block_.first(wrapped));
        } else {
            copy(block_.subspan(next - front), block_.subspan(head_, front));
            head_ = next - front;
        }
        return true;
    }

    // Takes a new block and copies the two runs to its start.
    [[nodiscard]] bool grow_by_copy(std::size_t next) {
        bench::require(next >= len_);
        void* const fresh = std::malloc(next * sizeof(T));
        if (fresh == nullptr) {
            return false;
        }
        const std::span<T> block(static_cast<T*>(fresh), next);
        if (len_ != 0) {
            const std::span<const T> first = run(0);
            copy(block, first);
            if (first.size() != len_) {
                copy(block.subspan(first.size()), run(first.size()));
            }
        }
        std::free(static_cast<void*>(block_.data()));
        block_ = block;
        head_ = 0;
        return true;
    }

private:
    static void copy(std::span<T> target, std::span<const T> source) {
        if (!source.empty()) {
            std::memcpy(target.data(), source.data(), source.size_bytes());
        }
    }

    // The block position of element `index`. Requires index <= capacity.
    [[nodiscard]] std::size_t slot(std::size_t index) const {
        const std::size_t position = head_ + index;
        if constexpr (How == Wrap::mask) {
            return position & (capacity() - 1);
        } else {
            return position >= capacity() ? position - capacity() : position;
        }
    }

    [[nodiscard]] std::size_t next_capacity(std::size_t additional) const {
        const std::size_t next = std::max(len_ + additional, 2 * capacity());
        if constexpr (How == Wrap::mask) {
            return std::bit_ceil(next);
        } else {
            return next;
        }
    }

    std::span<T> block_;
    std::size_t head_ = 0;
    std::size_t len_ = 0;
};

// NOLINTEND(cppcoreguidelines-no-malloc)

}  // namespace deq
