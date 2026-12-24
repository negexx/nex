// An optional ID in the space of the ID, which reads as std::optional does.
#include "support/compact_optional.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>

namespace {

struct Id {
    std::uint32_t index{};
};

using nex::CompactOptional;

static_assert(sizeof(CompactOptional<Id>) == sizeof(Id));
static_assert(!CompactOptional<Id>{}.has_value());
static_assert(!CompactOptional<std::uint32_t>{}.has_value());
static_assert(*CompactOptional<std::uint32_t>{0U} == 0U);

TEST(CompactOptional, ReadsAsAnOptionalDoes) {
    const CompactOptional<Id> none = std::nullopt;
    const CompactOptional<Id> first = Id{.index = 0};
    EXPECT_FALSE(none);
    EXPECT_TRUE(first);
    EXPECT_EQ(first->index, 0U);
    EXPECT_TRUE(none == std::nullopt);
    EXPECT_FALSE(first == none);
    EXPECT_FALSE(none == Id{.index = 0});
    EXPECT_TRUE(first == Id{.index = 0});
    EXPECT_EQ(none.value_or(Id{.index = 3}).index, 3U);
    EXPECT_THROW(static_cast<void>(none.value()), std::bad_optional_access);
}

TEST(CompactOptional, ConvertsFromAndToAnOptional) {
    const CompactOptional<Id> from = std::optional<Id>{Id{.index = 7}};
    const std::optional<Id> back = from;
    const std::optional<Id> gone = CompactOptional<Id>{std::optional<Id>{}};
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->index, 7U);
    EXPECT_FALSE(gone.has_value());
    EXPECT_TRUE(from == back);
}

}  // namespace
