// The generated families of the scaling gate (slice 3, step 14a). generate builds the text of one
// family with a number of units; scaling_test.cpp parses every family at 200, 2,000 and 20,000
// units and gates the work counters on them.
#pragma once

#include "storage_workloads.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace nex_test {

enum class Family {
    many_small_items,
    long_statement_list,
    one_very_long_line,
    long_binary_chain,
    long_call_arguments,
    long_call_chain,
    long_method_chain,
    nesting_under_limit,
    error_in_every_item,
    error_in_every_statement,
};

inline constexpr std::array<Family, 10> kFamilies{
    Family::many_small_items,         Family::long_statement_list, Family::one_very_long_line,
    Family::long_binary_chain,        Family::long_call_arguments, Family::long_call_chain,
    Family::long_method_chain,        Family::nesting_under_limit, Family::error_in_every_item,
    Family::error_in_every_statement,
};

// The sizes of the gate, in units. kUnitCounts[0] is the base (1x) and the others are 10x and 100x.
inline constexpr std::array<std::size_t, 3> kUnitCounts{200, 2000, 20000};

[[nodiscard]] constexpr std::string_view family_name(Family family) noexcept {
    switch (family) {
        case Family::many_small_items:
            return "many-small-items";
        case Family::long_statement_list:
            return "long-statement-list";
        case Family::one_very_long_line:
            return "one-very-long-line";
        case Family::long_binary_chain:
            return "long-binary-chain";
        case Family::long_call_arguments:
            return "long-call-arguments";
        case Family::long_call_chain:
            return "long-call-chain";
        case Family::long_method_chain:
            return "long-method-chain";
        case Family::nesting_under_limit:
            return "nesting-under-limit";
        case Family::error_in_every_item:
            return "error-in-every-item";
        case Family::error_in_every_statement:
            return "error-in-every-statement";
    }
    std::unreachable();
}

// The recovery-heavy families: every unit is one syntax error, so every unit is one region.
[[nodiscard]] constexpr bool is_error_dense(Family family) noexcept {
    return family == Family::error_in_every_item || family == Family::error_in_every_statement;
}

// Nested aliases of `levels` levels in all: each alias is `Option<` around `u8` and up to
// kNestingLevels levels (255, one under the limit of 256 that the depth guard allows), and the last
// alias holds the levels that remain. Every alias is valid, so the text has no diagnostic.
[[nodiscard]] inline std::string nested_aliases(std::size_t levels) {
    std::string text;
    std::size_t alias = 0;
    for (std::size_t left = levels; left > 0; ++alias) {
        const std::size_t depth = std::min(left, kNestingLevels);
        text += std::format("type N{:05} = ", alias);
        for (std::size_t level = 1; level < depth; ++level) {
            text += "Option<";
        }
        text += "u8";
        text.append(depth - 1, '>');
        text += '\n';
        left -= depth;
    }
    return text;
}

// The text of one family with `units` units. Every unit has the same number of bytes at every size
// (the numbers are five digits wide), so a linear counter costs the same for each unit at 200 and
// at 20,000 units. The units of the families:
//   - many-small-items: one type alias on its own line (a file of items);
//   - long-statement-list: one let statement, all in one function;
//   - one-very-long-line: one enum case, all on one line (the whole file is that line);
//   - long-binary-chain: one `+ 1` term of one expression (a left-leaning chain);
//   - long-call-arguments: one argument of one call;
//   - long-call-chain: one call of what came before, `const c = f()()()` (each unit a `()`);
//   - long-method-chain: two members and two calls, `const c = a.b().c()` (each unit `.b().c()`);
//   - nesting-under-limit: one level of a nested generic type (`Option<`), in aliases of up to
//     255 levels. The 200-unit size is one alias of 200 levels, a different structure from the
//     2,000 and 20,000 sizes (repeated aliases of 255 levels, and one of the remainder): the
//     baseline of the gate's ratio is that one alias;
//   - error-in-every-item: one alias with a stray `]` after it: one ErrorDecl, one diagnostic;
//   - error-in-every-statement: one let statement with an extra operand (`let x = 1 2`): one
//     ErrorStmt, one diagnostic.
[[nodiscard]] inline std::string generate(Family family, std::size_t units) {
    switch (family) {
        case Family::many_small_items:
            return repeat_each(
                units, [](std::size_t index) { return std::format("type T{:05} = u8\n", index); });
        case Family::long_statement_list:
            return "fn f() {\n" +
                   repeat_each(units,
                               [](std::size_t index) {
                                   return std::format("    let v{:05} = 1\n", index);
                               }) +
                   "}\n";
        case Family::one_very_long_line:
            return "enum E { " +
                   repeat_each(units,
                               [](std::size_t index) { return std::format("c{:05}, ", index); }) +
                   "}\n";
        case Family::long_binary_chain:
            return "const c = 0" +
                   repeat_each(units, [](std::size_t) { return std::string{" + 1"}; }) + "\n";
        case Family::long_call_arguments:
            return "const c = f(0" +
                   repeat_each(units, [](std::size_t) { return std::string{", 1"}; }) + ")\n";
        case Family::long_call_chain:
            return "const c = f" +
                   repeat_each(units, [](std::size_t) { return std::string{"()"}; }) + "\n";
        case Family::long_method_chain:
            return "const c = a" +
                   repeat_each(units, [](std::size_t) { return std::string{".b().c()"}; }) + "\n";
        case Family::nesting_under_limit:
            return nested_aliases(units);
        case Family::error_in_every_item:
            return repeat_each(units, [](std::size_t index) {
                return std::format("type T{:05} = u8 ]\n", index);
            });
        case Family::error_in_every_statement:
            return "fn f() {\n" +
                   repeat_each(units,
                               [](std::size_t index) {
                                   return std::format("    let x{:05} = 1 2\n", index);
                               }) +
                   "}\n";
    }
    std::unreachable();
}

}  // namespace nex_test
