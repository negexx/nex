// The values of the constants that the checker has evaluated, for lowering, and the values of the
// literals of a body. A value holds others by their IDs, so nothing nests, what constants share is
// kept once, and a spread is never expanded.
#pragma once

#include "names/resolution.hpp"

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::analysis {

// An index into ConstantTable::values.
struct ConstantId {
    std::uint32_t index{};

    friend auto operator<=>(const ConstantId&, const ConstantId&) = default;
};

// A float, or an integer whose magnitude is over 64 bits.
struct ConstantUnsupported {
    friend bool operator==(const ConstantUnsupported&, const ConstantUnsupported&) = default;
};

// Zero is not negative.
struct ConstantInteger {
    std::uint64_t magnitude{};
    bool negative{};

    friend bool operator==(const ConstantInteger&, const ConstantInteger&) = default;
};

struct ConstantPart {
    ConstantId value{};
    bool spread{};  // the value is an array, whose elements go here
};

struct ConstantArray {
    std::vector<ConstantPart> parts;
};

struct ConstantField {
    names::SymbolId field{};
    ConstantId value{};
};

// The fields that the literal gives, as it is written. Each of the others has its default, which is
// not here.
struct ConstantStruct {
    std::vector<ConstantField> given;
};

struct ConstantCase {
    names::SymbolId symbol{};
    std::vector<ConstantId> payload;
};

// A string holds its bytes, with the escapes decoded. What type a value has, its use says: an
// untyped constant has none of its own.
using ConstantValue = std::variant<ConstantUnsupported, ConstantInteger, bool, std::string,
                                   ConstantArray, ConstantStruct, ConstantCase>;

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct ConstantTable {
    // A part of a value comes before it.
    std::vector<ConstantValue> values;
    // The module constants and the consts of blocks that have a value.
    std::map<names::SymbolId, ConstantId> constants;
};

// The value of an integer literal as flow::Const has it: the token, or a negated number, with the
// parentheses, blanks and comments that may stand in it. nullopt: another literal, or a magnitude
// over 64 bits.
[[nodiscard]] std::optional<ConstantInteger> integer_literal(std::string_view text);

// The bytes of a string literal that the lexer accepts, given with its quotes.
[[nodiscard]] std::string text_literal(std::string_view token);

}  // namespace nex::analysis
