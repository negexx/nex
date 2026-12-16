#include "alloc_counter.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>

#ifdef _MSC_VER
#include <corecrt_malloc.h>
#elifdef _WIN32
#include <malloc.h>
#else
#include <cstdlib>
#endif

// The replaceable allocation functions. Every form of new and delete is defined here, so none of
// them reaches the default functions: any block is freed by this file's delete, which reads the
// size that this file's new stored just below the block.

namespace {

struct Counters {
    std::uint64_t allocations{};
    std::int64_t live_bytes{};
    std::uint64_t total_bytes{};
    std::int64_t peak_live_bytes{};
};

// A function-local static: it is constant-initialized, so it is usable before main, while other
// translation units allocate during their own static initialization.
Counters& counters() noexcept {
    static Counters value;
    return value;
}

// The raw blocks come from the aligned C allocator of the platform, not from malloc: the project
// lint forbids malloc and free (cppcoreguidelines-no-malloc), and this is the one file that has to
// stand below operator new. The block is aligned to the default new alignment.
[[nodiscard]] void* raw_allocate(std::size_t size) noexcept;
void raw_release(void* block) noexcept;

// Written just below the pointer that the caller gets: where the block starts and what was asked.
struct Header {
    void* block;
    std::size_t size;
};

constexpr std::size_t kDefaultAlignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;

#ifdef _WIN32
void* raw_allocate(std::size_t size) noexcept { return _aligned_malloc(size, kDefaultAlignment); }

void raw_release(void* block) noexcept { _aligned_free(block); }
#else
void* raw_allocate(std::size_t size) noexcept {
    // aligned_alloc takes a size that the alignment divides.
    const std::size_t rounded = (size + kDefaultAlignment - 1) & ~(kDefaultAlignment - 1);
    return std::aligned_alloc(kDefaultAlignment, rounded);
}

void raw_release(void* block) noexcept { std::free(block); }
#endif

// A block of size bytes at an address that alignment divides (a power of two), or nullptr. The
// block is size + alignment + the header long, which is enough for the header and for the padding
// that the alignment takes.
[[nodiscard]] void* allocate_or_null(std::size_t size, std::size_t alignment) noexcept {
    const std::size_t aligned = std::max(alignment, kDefaultAlignment);
    constexpr std::size_t kLimit = std::numeric_limits<std::size_t>::max();
    if (size > kLimit - aligned - sizeof(Header)) {
        return nullptr;
    }
    void* const block = raw_allocate(size + aligned + sizeof(Header));
    if (block == nullptr) {
        return nullptr;
    }
    const std::uintptr_t first = std::bit_cast<std::uintptr_t>(block) + sizeof(Header);
    const std::uintptr_t user = (first + aligned - 1) & ~(aligned - 1);
    const Header header{.block = block, .size = size};
    // memcpy, because the header sits at an address that is not aligned for Header (it ends at the
    // user pointer, and the alignment is the user's), and a store through a Header* would not be.
    std::memcpy(std::bit_cast<void*>(user - sizeof(Header)), &header, sizeof header);
    ++counters().allocations;
    counters().total_bytes += size;
    counters().live_bytes += static_cast<std::int64_t>(size);
    counters().peak_live_bytes = std::max(counters().peak_live_bytes, counters().live_bytes);
    return std::bit_cast<void*>(user);
}

[[nodiscard]] void* allocate(std::size_t size, std::size_t alignment) {
    void* const pointer = allocate_or_null(size, alignment);
    if (pointer == nullptr) {
        throw std::bad_alloc{};
    }
    return pointer;
}

void release(void* block) noexcept {
    if (block == nullptr) {
        return;
    }
    Header header{};
    std::memcpy(&header, std::bit_cast<void*>(std::bit_cast<std::uintptr_t>(block) - sizeof header),
                sizeof header);
    counters().live_bytes -= static_cast<std::int64_t>(header.size);
    raw_release(header.block);
}

}  // namespace

namespace nex_test {

AllocStats alloc_stats() noexcept {
    return AllocStats{.allocations = counters().allocations,
                      .live_bytes = counters().live_bytes,
                      .total_bytes = counters().total_bytes,
                      .peak_live_bytes = counters().peak_live_bytes};
}

void reset_peak() noexcept { counters().peak_live_bytes = counters().live_bytes; }

bool alloc_counting() noexcept { return true; }

}  // namespace nex_test

// Every form of new, in the order: plain, array, no-throw, array no-throw, each with and without an
// alignment. Then every form of delete in the same order, each with and without a size.

void* operator new(std::size_t size) { return allocate(size, kDefaultAlignment); }

void* operator new(std::size_t size, std::align_val_t al) {
    return allocate(size, static_cast<std::size_t>(al));
}

void* operator new[](std::size_t size) { return allocate(size, kDefaultAlignment); }

void* operator new[](std::size_t size, std::align_val_t al) {
    return allocate(size, static_cast<std::size_t>(al));
}

void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    return allocate_or_null(size, kDefaultAlignment);
}

void* operator new(std::size_t size, std::align_val_t al, const std::nothrow_t& /*tag*/) noexcept {
    return allocate_or_null(size, static_cast<std::size_t>(al));
}

void* operator new[](std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    return allocate_or_null(size, kDefaultAlignment);
}

void* operator new[](std::size_t size, std::align_val_t al,
                     const std::nothrow_t& /*tag*/) noexcept {
    return allocate_or_null(size, static_cast<std::size_t>(al));
}

void operator delete(void* block) noexcept { release(block); }

void operator delete(void* block, std::size_t /*size*/) noexcept { release(block); }

void operator delete(void* block, std::align_val_t /*alignment*/) noexcept { release(block); }

void operator delete(void* block, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    release(block);
}

void operator delete[](void* block) noexcept { release(block); }

void operator delete[](void* block, std::size_t /*size*/) noexcept { release(block); }

void operator delete[](void* block, std::align_val_t /*alignment*/) noexcept { release(block); }

void operator delete[](void* block, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    release(block);
}

void operator delete(void* block, const std::nothrow_t& /*tag*/) noexcept { release(block); }

void operator delete(void* block, std::align_val_t /*alignment*/,
                     const std::nothrow_t& /*tag*/) noexcept {
    release(block);
}

void operator delete[](void* block, const std::nothrow_t& /*tag*/) noexcept { release(block); }

void operator delete[](void* block, std::align_val_t /*alignment*/,
                       const std::nothrow_t& /*tag*/) noexcept {
    release(block);
}
