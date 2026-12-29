// The allocation counter of the nex driver, linked into a second copy of it (nex_count): at exit it
// prints the calls of operator new and the bytes asked for, on standard error, after the output of
// the run. It replaces the global allocation functions, so nex_count is not to be timed. The
// forms that this file does not define (no-throw and array) end in these by default.

#include <corecrt_malloc.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <new>
#include <print>

namespace {

// Atomic, because the package loader reads files on threads.
struct Counters {
    std::atomic<std::uint64_t> calls;
    std::atomic<std::uint64_t> bytes;
};

// A function-local static: it is constant-initialized, so it is usable while other files allocate
// before main.
[[nodiscard]] Counters& counters() noexcept {
    static constinit Counters value{};
    return value;
}

// Prints the counts when the program ends.
struct Report {
    Report() = default;
    Report(const Report&) = delete;
    Report& operator=(const Report&) = delete;
    Report(Report&&) = delete;
    Report& operator=(Report&&) = delete;

    ~Report() {
        try {
            std::println(stderr, "ALLOC calls={} bytes={}", counters().calls.load(),
                         counters().bytes.load());
        } catch (const std::exception&) {
            std::abort();  // the counts cannot be written, so the run must not pass for one
        }
    }
};

const Report kReport;

[[nodiscard]] void* allocate(std::size_t size, std::size_t alignment) {
    counters().calls.fetch_add(1, std::memory_order_relaxed);
    counters().bytes.fetch_add(size, std::memory_order_relaxed);
    if (void* const block = _aligned_malloc(size == 0 ? 1 : size, alignment)) {
        return block;
    }
    throw std::bad_alloc{};
}

}  // namespace

void* operator new(std::size_t size) { return allocate(size, __STDCPP_DEFAULT_NEW_ALIGNMENT__); }

void* operator new(std::size_t size, std::align_val_t al) {
    return allocate(size, static_cast<std::size_t>(al));
}

void operator delete(void* block) noexcept { _aligned_free(block); }

void operator delete(void* block, std::size_t /*size*/) noexcept { _aligned_free(block); }

void operator delete(void* block, std::align_val_t /*alignment*/) noexcept { _aligned_free(block); }

void operator delete(void* block, std::size_t /*size*/, std::align_val_t /*alignment*/) noexcept {
    _aligned_free(block);
}
