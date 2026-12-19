#include "analysis/literals.hpp"

#include "analysis/analysis.hpp"
#include "analysis/integer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace nex::analysis::detail {

namespace {

struct IntegerRange {
    TypeKind kind{};
    std::int64_t lowest{};
    std::uint64_t highest{};
};

template <typename Integer> [[nodiscard]] constexpr IntegerRange range_of(TypeKind kind) noexcept {
    return IntegerRange{.kind = kind,
                        .lowest = static_cast<std::int64_t>(std::numeric_limits<Integer>::min()),
                        .highest = static_cast<std::uint64_t>(std::numeric_limits<Integer>::max())};
}

constexpr std::array<IntegerRange, 10> kRanges{{
    range_of<std::int8_t>(TypeKind::i8),
    range_of<std::int16_t>(TypeKind::i16),
    range_of<std::int32_t>(TypeKind::i32),
    range_of<std::int64_t>(TypeKind::i64),
    range_of<std::uint8_t>(TypeKind::u8),
    range_of<std::uint16_t>(TypeKind::u16),
    range_of<std::uint32_t>(TypeKind::u32),
    range_of<std::uint64_t>(TypeKind::u64),
    range_of<std::int64_t>(TypeKind::isize),
    range_of<std::uint64_t>(TypeKind::usize),
}};

[[nodiscard]] constexpr std::optional<IntegerRange> integer_range(TypeKind kind) noexcept {
    const auto found = std::ranges::find(kRanges, kind, &IntegerRange::kind);
    return found == kRanges.end() ? std::nullopt : std::optional{*found};
}

// Whether the first significant digit of a float literal stands for one or more. A literal that
// does not fit a float type is then too large, and otherwise too small. The text has no '_'.
[[nodiscard]] bool at_least_one(std::string_view text) noexcept {
    const std::size_t mark = std::min(text.find_first_of("eE"), text.size());
    const std::string_view mantissa = text.substr(0, mark);
    const std::size_t first = mantissa.find_first_not_of("0.");
    if (first == std::string_view::npos) {
        return false;  // zero
    }
    const auto point = static_cast<std::int64_t>(std::min(mantissa.find('.'), mantissa.size()));
    const auto digit = static_cast<std::int64_t>(first);
    // The power of ten of that digit, before the exponent.
    const std::int64_t power = digit < point ? point - digit - 1 : point - digit;

    std::string_view written = text.substr(std::min(mark + 1, text.size()));
    const bool negative = written.starts_with('-');
    if (negative || written.starts_with('+')) {
        written.remove_prefix(1);
    }
    // Far past the length of any literal, so that a longer exponent decides alone.
    constexpr std::int64_t kFar = 1'000'000'000'000;
    std::int64_t exponent = 0;
    for (const char character : written) {
        exponent = std::min((exponent * 10) + (character - '0'), kFar);
    }
    return power + (negative ? -exponent : exponent) >= 0;
}

// nullopt: too large for the type. A value too small stays zero. The text has no '_'.
template <typename Float>
[[nodiscard]] std::optional<double> converted(std::string_view text) noexcept {
    Float value{};
    const char* const last = std::to_address(text.end());
    const auto [end, error] = std::from_chars(std::to_address(text.begin()), last, value);
    if (end != last || (error == std::errc::result_out_of_range && at_least_one(text))) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] std::optional<double> parsed(std::string_view literal, bool single_precision) {
    std::string digits;
    std::ranges::copy_if(literal, std::back_inserter(digits),
                         [](char character) { return character != '_'; });
    return single_precision ? converted<float>(digits) : converted<double>(digits);
}

}  // namespace

bool is_integer(TypeKind kind) noexcept { return integer_range(kind).has_value(); }

bool integer_fits(const ExactInteger& value, TypeKind kind) noexcept {
    const std::optional<IntegerRange> range = integer_range(kind);
    if (!range) {
        return false;
    }
    if (const std::optional<std::uint64_t> natural = value.as_unsigned()) {
        return *natural <= range->highest;
    }
    const std::optional<std::int64_t> negative = value.as_signed();
    return negative && *negative >= range->lowest;
}

bool rounds_to_finite(std::string_view literal, bool single_precision) {
    return parsed(literal, single_precision).has_value();
}

double float_value(std::string_view literal, bool single_precision) {
    return parsed(literal, single_precision).value_or(0.0);
}

}  // namespace nex::analysis::detail
