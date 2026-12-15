// The counter of alloc_counter.hpp, switched off: every reading is zero and no allocation function
// is replaced. nex_frontend_measure_timing links this instead of alloc_counter.cpp, so that its
// times and its peak working set are those of the code and not of the counting allocator.
#include "alloc_counter.hpp"

namespace nex_test {

AllocStats alloc_stats() noexcept { return AllocStats{}; }

void reset_peak() noexcept {}

bool alloc_counting() noexcept { return false; }

}  // namespace nex_test
