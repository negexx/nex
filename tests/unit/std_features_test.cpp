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
#include <string_view>
#include <variant>
#include <vector>

namespace {

enum class ParseError { empty, not_digit };

// True for an ASCII decimal digit.
[[nodiscard]] constexpr bool is_digit(char character) noexcept {
    return character >= '0' && character <= '9';
}

[[nodiscard]] constexpr std::expected<int, ParseError> parse_digit(std::string_view text) noexcept {
    if (text.empty()) {
        return std::unexpected(ParseError::empty);
    }
    if (!is_digit(text.front())) {
        return std::unexpected(ParseError::not_digit);
    }
    return text.front() - '0';
}

using Value = std::variant<std::monostate, int, std::string>;

[[nodiscard]] constexpr std::string_view
describe_alternative(std::monostate /*alternative*/) noexcept {
    return "none";
}

[[nodiscard]] constexpr std::string_view describe_alternative(int /*alternative*/) noexcept {
    return "int";
}

[[nodiscard]] constexpr std::string_view
describe_alternative(std::string_view /*alternative*/) noexcept {
    return "text";
}

// std::visit fails to compile if an alternative has no describe_alternative overload. It is not
// noexcept: visiting a valueless variant throws.
[[nodiscard]] constexpr std::string_view describe(const Value& value) {
    return std::visit([](const auto& alternative) { return describe_alternative(alternative); },
                      value);
}

}  // namespace

TEST(StdFeatures, LanguageLevelIsCxx23) {
    // Never C++26: MSVC maps /std:c++latest to the draft that follows C++23.
    EXPECT_EQ(__cplusplus, 202302L);
}

TEST(StdFeatures, ExpectedCarriesValueOrError) {
    constexpr auto kOk = parse_digit("7");
    constexpr auto kEmpty = parse_digit("");
    constexpr auto kBad = parse_digit("x");

    static_assert(kOk.has_value());
    EXPECT_EQ(kOk.value(), 7);
    ASSERT_FALSE(kEmpty.has_value());
    EXPECT_EQ(kEmpty.error(), ParseError::empty);
    ASSERT_FALSE(kBad.has_value());
    EXPECT_EQ(kBad.error(), ParseError::not_digit);

    EXPECT_EQ(kOk.transform([](int digit) { return digit * 2; }).value_or(-1), 14);
    EXPECT_EQ(kBad.transform([](int digit) { return digit * 2; }).value_or(-1), -1);
    EXPECT_EQ(parse_digit("4")
                  .and_then([](int digit) -> std::expected<int, ParseError> { return digit + 1; })
                  .value(),
              5);
}

TEST(StdFeatures, VariantHoldsOneAlternative) {
    const std::array values{Value{}, Value{3}, Value{std::string("nex")}};

    EXPECT_TRUE(std::holds_alternative<std::monostate>(values[0]));
    ASSERT_NE(std::get_if<int>(&values[1]), nullptr);
    EXPECT_EQ(*std::get_if<int>(&values[1]), 3);
    EXPECT_EQ(std::get_if<int>(&values[2]), nullptr);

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
    EXPECT_EQ(all.subspan(1, 3).data(), &bytes[1]);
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
        // The upstream is null_memory_resource(), so growth beyond the arena would have thrown.
        EXPECT_EQ(numbers.get_allocator().resource(), &arena);
    }
    // Every object is destroyed before the resource releases its memory.
    arena.release();
}
