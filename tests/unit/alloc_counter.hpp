// Counts the heap allocations of one executable. The executable that links alloc_counter.cpp gets
// replacement global allocation functions (operator new and delete, in every size and alignment
// form) that count each call and the bytes that are live. Only the test and the benchmark that
// measure storage link it: it is never part of the compiler, nor of the other tests.
//
// Not thread-safe, on purpose: the measuring executables run one thread.
#pragma once

#include <cstdint>

namespace nex_test {

// The counters at one moment. The difference of two readings is the work between them.
struct AllocStats {
    // Calls of an allocation function since the start of the program.
    std::uint64_t allocations{};
    // The bytes that the callers asked for in blocks that are not freed yet. The few bytes that the
    // counter adds to each block for itself are not in it. Signed, so that the difference of two
    // readings can be negative when the work between them freed more than it allocated.
    std::int64_t live_bytes{};
};

[[nodiscard]] AllocStats alloc_stats() noexcept;

}  // namespace nex_test
