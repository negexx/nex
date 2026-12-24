// The table of the targets and path segments of a module: a key has the run that was made for it,
// and a run stays where it is while others are made.
#include "analysis/sparse_runs.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace {

using nex::analysis::SparseRuns;

TEST(SparseRuns, AKeyHasTheRunThatWasMadeForIt) {
    SparseRuns<std::uint32_t> table{4};
    EXPECT_TRUE(table.find(1).empty());
    EXPECT_TRUE(table.find(100).empty());
    const std::span<std::uint32_t> made = table.claim(1, 3, 7);
    EXPECT_EQ(made.size(), 3U);
    EXPECT_TRUE(std::ranges::all_of(made, [](std::uint32_t element) { return element == 7; }));
    made[2] = 9;
    // A second claim gives the run as it is.
    EXPECT_EQ(table.claim(1, 3, 0)[2], 9U);
    EXPECT_EQ(table.find(1).size(), 3U);
    EXPECT_EQ(table.count(), 1U);
    // A key beyond those that were known to come.
    table.claim(100, 1, 5);
    EXPECT_EQ(table.find(100).front(), 5U);
    EXPECT_EQ(table.keys(), 101U);
    EXPECT_EQ(table.count(), 2U);
}

TEST(SparseRuns, AnErasedRunIsMadeAnew) {
    SparseRuns<std::uint32_t> table;
    table.claim(2, 2, 1)[0] = 8;
    table.erase(2);
    table.erase(2);
    table.erase(3);
    EXPECT_TRUE(table.find(2).empty());
    EXPECT_EQ(table.count(), 0U);
    EXPECT_EQ(table.claim(2, 2, 4)[0], 4U);
    EXPECT_EQ(table.count(), 1U);
    table.clear();
    EXPECT_TRUE(table.find(2).empty());
    EXPECT_EQ(table.count(), 0U);
}

// Each key from the first up to the end has a run of 1 + key % 5 elements, which ends in the key.
void expect_own_runs(const SparseRuns<std::uint32_t>& table, std::uint32_t first,
                     std::uint32_t end) {
    for (std::uint32_t key = first; key < end; ++key) {
        const std::span<const std::uint32_t> run = table.find(key);
        ASSERT_EQ(run.size(), 1 + (key % 5));
        ASSERT_EQ(run.back(), key);
    }
}

// Runs of many sizes, one of them longer than a block, stay where they were made.
TEST(SparseRuns, ARunStaysWhereItIsWhileOthersAreMade) {
    constexpr std::uint32_t kKeys = 5'000;
    constexpr std::size_t kLong = 3'000;
    SparseRuns<std::uint32_t> table{kKeys};
    const std::span<std::uint32_t> first = table.claim(0, 2, 11);
    const std::span<std::uint32_t> wide = table.claim(1, kLong, 12);
    for (std::uint32_t key = 2; key < kKeys; ++key) {
        table.claim(key, 1 + (key % 5), key);
    }
    EXPECT_EQ(table.find(0).data(), first.data());
    EXPECT_EQ(table.find(1).data(), wide.data());
    EXPECT_EQ(wide.back(), 12U);
    expect_own_runs(table, 2, kKeys);
}

}  // namespace
