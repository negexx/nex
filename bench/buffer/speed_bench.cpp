// Measures three of the "further speed" ideas in
// docs/proposals/api/collections/vec.md with the C++ prototype.
// No Nex compiler takes part. Prints CSV rows: impl,case,n,median_ns_per_unit,samples

#include "bench.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <print>
#include <string_view>
#include <vector>

namespace {

using bench::Buf;
using bench::Growth;
using bench::keep;
using bench::measure;
using bench::require;

constexpr Growth kRequested{.numerator = 2, .denominator = 1, .minimum = 8};
constexpr Growth kUsable{.numerator = 2, .denominator = 1, .minimum = 8, .usable_size = true};
// NOLINTNEXTLINE(bugprone-signed-bitwise): openmode is the library's own bitmask type.
constexpr auto kWriteBinary = std::ios::out | std::ios::binary;
// NOLINTNEXTLINE(bugprone-signed-bitwise): as above.
constexpr auto kReadBinary = std::ios::in | std::ios::binary;
constexpr std::size_t kFileBytes = std::size_t{8} << 20U;

// Idea 1: check capacity once before a loop. The count is only an upper bound here.
void hoisting(std::size_t n) {
    std::vector<std::uint32_t> input(n);
    std::uint32_t state = 1;
    for (auto& value : input) {
        state = (state * 48271U) % 2147483647U;
        value = state;
    }
    measure({.impl = "push", .name = "filter", .units = n}, [&input] {
        Buf<std::uint32_t, kRequested> out;
        for (const std::uint32_t value : input) {
            if (value % 2U == 0U) {
                require(out.push(std::uint32_t{value}));
            }
        }
        keep(out.data());
    });
    measure({.impl = "reserve_once", .name = "filter", .units = n}, [&input] {
        Buf<std::uint32_t, kRequested> out;
        require(out.reserve(input.size()));
        for (const std::uint32_t value : input) {
            if (value % 2U == 0U) {
                out.push_reserved(std::uint32_t{value});
            }
        }
        keep(out.data());
    });
}

// Idea 2: read into spare capacity without zeroing it first. The file is in the system cache.
void reading(std::filebuf& file, std::size_t chunk, std::string_view name) {
    const auto read = [&file](char* destination, std::size_t limit) {
        return static_cast<std::size_t>(
            file.sgetn(destination, static_cast<std::streamsize>(limit)));
    };
    Buf<char, kRequested> buffer;
    require(buffer.reserve(chunk));
    measure({.impl = "zero_then_read", .name = name, .units = kFileBytes}, [&] {
        require(file.pubseekpos(0) == std::streampos{0});
        std::size_t total = 0;
        while (total < kFileBytes) {
            buffer.clear();
            require(buffer.resize(chunk, 0));
            total += read(buffer.mutable_data(), chunk);
            keep(buffer.data());
        }
    });
    measure({.impl = "read_spare", .name = name, .units = kFileBytes}, [&] {
        require(file.pubseekpos(0) == std::streampos{0});
        std::size_t total = 0;
        while (total < kFileBytes) {
            buffer.clear();
            total += buffer.fill_spare(chunk, read);
            keep(buffer.data());
        }
    });
}

// Idea 3: take the whole block the allocator returned as capacity.
template <Growth Policy> void growth(const char* impl, std::size_t n) {
    measure({.impl = impl, .name = "push_bytes", .units = n}, [n] {
        Buf<std::uint8_t, Policy> out;
        for (std::size_t i = 0; i < n; ++i) {
            require(out.push(static_cast<std::uint8_t>(i)));
        }
        keep(out.data());
    });
    Buf<std::uint8_t, Policy> out;
    std::size_t growths = 0;
    std::size_t capacity = 0;
    for (std::size_t i = 0; i < n; ++i) {
        require(out.push(static_cast<std::uint8_t>(i)));
        if (out.capacity() != capacity) {
            capacity = out.capacity();
            ++growths;
        }
    }
    std::println("{},growth_count,{},{},1", impl, n, growths);
    std::println("{},final_capacity,{},{},1", impl, n, capacity);
}

}  // namespace

int main() {
    for (const std::size_t n : {std::size_t{64}, std::size_t{4096}, std::size_t{1} << 20U}) {
        hoisting(n);
    }

    const auto path = std::filesystem::temp_directory_path() / "nex_buffer_speed.bin";
    {
        std::filebuf out;
        require(out.open(path, kWriteBinary) != nullptr);
        const std::vector<char> block(std::size_t{1} << 20U, 'x');
        for (std::size_t written = 0; written < kFileBytes; written += block.size()) {
            out.sputn(block.data(), static_cast<std::streamsize>(block.size()));
        }
    }
    {
        std::filebuf file;
        file.pubsetbuf(nullptr, 0);
        require(file.open(path, kReadBinary) != nullptr);
        reading(file, std::size_t{4096}, "read_4KiB");
        reading(file, std::size_t{65536}, "read_64KiB");
        reading(file, std::size_t{1} << 20U, "read_1MiB");
    }
    std::filesystem::remove(path);

    for (const std::size_t n : {std::size_t{100}, std::size_t{4096}, std::size_t{1} << 20U}) {
        growth<kRequested>("requested", n);
        growth<kUsable>("usable", n);
    }
}
