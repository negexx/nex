// Sign and magnitude, with schoolbook multiplication and binary long division: a magnitude has at
// most 128 limbs, so nothing needs to be faster.
#include "analysis/integer.hpp"

#include <algorithm>
#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

constexpr std::size_t kLimbBits = 32;

using Limbs = std::vector<std::uint32_t>;
using LimbView = std::span<const std::uint32_t>;

void trim(Limbs& limbs) noexcept {
    while (!limbs.empty() && limbs.back() == 0) {
        limbs.pop_back();
    }
}

[[nodiscard]] std::size_t bit_length(LimbView limbs) noexcept {
    return limbs.empty() ? 0
                         : ((limbs.size() - 1) * kLimbBits) +
                               static_cast<std::size_t>(std::bit_width(limbs.back()));
}

// Of two trimmed magnitudes.
[[nodiscard]] std::strong_ordering compare(LimbView left, LimbView right) noexcept {
    if (left.size() != right.size()) {
        return left.size() <=> right.size();
    }
    for (std::size_t at = left.size(); at-- > 0;) {
        if (left[at] != right[at]) {
            return left[at] <=> right[at];
        }
    }
    return std::strong_ordering::equal;
}

[[nodiscard]] Limbs sum(LimbView left, LimbView right) {
    Limbs result(std::max(left.size(), right.size()) + 1);
    std::uint64_t carry = 0;
    for (std::size_t at = 0; at < result.size(); ++at) {
        carry += at < left.size() ? left[at] : 0U;
        carry += at < right.size() ? right[at] : 0U;
        result[at] = static_cast<std::uint32_t>(carry);
        carry >>= kLimbBits;
    }
    trim(result);
    return result;
}

// left - right, where left is at least right.
[[nodiscard]] Limbs difference(LimbView left, LimbView right) {
    Limbs result(left.size());
    std::uint64_t borrow = 0;
    for (std::size_t at = 0; at < left.size(); ++at) {
        const std::uint64_t take = (at < right.size() ? right[at] : 0U) + borrow;
        borrow = left[at] < take ? 1U : 0U;
        result[at] = static_cast<std::uint32_t>(left[at] - take);
    }
    trim(result);
    return result;
}

[[nodiscard]] Limbs product(LimbView left, LimbView right) {
    Limbs result(left.size() + right.size());
    for (std::size_t at = 0; at < left.size(); ++at) {
        std::uint64_t carry = 0;
        for (std::size_t over = 0; over < right.size(); ++over) {
            carry += result[at + over] + (std::uint64_t{left[at]} * right[over]);
            result[at + over] = static_cast<std::uint32_t>(carry);
            carry >>= kLimbBits;
        }
        result[at + right.size()] = static_cast<std::uint32_t>(carry);
    }
    trim(result);
    return result;
}

// limbs * factor + addend, in place.
void scale(Limbs& limbs, std::uint32_t factor, std::uint32_t addend) {
    std::uint64_t carry = addend;
    for (std::uint32_t& limb : limbs) {
        carry += std::uint64_t{limb} * factor;
        limb = static_cast<std::uint32_t>(carry);
        carry >>= kLimbBits;
    }
    if (carry != 0) {
        limbs.push_back(static_cast<std::uint32_t>(carry));
    }
}

struct Division {
    Limbs quotient;
    Limbs remainder;
};

// The divisor is not zero.
[[nodiscard]] Division long_division(LimbView dividend, LimbView divisor) {
    Division result{.quotient = Limbs(dividend.size()), .remainder = {}};
    for (std::size_t bit = bit_length(dividend); bit-- > 0;) {
        // remainder = remainder * 2 + the bit of the dividend
        const std::uint32_t next = (dividend[bit / kLimbBits] >> (bit % kLimbBits)) & 1U;
        scale(result.remainder, 2, next);
        if (compare(result.remainder, divisor) >= 0) {
            result.remainder = difference(result.remainder, divisor);
            result.quotient[bit / kLimbBits] |= 1U << (bit % kLimbBits);
        }
    }
    trim(result.quotient);
    return result;
}

