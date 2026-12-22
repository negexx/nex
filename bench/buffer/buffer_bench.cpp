// Buffer strategy benchmark: a C++ stand-in for the proposed Nex Buffer<T> against std::vector.
// No Nex compiler takes part. Prints CSV rows: impl,case,n,median_ns_per_unit,samples

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <print>
#include <ratio>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr int kSamples = 25;
constexpr double kMinSampleNanoseconds = 10e6;
constexpr std::size_t kMaxRepeats = std::size_t{1} << 24U;
constexpr std::size_t kLarge = std::size_t{1} << 23U;
constexpr std::size_t kOwners = std::size_t{1} << 20U;
constexpr std::size_t kChunk = 4096;

// Makes the pointed-to memory observable, so the writes into it cannot be removed.
void keep(const void* memory) {
    static const void* volatile sink = nullptr;
    sink = memory;
    static_cast<void>(sink);
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

void require(bool ok) {
    if (!ok) {
        std::abort();
    }
}

struct Growth {
    std::size_t numerator;
    std::size_t denominator;
    std::size_t minimum;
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

// An element that owns something. std::vector must move and destroy each one when it grows.
struct Owner {
    std::unique_ptr<int> data;
    std::size_t size = 0;
};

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

template <class B> void push_cases(std::string_view impl, std::size_t n) {
    measure({.impl = impl, .name = "push_grow", .units = n}, [n] {
        B buffer;
        for (std::size_t i = 0; i < n; ++i) {
            require(buffer.push(static_cast<std::uint32_t>(i)));
        }
        keep(buffer.data());
    });
    measure({.impl = impl, .name = "reserve_push", .units = n}, [n] {
        B buffer;
        require(buffer.reserve(n));
        for (std::size_t i = 0; i < n; ++i) {
            require(buffer.push(static_cast<std::uint32_t>(i)));
        }
        keep(buffer.data());
    });
    measure({.impl = impl, .name = "reserve_push_reserved", .units = n}, [n] {
        B buffer;
        require(buffer.reserve(n));
        for (std::size_t i = 0; i < n; ++i) {
            buffer.push_reserved(static_cast<std::uint32_t>(i));
        }
        keep(buffer.data());
    });
}

template <class B> void proto_u32(std::string_view impl, const std::vector<std::uint32_t>& source) {
    for (const std::size_t n : {std::size_t{16}, kChunk, kLarge}) {
        push_cases<B>(impl, n);
    }
    measure({.impl = impl, .name = "append_4096", .units = kLarge}, [&source] {
        B buffer;
        for (std::size_t done = 0; done < kLarge; done += kChunk) {
            require(buffer.append(source.data(), kChunk));
        }
        keep(buffer.data());
    });
}

void vector_u32(const std::vector<std::uint32_t>& source) {
    for (const std::size_t n : {std::size_t{16}, kChunk, kLarge}) {
        measure({.impl = "std_vector", .name = "push_grow", .units = n}, [n] {
            std::vector<std::uint32_t> values;
            for (std::size_t i = 0; i < n; ++i) {
                // NOLINTNEXTLINE(performance-inefficient-vector-operation): measured.
                values.push_back(static_cast<std::uint32_t>(i));
            }
            keep(values.data());
        });
        measure({.impl = "std_vector", .name = "reserve_push", .units = n}, [n] {
            std::vector<std::uint32_t> values;
            values.reserve(n);
            for (std::size_t i = 0; i < n; ++i) {
                // NOLINTNEXTLINE(performance-inefficient-vector-operation): measured.
                values.push_back(static_cast<std::uint32_t>(i));
            }
            keep(values.data());
        });
    }
    measure({.impl = "std_vector", .name = "append_4096", .units = kLarge}, [&source] {
        std::vector<std::uint32_t> values;
        for (std::size_t done = 0; done < kLarge; done += kChunk) {
            values.insert(values.end(), source.begin(), source.end());
        }
        keep(values.data());
    });
}

void owners() {
    measure({.impl = "std_vector", .name = "push_owner", .units = kOwners}, [] {
        std::vector<Owner> values;
        for (std::size_t i = 0; i < kOwners; ++i) {
            // NOLINTNEXTLINE(performance-inefficient-vector-operation): growth is what is measured.
            values.push_back(Owner{.data = nullptr, .size = i});
        }
        keep(values.data());
    });
    measure({.impl = "proto_2x_min8", .name = "push_owner", .units = kOwners}, [] {
        Buf<Owner, kDoubleFromEight> buffer;
        for (std::size_t i = 0; i < kOwners; ++i) {
            require(buffer.push(Owner{.data = nullptr, .size = i}));
        }
        keep(buffer.data());
    });
}

void reads(std::size_t bytes) {
    const std::vector<std::uint8_t> input(bytes, 3);
    std::vector<std::uint8_t> values;
    values.reserve(bytes);
    measure({.impl = "std_vector", .name = "zero_then_fill", .units = bytes}, [&values, &input] {
        values.clear();
        values.resize(input.size());
        std::memcpy(values.data(), input.data(), input.size());
        keep(values.data());
    });
    measure({.impl = "std_vector", .name = "fill_spare", .units = bytes}, [&values, &input] {
        values.clear();
        values.insert(values.end(), input.begin(), input.end());
        keep(values.data());
    });
    Buf<std::uint8_t, kDoubleFromEight> buffer;
    require(buffer.reserve(bytes));
    measure({.impl = "proto_2x_min8", .name = "zero_then_fill", .units = bytes}, [&buffer, &input] {
        buffer.clear();
        require(buffer.resize(input.size(), 0));
        buffer.overwrite(input.data());
        keep(buffer.data());
    });
    measure({.impl = "proto_2x_min8", .name = "fill_spare", .units = bytes}, [&buffer, &input] {
        buffer.clear();
        require(buffer.append(input.data(), input.size()));
        keep(buffer.data());
    });
}

}  // namespace

int main() {
    const std::vector<std::uint32_t> source(kChunk, 7);
    vector_u32(source);
    proto_u32<Buf<std::uint32_t, kDoubleFromOne>>("proto_2x_min1", source);
    proto_u32<Buf<std::uint32_t, kDoubleFromEight>>("proto_2x_min8", source);
    proto_u32<Buf<std::uint32_t, kHalfFromEight>>("proto_1.5x_min8", source);
    owners();
    for (const std::size_t bytes : {kChunk, std::size_t{65536}, std::size_t{1} << 20U}) {
        reads(bytes);
    }
}
