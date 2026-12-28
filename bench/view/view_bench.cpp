// C++ stand-ins for slice 12. Build with clang++ -std=c++23 -O3 -march=x86-64-v3 -DNDEBUG.
// Run once with no arguments and once with "reverse" to alternate the paired cases.
#include "../buffer/bench.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <vector>

namespace {

using Byte = std::uint8_t;
using Read = std::span<const Byte>;
using Write = std::span<Byte>;

enum class Status : Byte { ok, missing, truncated };

struct Result {
    Read body;
    Status status;
};

std::optional<Byte> get(Read src, std::size_t i) {
    if (i >= src.size()) {
        return std::nullopt;
    }
    return src[i];
}

std::optional<Read> prefix(Read src, std::size_t count) {
    if (count > src.size()) {
        return std::nullopt;
    }
    return src.first(count);
}

[[clang::noinline]] Result manual(Read src) {
    if (src.empty()) {
        return {{}, Status::missing};
    }
    const std::size_t n = src[0];
    const Read tail = src.subspan(1);
    if (n > tail.size()) {
        return {{}, Status::truncated};
    }
    return {tail.first(n), Status::ok};
}

[[clang::noinline]] Result checked(Read src) {
    const auto n = get(src, 0);
    if (!n) {
        return {{}, Status::missing};
    }
    const auto body = prefix(src.subspan(1), *n);
    if (!body) {
        return {{}, Status::truncated};
    }
    return {*body, Status::ok};
}

// The cross-view copies require distinct storage. The length guard precedes any write.
[[clang::noinline]] void indexed(Write dst, Read src) {
    bench::require(dst.size() == src.size());
    for (std::size_t i = 0; i < src.size(); ++i) {
        dst[i] = src[i];
    }
}

// Make the pointer and count loop invariants independent of how spans cross the ABI.
[[clang::noinline]] void local_loop(Write dst, Read src) {
    const std::size_t n = src.size();
    bench::require(dst.size() == n);
    auto* out = dst.data();
    const auto* in = src.data();
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = in[i];
    }
}

[[clang::noinline]] void copy_from(Write dst, Read src) {
    bench::require(dst.size() == src.size());
    if (!src.empty()) {
        std::memcpy(dst.data(), src.data(), src.size());
    }
}

[[clang::noinline]] void copy_within(Write dst, std::size_t first, std::size_t end,
                                     std::size_t start) {
    bench::require(first <= end && end <= dst.size() && start <= dst.size());
    const std::size_t count = end - first;
    bench::require(count <= dst.size() - start);
    if (count != 0) {
        std::memmove(dst.data() + start, dst.data() + first, count);
    }
}

void verify() {
    std::array<Byte, 256> packet{};
    for (std::size_t n = 0; n < packet.size(); ++n) {
        packet[0] = static_cast<Byte>(n);
        for (std::size_t size = 0; size <= packet.size(); ++size) {
            const auto expected =
                size == 0 ? Status::missing : (n < size ? Status::ok : Status::truncated);
            for (const auto decode : {manual, checked}) {
                const Result r = decode(Read{packet}.first(size));
                bench::require(r.status == expected);
                if (r.status == Status::ok) {
                    bench::require(r.body.data() == &packet[1] && r.body.size() == n);
                }
            }
        }
    }
    copy_from({}, {});
    copy_within({}, 0, 0, 0);
    constexpr std::array<Byte, 6> initial{0, 1, 2, 3, 4, 5};
    for (std::size_t first = 0; first <= initial.size(); ++first) {
        for (std::size_t end = first; end <= initial.size(); ++end) {
            const std::size_t count = end - first;
            for (std::size_t start = 0; start <= initial.size() - count; ++start) {
                auto actual = initial;
                auto expected = initial;
                for (std::size_t i = 0; i < count; ++i) {
                    expected[start + i] = initial[first + i];
                }
                copy_within(actual, first, end, start);
                bench::require(actual == expected);
            }
        }
    }
}

void time_decode(std::string_view name, Result (*decode)(Read)) {
    std::array<Byte, 256> packet{};
    packet[0] = 128;
    bench::measure({.impl = name, .name = "ns_per_packet", .units = 1}, [&] {
        const auto result = decode(packet);
        bench::keep(&result);
    });
}

void time_copy(std::string_view name, void (*copy)(Write, Read), Write dst, Read src) {
    std::ranges::fill(dst, 0);
    bench::measure({.impl = name, .name = "ns_per_byte", .units = dst.size()}, [&] {
        copy(dst, src);
        bench::keep(dst.data());
    });
    bench::require(std::ranges::equal(dst, src));
}

}  // namespace

int main(int argc, char**) {
    verify();
    std::println(stderr, "Read {} bytes, Write {} bytes, optional read {} bytes", sizeof(Read),
                 sizeof(Write), sizeof(std::optional<Read>));
    const bool reverse = argc > 1;
    if (!reverse) {
        time_decode("manual", manual);
    }
    time_decode("checked", checked);
    if (reverse) {
        time_decode("manual", manual);
    }
    for (const std::size_t n : {std::size_t{64}, bench::kChunk, std::size_t{1} << 20U}) {
        const std::vector<Byte> input(n, 42);
        std::vector<Byte> output(n);
        if (!reverse) {
            time_copy("indexed", indexed, output, input);
        }
        if (reverse) {
            time_copy("copy_from", copy_from, output, input);
        }
        time_copy("local_loop", local_loop, output, input);
        if (reverse) {
            time_copy("indexed", indexed, output, input);
        } else {
            time_copy("copy_from", copy_from, output, input);
        }
        bench::measure({.impl = "copy_within", .name = "ns_per_byte", .units = n - 1}, [&] {
            copy_within(output, 1, n, 0);
            bench::keep(output.data());
        });
    }
}
