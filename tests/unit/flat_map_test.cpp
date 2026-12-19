// The hash map of the memos of the checker: it keeps each value under its key, however many there
// are.
#include "analysis/flat_map.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace {

using nex::analysis::FlatMap;

TEST(FlatMap, NothingIsFoundThatWasNotInserted) {
    FlatMap<2, std::uint32_t> map;
    EXPECT_EQ(map.size(), 0U);
    EXPECT_EQ(map.find({0, 0}), std::nullopt);
    map.insert({1, 2}, 3);
    EXPECT_EQ(map.size(), 1U);
    EXPECT_EQ(map.find({1, 2}), std::optional<std::uint32_t>{3U});
    EXPECT_EQ(map.find({2, 1}), std::nullopt);
    EXPECT_EQ(map.find({0, 0}), std::nullopt);
}

// The table of slots grows many times on the way, and the keys differ in any of their words.
TEST(FlatMap, ManyKeysKeepTheirValues) {
    constexpr std::uint32_t kKeys = 50'000;
    FlatMap<4, std::uint32_t> map;
    for (std::uint32_t at = 0; at < kKeys; ++at) {
        map.insert({at, 0, 0, 0}, at);
        map.insert({0, 0, 0, at + 1}, at + kKeys);
    }
    EXPECT_EQ(map.size(), std::size_t{2} * kKeys);
    for (std::uint32_t at = 0; at < kKeys; ++at) {
        ASSERT_EQ(map.find({at, 0, 0, 0}), std::optional<std::uint32_t>{at});
        ASSERT_EQ(map.find({0, 0, 0, at + 1}), std::optional<std::uint32_t>{at + kKeys});
        ASSERT_EQ(map.find({0, 0, at + 1, 0}), std::nullopt);
    }
}

}  // namespace
