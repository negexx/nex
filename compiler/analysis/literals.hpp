// What a numeric literal may be: the ranges of the integer types, the kinds that take a literal and
// the floats that stay finite (reference, Integer literals and Float literals). Internal to
// nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/integer.hpp"

#include <string_view>

namespace nex::analysis::detail {

// False for a kind that is no integer type. usize and isize are 64 bits.
[[nodiscard]] bool is_integer(TypeKind kind) noexcept;
// Whether the value is one of the integer type; false for a kind that is no integer type.
[[nodiscard]] bool integer_fits(const ExactInteger& value, TypeKind kind) noexcept;
// Whether a float literal, as the lexer accepts it, is finite once rounded to f32 or f64. A value
// too small rounds to zero, which is finite.
[[nodiscard]] bool rounds_to_finite(std::string_view literal, bool single_precision);
// The value of a float literal that rounds_to_finite accepts, rounded to f32 or f64: zero where it
// is too small.
[[nodiscard]] double float_value(std::string_view literal, bool single_precision);

}  // namespace nex::analysis::detail
