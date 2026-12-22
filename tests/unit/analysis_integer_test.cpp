// The exact integers of the checker (slice 5 decisions D3, D4 and D9).
#include "analysis/integer.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace {

using nex::analysis::detail::ExactInteger;

constexpr std::uint64_t kU64Max = std::numeric_limits<std::uint64_t>::max();
constexpr std::int64_t kI64Min = std::numeric_limits<std::int64_t>::min();

// The value of a literal (ADD_FAILURE when it does not parse).
[[nodiscard]] ExactInteger value(std::string_view literal) {
    const std::optional<ExactInteger> parsed = ExactInteger::parse(literal);
    EXPECT_TRUE(parsed.has_value()) << literal;
    return parsed.value_or(ExactInteger{});
}

// The value of a result (ADD_FAILURE when there is none).
[[nodiscard]] ExactInteger some(const std::optional<ExactInteger>& result) {
    EXPECT_TRUE(result.has_value());
    return result.value_or(ExactInteger{});
}

TEST(AnalysisIntegers, Values) {
    EXPECT_EQ(value("0xdead_BEEF").as_unsigned(), 3735928559U);
    EXPECT_EQ(value("0b1010_0101").as_unsigned(), 165U);
    EXPECT_EQ(value("1_000_000").as_unsigned(), 1000000U);

    const ExactInteger max = value("18446744073709551615");
    const ExactInteger one = value("1");
    EXPECT_EQ(some(some(max.add(one)).subtract(one)).as_unsigned(), kU64Max);
    EXPECT_EQ(some(max.add(one)).as_unsigned(), std::nullopt);

    const ExactInteger two_to_64 = value("0x1_0000_0000_0000_0000");
    EXPECT_EQ(some(some(two_to_64.multiply(two_to_64)).divide(two_to_64)), two_to_64);

    const ExactInteger minus_seven = value("7").negated();
    const ExactInteger two = value("2");
    EXPECT_EQ(some(minus_seven.divide(two)).as_signed(), -3);
    EXPECT_EQ(some(minus_seven.remainder(two)).as_signed(), -1);
    EXPECT_EQ(some(value("7").remainder(two.negated())).as_signed(), 1);

    EXPECT_FALSE(one.divide(value("0")).has_value());
    EXPECT_FALSE(one.remainder(value("0")).has_value());
}

TEST(AnalysisIntegers, SquaringStopsAtTheLimit) {
    ExactInteger square = value("18446744073709551615");
    for (int round = 0; round < 6; ++round) {
        square = some(square.multiply(square));
    }
    EXPECT_FALSE(square.multiply(square).has_value());
}

TEST(AnalysisIntegers, TheLimitIsOnTheMagnitude) {
    // 2^4095 has 4096 bits, and one more doubling is over the limit, for either sign.
    const std::string at_limit = "0x8" + std::string(1023, '0');
    const std::string over_limit = "0x1" + std::string(1024, '0');
    const ExactInteger largest = value(at_limit);
    EXPECT_FALSE(ExactInteger::parse(over_limit).has_value());
    EXPECT_FALSE(largest.add(largest).has_value());
    EXPECT_FALSE(largest.negated().subtract(largest).has_value());
}

TEST(AnalysisIntegers, SignsAndOrder) {
    const ExactInteger zero = value("0");
    const ExactInteger three = value("3");
    const ExactInteger five = value("5");
    EXPECT_TRUE(zero.is_zero());
    EXPECT_EQ(zero.negated(), zero);
    EXPECT_EQ(some(three.subtract(five)).as_signed(), -2);
    EXPECT_EQ(some(three.negated().add(five)).as_signed(), 2);
    EXPECT_EQ(some(three.negated().multiply(five.negated())).as_signed(), 15);
    EXPECT_EQ(some(five.subtract(five)), zero);
    EXPECT_LT(five.negated(), three.negated());
    EXPECT_LT(three.negated(), zero);
    EXPECT_LT(three, five);
    EXPECT_GT(value("0x1_0000_0000"), five);

    EXPECT_EQ(three.negated().as_unsigned(), std::nullopt);
    const ExactInteger two_to_63 = value("9223372036854775808");
    EXPECT_EQ(two_to_63.as_signed(), std::nullopt);
    EXPECT_EQ(two_to_63.negated().as_signed(), kI64Min);
}

TEST(AnalysisIntegers, ABadLiteralIsNothing) {
    EXPECT_FALSE(ExactInteger::parse("").has_value());
    EXPECT_FALSE(ExactInteger::parse("0x").has_value());
    EXPECT_FALSE(ExactInteger::parse("0b12").has_value());
    EXPECT_FALSE(ExactInteger::parse("12a").has_value());
}

}  // namespace
