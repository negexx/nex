// Exact integers for the constants of the checker (plan decisions D3, D4 and D9). Internal to
// nex_analysis.
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace nex::analysis::detail {

inline constexpr std::size_t kMaxIntegerBits = 4'096;

// A signed integer with a magnitude of at most kMaxIntegerBits bits. nullopt: over that limit.
class ExactInteger {
public:
    // A literal as the lexer accepts it: decimal, 0x or 0b, with '_' between digits.
    [[nodiscard]] static std::optional<ExactInteger> parse(std::string_view literal);
    [[nodiscard]] std::optional<ExactInteger> add(const ExactInteger& other) const;
    [[nodiscard]] std::optional<ExactInteger> subtract(const ExactInteger& other) const;
    [[nodiscard]] std::optional<ExactInteger> multiply(const ExactInteger& other) const;
    // Truncates toward zero. nullopt also for a zero divisor.
    [[nodiscard]] std::optional<ExactInteger> divide(const ExactInteger& other) const;
    [[nodiscard]] std::optional<ExactInteger> remainder(const ExactInteger& other) const;
    [[nodiscard]] ExactInteger negated() const;
    [[nodiscard]] bool is_zero() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> as_unsigned() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> as_signed() const noexcept;

    friend std::strong_ordering operator<=>(const ExactInteger& left,
                                            const ExactInteger& right) noexcept;
    friend bool operator==(const ExactInteger&, const ExactInteger&) = default;

private:
    // The 32-bit limbs of a magnitude, the least significant first, with no zero limb at the end.
    using Magnitude = std::vector<std::uint32_t>;

    // The magnitude, where it fits 64 bits.
    [[nodiscard]] std::optional<std::uint64_t> magnitude() const noexcept;

    // Trims the magnitude; zero is not negative. nullopt: over kMaxIntegerBits bits.
    [[nodiscard]] static std::optional<ExactInteger> make(Magnitude magnitude, bool negative);

    Magnitude limbs_;  // empty: zero
    bool negative_{};
};

}  // namespace nex::analysis::detail
