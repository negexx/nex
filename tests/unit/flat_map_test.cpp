// The hash map of the memos of the checker: it keeps each value under its key, however many there
// are.
#include "analysis/flat_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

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

// The hash gives these keys the last slot of the 16 that a map starts with, worked out apart from
// it. So each but the first is found by the probe alone, which goes on from slot 0.
constexpr std::array<std::uint32_t, 4> kColliding{11, 32, 43, 64};

// Looks up each of those keys, and value_of gives what is to be found.
template <class ValueOf>
void expect_colliding(const FlatMap<1, std::uint32_t>& map, std::string_view when,
                      ValueOf value_of) {
    for (const std::uint32_t key : kColliding) {
        EXPECT_EQ(map.find({key}), value_of(key)) << when << ", key " << key;
    }
}

// A slot that clear left taken would end no probe, and give the value of a key that is gone.
TEST(FlatMap, AClearedMapForgetsKeysThatCollided) {
    using Found = std::optional<std::uint32_t>;
    FlatMap<1, std::uint32_t> map;
    map.clear();
    EXPECT_EQ(map.size(), 0U);
    // Each key in turn comes first after the clear, and so takes the slot that all start from.
    for (const std::uint32_t kept : kColliding) {
        SCOPED_TRACE(kept);
        for (const std::uint32_t key : kColliding) {
            map.insert({key}, key + 100);
        }
        expect_colliding(map, "all inserted", [](std::uint32_t key) { return Found{key + 100}; });
        map.clear();
        EXPECT_EQ(map.size(), 0U);
        expect_colliding(map, "cleared", [](std::uint32_t) { return Found{}; });
        map.insert({kept}, 7);
        EXPECT_EQ(map.size(), 1U);
        expect_colliding(map, "one inserted",
                         [kept](std::uint32_t key) { return key == kept ? Found{7U} : Found{}; });
        map.clear();
    }
}

// Fills the map with count keys from first on, and clears it.
void expect_round(FlatMap<1, std::uint32_t>& map, std::uint32_t round, std::uint32_t first,
                  std::uint32_t count) {
    for (std::uint32_t key = first; key < first + count; ++key) {
        ASSERT_EQ(map.find({key}), std::nullopt);
        map.insert({key}, key + round);
    }
    ASSERT_EQ(map.size(), count);
    for (std::uint32_t key = first; key < first + count; ++key) {
        ASSERT_EQ(map.find({key}), std::optional<std::uint32_t>{key + round});
    }
    map.clear();
    ASSERT_EQ(map.size(), 0U);
}

// Rounds of few and of many keys, so that the table grows between two clears and is then far larger
// than what the next round needs.
TEST(FlatMap, AClearedMapIsUsedAgain) {
    constexpr std::uint32_t kRounds = 300;
    FlatMap<1, std::uint32_t> map;
    std::uint32_t first = 0;
    for (std::uint32_t round = 0; round < kRounds; ++round) {
        SCOPED_TRACE(round);
        const std::uint32_t count = round % 50 == 49 ? 20 * round : round % 9;
        expect_round(map, round, first, count);
        if (HasFatalFailure()) {
            return;
        }
        for (std::uint32_t key = first; key < first + count; ++key) {
            ASSERT_EQ(map.find({key}), std::nullopt);
        }
        // Half of the keys come again in the next round.
        first += count / 2;
    }
}

}  // namespace