// The value of a digit of any base up to 16.
[[nodiscard]] constexpr std::optional<std::uint32_t> digit_value(char character) noexcept {
    if (character >= '0' && character <= '9') {
        return static_cast<std::uint32_t>(character - '0');
    }
    if (character >= 'a' && character <= 'f') {
        return static_cast<std::uint32_t>(character - 'a' + 10);
    }
    if (character >= 'A' && character <= 'F') {
        return static_cast<std::uint32_t>(character - 'A' + 10);
    }
    return std::nullopt;
}

}  // namespace

std::optional<ExactInteger> ExactInteger::make(Magnitude magnitude, bool negative) {
    trim(magnitude);
    if (bit_length(magnitude) > kMaxIntegerBits) {
        return std::nullopt;
    }
    ExactInteger result;
    result.negative_ = negative && !magnitude.empty();
    result.limbs_ = std::move(magnitude);
    return result;
}

std::optional<ExactInteger> ExactInteger::parse(std::string_view literal) {
    std::uint32_t base = 10;
    if (literal.starts_with("0x")) {
        base = 16;
        literal.remove_prefix(2);
    } else if (literal.starts_with("0b")) {
        base = 2;
        literal.remove_prefix(2);
    }
    Magnitude magnitude;
    bool has_digit = false;
    for (const char character : literal) {
        if (character == '_') {
            continue;
        }
        const std::optional<std::uint32_t> digit = digit_value(character);
        if (!digit || *digit >= base) {
            return std::nullopt;
        }
        has_digit = true;
        scale(magnitude, base, *digit);
        // Stops at once, so that a long literal costs no more than its length times the limit.
        if (bit_length(magnitude) > kMaxIntegerBits) {
            return std::nullopt;
        }
    }
    if (!has_digit) {
        return std::nullopt;
    }
    return make(std::move(magnitude), false);
}

std::optional<ExactInteger> ExactInteger::add(const ExactInteger& other) const {
    if (negative_ == other.negative_) {
        return make(sum(limbs_, other.limbs_), negative_);
    }
    if (compare(limbs_, other.limbs_) >= 0) {
        return make(difference(limbs_, other.limbs_), negative_);
    }
    return make(difference(other.limbs_, limbs_), other.negative_);
}

std::optional<ExactInteger> ExactInteger::subtract(const ExactInteger& other) const {
    return add(other.negated());
}

std::optional<ExactInteger> ExactInteger::multiply(const ExactInteger& other) const {
    return make(product(limbs_, other.limbs_), negative_ != other.negative_);
}

std::optional<ExactInteger> ExactInteger::divide(const ExactInteger& other) const {
    if (other.is_zero()) {
        return std::nullopt;
    }
    return make(long_division(limbs_, other.limbs_).quotient, negative_ != other.negative_);
}

std::optional<ExactInteger> ExactInteger::remainder(const ExactInteger& other) const {
    if (other.is_zero()) {
        return std::nullopt;
    }
    return make(long_division(limbs_, other.limbs_).remainder, negative_);
}

ExactInteger ExactInteger::negated() const {
    ExactInteger result = *this;
    result.negative_ = !negative_ && !limbs_.empty();
    return result;
}

bool ExactInteger::is_zero() const noexcept { return limbs_.empty(); }

std::optional<std::uint64_t> ExactInteger::magnitude() const noexcept {
    if (bit_length(limbs_) > 64) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (std::size_t at = limbs_.size(); at-- > 0;) {
        value = (value << kLimbBits) | limbs_[at];
    }
    return value;
}

std::optional<std::uint64_t> ExactInteger::as_unsigned() const noexcept {
    return negative_ ? std::nullopt : magnitude();
}

std::optional<std::int64_t> ExactInteger::as_signed() const noexcept {
    const std::optional<std::uint64_t> value = magnitude();
    constexpr auto kMax = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (!value || *value > kMax + (negative_ ? 1U : 0U)) {
        return std::nullopt;
    }
    // In unsigned arithmetic, then converted, which is modular: the least value has no positive.
    return static_cast<std::int64_t>(negative_ ? 0U - *value : *value);
}

std::strong_ordering operator<=>(const ExactInteger& left, const ExactInteger& right) noexcept {
    if (left.negative_ != right.negative_) {
        return left.negative_ ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    return left.negative_ ? compare(right.limbs_, left.limbs_) : compare(left.limbs_, right.limbs_);
}

}  // namespace nex::analysis::detail
