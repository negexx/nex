// How a Vec grows (ADR 0050, rows 16 to 18). The runtime, the runtime of the tests and the
// interpreter all ask here, so their schedules cannot differ. It includes <cstdint> alone, as
// nex_rt links with either C runtime.
#pragma once

#include <cstdint>

namespace nex::rt {

// The most elements of that stride that a Vec holds: as many bytes as an isize counts. Elements of
// size zero take no memory, so their limit is the largest usize.
[[nodiscard]] constexpr std::uint64_t vec_limit(std::uint64_t stride) noexcept {
    constexpr std::uint64_t kMostBytes = ~std::uint64_t{0} >> 1U;
    return stride == 0 ? ~std::uint64_t{0} : kMostBytes / stride;
}

// Not possible: past the limit, and nothing is to be asked for. Otherwise the capacity to have:
// the one that there is, where that is room enough, or that of the one block to ask for.
struct VecGrowth {
    bool possible{};
    std::uint64_t capacity{};
};

// For additional more elements in a Vec of that length and capacity, neither past the limit: the
// larger of what is needed and twice the capacity, at most the limit.
[[nodiscard]] constexpr VecGrowth vec_growth(std::uint64_t length, std::uint64_t capacity,
                                             std::uint64_t additional,
                                             std::uint64_t stride) noexcept {
    const std::uint64_t limit = vec_limit(stride);
    if (additional > limit - length) {
        return {.possible = false, .capacity = capacity};
    }
    const std::uint64_t needed = length + additional;
    if (needed <= capacity) {
        return {.possible = true, .capacity = capacity};
    }
    const std::uint64_t doubled = capacity > limit / 2 ? limit : capacity * 2;
    return {.possible = true, .capacity = needed > doubled ? needed : doubled};
}

}  // namespace nex::rt
