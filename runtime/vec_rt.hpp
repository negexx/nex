// What nex_rt and the runtime of the tests do to the memory of a Vec, whoever its provider is
// (ADR 0050, rows 15 and 18). Like vec_growth.hpp it takes nothing of the C++ standard library.
#pragma once

#include "runtime/nex_rt.hpp"
#include "runtime/vec_growth.hpp"

#include <cstdint>

namespace nex::rt {

// Allocates, copies, releases the old block and then publishes the new one, so that a failure
// changes nothing.
[[nodiscard]] inline bool reserve(RtVec& vec, std::uint64_t additional, std::uint64_t stride,
                                  std::uint64_t align) noexcept {
    const VecGrowth grown = vec_growth(vec.length, vec.capacity, additional, stride);
    if (!grown.possible) {
        return false;
    }
    if (grown.capacity != vec.capacity && stride != 0) {
        void* const block = vec.provider->allocate(grown.capacity * stride, align);
        if (block == nullptr) {
            return false;
        }
        if (vec.data != nullptr) {
            __builtin_memcpy(block, vec.data, vec.length * stride);
            vec.provider->release(vec.data, vec.capacity * stride, align);
        }
        vec.data = block;
    }
    vec.capacity = grown.capacity;
    return true;
}

// A Vec without a block releases nothing, whatever its capacity is.
inline void release(const RtVec& vec, std::uint64_t stride, std::uint64_t align) noexcept {
    if (vec.data != nullptr) {
        vec.provider->release(vec.data, vec.capacity * stride, align);
    }
}

}  // namespace nex::rt
