// The schedule by which a Vec grows (ADR 0050, rows 16 and 18). Every number is worked out by hand.
#include "runtime/vec_growth.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

namespace nex::rt {
namespace {

constexpr std::uint64_t kMost = std::numeric_limits<std::uint64_t>::max();

struct Row {
    std::uint64_t length;
    std::uint64_t capacity;
    std::uint64_t additional;
    std::uint64_t stride;
    bool possible;
    std::uint64_t grown;
};

void expect_growth(const Row& row) {
    const VecGrowth made = vec_growth(row.length, row.capacity, row.additional, row.stride);
    EXPECT_EQ(made.possible, row.possible) << row.length << " + " << row.additional;
    EXPECT_EQ(made.capacity, row.grown) << row.length << " + " << row.additional;
}

TEST(VecGrowth, TheLimitIsTheLargestIsizeInElements) {
    EXPECT_EQ(vec_limit(1), 9223372036854775807U);
    EXPECT_EQ(vec_limit(8), 1152921504606846975U);
    EXPECT_EQ(vec_limit(0), kMost);
}

TEST(VecGrowth, RoomEnoughChangesNothing) {
    expect_growth(
        {.length = 1, .capacity = 4, .additional = 3, .stride = 8, .possible = true, .grown = 4});
    expect_growth(
        {.length = 0, .capacity = 0, .additional = 0, .stride = 8, .possible = true, .grown = 0});
}

// The larger of what is needed and twice the capacity, with no minimum.
TEST(VecGrowth, ItDoublesOrTakesWhatIsNeeded) {
    expect_growth(
        {.length = 0, .capacity = 0, .additional = 1, .stride = 8, .possible = true, .grown = 1});
    expect_growth(
        {.length = 4, .capacity = 4, .additional = 1, .stride = 8, .possible = true, .grown = 8});
    expect_growth(
        {.length = 4, .capacity = 4, .additional = 10, .stride = 8, .possible = true, .grown = 14});
}

// Elements of 2^61 bytes: at most three of them.
TEST(VecGrowth, TheLimitCapsTheDoublingAndRefusesWhatIsPastIt) {
    constexpr std::uint64_t kHuge = std::uint64_t{1} << 61U;
    expect_growth({.length = 2,
                   .capacity = 2,
                   .additional = 1,
                   .stride = kHuge,
                   .possible = true,
                   .grown = 3});
    expect_growth({.length = 3,
                   .capacity = 3,
                   .additional = 1,
                   .stride = kHuge,
                   .possible = false,
                   .grown = 3});
    expect_growth({.length = 1,
                   .capacity = 2,
                   .additional = kMost,
                   .stride = 8,
                   .possible = false,
                   .grown = 2});
}

TEST(VecGrowth, ElementsOfSizeZeroCountToTheLargestUsize) {
    expect_growth({.length = 0,
                   .capacity = 0,
                   .additional = kMost,
                   .stride = 0,
                   .possible = true,
                   .grown = kMost});
    expect_growth({.length = 1,
                   .capacity = 1,
                   .additional = kMost,
                   .stride = 0,
                   .possible = false,
                   .grown = 1});
    // Twice the capacity does not fit, so it is the limit.
    constexpr std::uint64_t kHalf = std::uint64_t{1} << 63U;
    expect_growth({.length = kHalf,
                   .capacity = kHalf,
                   .additional = 1,
                   .stride = 0,
                   .possible = true,
                   .grown = kMost});
}

static_assert(vec_growth(4, 4, 1, 1).capacity == 8);

}  // namespace
}  // namespace nex::rt
