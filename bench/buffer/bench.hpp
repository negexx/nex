// Shared by the Buffer benchmarks: the prototype container and the timing loop.
#pragma once

#include <malloc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <print>
#include <ratio>
#include <string_view>
#include <utility>
#include <vector>

namespace bench {

constexpr int kSamples = 25;
constexpr double kMinSampleNanoseconds = 10e6;
constexpr std::size_t kMaxRepeats = std::size_t{1} << 24U;
constexpr std::size_t kLarge = std::size_t{1} << 23U;
constexpr std::size_t kOwners = std::size_t{1} << 20U;
constexpr std::size_t kChunk = 4096;

// Makes the pointed-to memory observable, so the writes into it cannot be removed.
inline void keep(const void* memory) {
    static const void* volatile sink = nullptr;
    sink = memory;
    static_cast<void>(sink);
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

inline void require(bool ok) {
    if (!ok) {
        std::abort();
    }
}

struct Growth {
    std::size_t numerator;
    std::size_t denominator;
    std::size_t minimum;
    bool usable_size = false;  // take the whole block the allocator returned as capacity
};

// Pointer, length and capacity. Growth uses realloc, which relocates elements as bytes: the
// behaviour under test. Every growing call reports failure, as `throws(AllocError)` would.
// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-pro-bounds-pointer-arithmetic): this
// type is the buffer implementation that is being measured.
template <class T, Growth Policy> class Buf {
public:
    Buf() = default;
    Buf(const Buf&) = delete;
    Buf(Buf&&) = delete;
    Buf& operator=(const Buf&) = delete;
    Buf& operator=(Buf&&) = delete;

    ~Buf() {
        std::destroy_n(ptr_, len_);
        std::free(static_cast<void*>(ptr_));
    }

    [[nodiscard]] const T* data() const { return ptr_; }

    [[nodiscard]] bool reserve(std::size_t additional) {
        return cap_ - len_ >= additional || grow(additional);
    }

    [[nodiscard]] bool push(T&& value) {
        if (len_ == cap_ && !grow(1)) {
            return false;
        }
        std::construct_at(ptr_ + len_, std::move(value));
        ++len_;
        return true;
    }

    void push_reserved(T&& value) {
        require(len_ < cap_);
        std::construct_at(ptr_ + len_, std::move(value));
        ++len_;
    }

    [[nodiscard]] bool append(const T* source, std::size_t count) {
        if (!reserve(count)) {
            return false;
        }
        std::memcpy(ptr_ + len_, source, count * sizeof(T));
        len_ += count;
        return true;
    }

    [[nodiscard]] bool resize(std::size_t count, T value) {
        if (count > len_) {
            if (!reserve(count - len_)) {
                return false;
            }
            std::uninitialized_fill(ptr_ + len_, ptr_ + count, value);
        }
        len_ = count;
        return true;
    }

    // Lets the reader write into spare capacity. Only the count it returns becomes visible.
    template <class Reader> [[nodiscard]] std::size_t fill_spare(std::size_t limit, Reader read) {
        require(cap_ - len_ >= limit);
        const std::size_t got = read(ptr_ + len_, limit);
        len_ += got;
        return got;
    }

    [[nodiscard]] T* mutable_data() { return ptr_; }

    [[nodiscard]] std::size_t size() const { return len_; }

    [[nodiscard]] std::size_t capacity() const { return cap_; }

    void overwrite(const T* source) { std::memcpy(ptr_, source, len_ * sizeof(T)); }

    void clear() { len_ = 0; }

private:
    bool grow(std::size_t additional) {
        if (additional > (std::numeric_limits<std::size_t>::max() / sizeof(T)) - len_) {
            return false;
        }
        const std::size_t needed = len_ + additional;
        const std::size_t step = cap_ / Policy.denominator * Policy.numerator;
        const std::size_t next = std::max({needed, step, Policy.minimum});
        void* const fresh = std::realloc(static_cast<void*>(ptr_), next * sizeof(T));
        if (fresh == nullptr) {
            return false;
        }
        ptr_ = static_cast<T*>(fresh);
        cap_ = next;
        if constexpr (Policy.usable_size) {
            cap_ = _msize(fresh) / sizeof(T);
        }
        return true;
    }

    T* ptr_ = nullptr;
    std::size_t len_ = 0;
    std::size_t cap_ = 0;
};

// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-pro-bounds-pointer-arithmetic)

constexpr Growth kDoubleFromOne{.numerator = 2, .denominator = 1, .minimum = 1};
constexpr Growth kDoubleFromEight{.numerator = 2, .denominator = 1, .minimum = 8};
constexpr Growth kHalfFromEight{.numerator = 3, .denominator = 2, .minimum = 8};

struct Case {
    std::string_view impl;
    std::string_view name;
    std::size_t units;
};

template <class Body> void measure(const Case& info, Body body) {
    const auto time = [&body](std::size_t times) {
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < times; ++i) {
            body();
        }
        const std::chrono::duration<double, std::nano> spent =
            std::chrono::steady_clock::now() - start;
        return spent.count();
    };
    std::size_t repeats = 1;
    while (time(repeats) < kMinSampleNanoseconds && repeats < kMaxRepeats) {
        repeats *= 2;
    }
    std::vector<double> results;
    results.reserve(kSamples);
    for (int sample = 0; sample < kSamples; ++sample) {
        results.push_back(time(repeats) / static_cast<double>(repeats * info.units));
    }
    std::ranges::sort(results);
    std::println("{},{},{},{:.4f},{}", info.impl, info.name, info.units, results[kSamples / 2],
                 kSamples);
}

}  // namespace bench
