// Many short lists in one array: each has its elements in the order in which they were found.
#include "support/rows.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace {

using nex::Rows;

[[nodiscard]] std::vector<int> of(std::span<const int> row) { return {row.begin(), row.end()}; }

TEST(Rows, EachListKeepsTheOrderOfWhatWasFound) {
    const std::vector<std::pair<std::uint32_t, int>> found{{2, 5}, {0, 1}, {2, 4}, {2, 6}, {0, 0}};
    const Rows<int> rows{4, found};
    ASSERT_EQ(rows.size(), 4U);
    EXPECT_EQ(of(rows[0]), (std::vector{1, 0}));
    EXPECT_TRUE(rows[1].empty());
    EXPECT_EQ(of(rows[2]), (std::vector{5, 4, 6}));
    EXPECT_TRUE(rows[3].empty());
}

TEST(Rows, ACopyOfAListIsAfterTheLast) {
    const std::vector<std::pair<std::uint32_t, int>> found{{0, 3}, {0, 1}, {1, 2}};
    Rows<int> rows{2, found};
    rows.add_copy_of(0);
    rows[2][0] = 9;
    std::ranges::sort(rows[0]);
    ASSERT_EQ(rows.size(), 3U);
    EXPECT_EQ(of(rows[0]), (std::vector{1, 3}));
    EXPECT_EQ(of(rows[1]), (std::vector{2}));
    EXPECT_EQ(of(rows[2]), (std::vector{9, 1}));
}

TEST(Rows, AListCanBeAddedAfterTheLast) {
    Rows<int> rows;
    rows.add(std::vector{4, 2});
    rows.add({});
    rows.add(std::vector{7});
    ASSERT_EQ(rows.size(), 3U);
    EXPECT_EQ(of(rows[0]), (std::vector{4, 2}));
    EXPECT_TRUE(rows[1].empty());
    EXPECT_EQ(of(rows[2]), (std::vector{7}));
}

TEST(Rows, NoListIsMadeOfNothing) {
    const Rows<int> rows;
    EXPECT_EQ(rows.size(), 0U);
}

}  // namespace
