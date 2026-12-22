// Buffer strategy benchmark: a C++ stand-in for the proposed Nex Buffer<T> against std::vector.
// No Nex compiler takes part. Prints CSV rows: impl,case,n,median_ns_per_unit,samples

#include "bench.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

namespace {

using bench::Buf;
using bench::kDoubleFromEight;
using bench::kDoubleFromOne;
using bench::keep;
using bench::kHalfFromEight;
using bench::measure;
using bench::require;

constexpr std::size_t kLarge = std::size_t{1} << 23U;
constexpr std::size_t kOwners = std::size_t{1} << 20U;
constexpr std::size_t kChunk = 4096;

// An element that owns something. std::vector must move and destroy each one when it grows.
struct Owner {
    std::unique_ptr<int> data;
    std::size_t size = 0;
};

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
