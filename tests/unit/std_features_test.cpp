// Checks that the standard library under test provides the C++23 facilities the compiler is
// built on: the language level, std::expected, std::variant, std::span and std::pmr.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory_resource>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace {

enum class ParseError { empty, not_digit };

constexpr std::expected<int, ParseError> parse_digit(std::string_view text) noexcept {
    if (text.empty()) {
        return std::unexpected(ParseError::empty);
    }
    if (text.front() < '0' || text.front() > '9') {
        return std::unexpected(ParseError::not_digit);
    }
    return text.front() - '0';
}

}  // namespace

TEST(StdFeatures, LanguageLevelIsCxx23) {
    // Never C++26: MSVC maps /std:c++latest to the draft that follows C++23.
    EXPECT_EQ(__cplusplus, 202302L);
}

TEST(StdFeatures, ExpectedCarriesValueOrError) {
    constexpr auto ok = parse_digit("7");
    constexpr auto empty = parse_digit("");
    constexpr auto bad = parse_digit("x");

    static_assert(ok.has_value());
    EXPECT_EQ(ok.value(), 7);
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error(), ParseError::empty);
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error(), ParseError::not_digit);

    EXPECT_EQ(ok.transform([](int digit) { return digit * 2; }).value_or(-1), 14);
    EXPECT_EQ(bad.transform([](int digit) { return digit * 2; }).value_or(-1), -1);
    EXPECT_EQ(parse_digit("4")
                  .and_then([](int digit) -> std::expected<int, ParseError> { return digit + 1; })
                  .value(),
              5);
}

TEST(StdFeatures, VariantHoldsOneAlternative) {
    using Value = std::variant<std::monostate, int, std::string>;
    const std::vector<Value> values{Value{}, Value{3}, Value{std::string("nex")}};

    EXPECT_TRUE(std::holds_alternative<std::monostate>(values[0]));
    ASSERT_NE(std::get_if<int>(&values[1]), nullptr);
    EXPECT_EQ(*std::get_if<int>(&values[1]), 3);
    EXPECT_EQ(std::get_if<int>(&values[2]), nullptr);

    const auto describe = [](const Value& value) {
        return std::visit(
            [](const auto& alternative) -> std::string {
                using Alternative = std::decay_t<decltype(alternative)>;
                if constexpr (std::is_same_v<Alternative, std::monostate>) {
                    return "none";
                } else if constexpr (std::is_same_v<Alternative, int>) {
                    return "int";
                } else {
                    return "text";
                }
            },
            value);
    };
    EXPECT_EQ(describe(values[0]), "none");
    EXPECT_EQ(describe(values[1]), "int");
    EXPECT_EQ(describe(values[2]), "text");
}

TEST(StdFeatures, SpanViewsContiguousStorageWithoutCopying) {
    std::array<std::uint8_t, 6> bytes{1, 2, 3, 4, 5, 6};
    const std::span<const std::uint8_t> all{bytes};

    EXPECT_EQ(all.size(), 6U);
    EXPECT_EQ(all.data(), bytes.data());
    EXPECT_EQ(all.first(2).back(), 2);
    EXPECT_EQ(all.last(2).front(), 5);
    EXPECT_EQ(all.subspan(1, 3).data(), bytes.data() + 1);
    EXPECT_EQ(std::as_bytes(all).size(), 6U);

    const std::span<std::uint8_t> window = std::span{bytes}.subspan(2, 2);
    window.front() = 9;
    EXPECT_EQ(bytes[2], 9);
}

TEST(StdFeatures, PmrContainerGrowsInsideItsResource) {
    std::array<std::byte, 4096> storage{};
    std::pmr::monotonic_buffer_resource arena{storage.data(), storage.size(),
                                              std::pmr::null_memory_resource()};
    {
        std::pmr::vector<int> numbers{&arena};
        for (int value = 0; value < 100; ++value) {
            numbers.push_back(value);
        }
        EXPECT_EQ(numbers.size(), 100U);
        EXPECT_EQ(numbers.get_allocator().resource(), &arena);
        const auto* first = reinterpret_cast<const std::byte*>(numbers.data());
        EXPECT_GE(first, storage.data());
        EXPECT_LT(first, storage.data() + storage.size());
    }
    // Every object is destroyed before the resource releases its memory.
    arena.release();
}
