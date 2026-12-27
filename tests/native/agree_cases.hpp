// The calls that native code and the interpreter must agree on. Each expected end, event and place
// is worked out by hand from docs/language/reference.md. Columns count from 1, and the end of a
// range is just past it.
#pragma once

#include "ir/eval.hpp"
#include "native/harness.hpp"

#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::native::cases {

using ir::eval::number;
using ir::eval::Value;

[[nodiscard]] inline Value boolean(bool value) { return {.data = value}; }

// Of scalars alone, so that every run can have the same arguments.
[[nodiscard]] inline Case scalar_case(std::string_view name, std::string_view source,
                                      std::string_view function, std::vector<Value> arguments,
                                      std::string_view end, Events events) {
    return {.name = name,
            .source = source,
            .function = function,
            .arguments = [arguments = std::move(arguments)] { return arguments; },
            .script = {},
            .expected_end = end,
            .expected_events = std::move(events),
            .expected_storage = {}};
}

// The same, of a function that calls no other.
[[nodiscard]] inline Case leaf_case(std::string_view name, std::string_view source,
                                    std::string_view function, std::vector<Value> arguments,
                                    std::string_view end) {
    return scalar_case(name, source, function, std::move(arguments), end,
                       {std::format("called {}", function)});
}

// ----- Arithmetic at the edges of each width -----

// The operators of a type, where each has its expression at the same place whatever the type is:
// a binary one at columns 12 to 17 of its own line, and neg at 12 to 14. compare gives one bit for
// each comparison that holds: == 1, != 2, < 4, <= 8, > 16, >= 32.
[[nodiscard]] inline std::string arithmetic_source(std::string_view type, bool is_signed) {
    std::string source;
    for (const auto& [name, op] :
         {std::pair{"add", '+'}, std::pair{"sub", '-'}, std::pair{"mul", '*'},
          std::pair{"div", '/'}, std::pair{"rem", '%'}}) {
        source += std::format("fn {0}(a: {1}, b: {1}) -> {1} {{\n    return a {2} b\n}}\n", name,
                              type, op);
    }
    if (is_signed) {
        source += std::format("fn neg(a: {0}) -> {0} {{\n    return -a\n}}\n", type);
    }
    return source + std::format("fn compare(a: {0}, b: {0}) -> u8 {{\n"
                                "    var bits: u8 = 0\n"
                                "    if a == b {{ bits += 1 }}\n"
                                "    if a != b {{ bits += 2 }}\n"
                                "    if a < b {{ bits += 4 }}\n"
                                "    if a <= b {{ bits += 8 }}\n"
                                "    if a > b {{ bits += 16 }}\n"
                                "    if a >= b {{ bits += 32 }}\n"
                                "    return bits\n"
                                "}}\n",
                                type);
}

inline constexpr std::string_view kAddOverflows{"trap overflow at main.nex:2:12-2:17"};
inline constexpr std::string_view kSubOverflows{"trap overflow at main.nex:5:12-5:17"};
inline constexpr std::string_view kMulOverflows{"trap overflow at main.nex:8:12-8:17"};
inline constexpr std::string_view kDivOverflows{"trap overflow at main.nex:11:12-11:17"};
inline constexpr std::string_view kDivByZero{"trap zero divisor at main.nex:11:12-11:17"};
inline constexpr std::string_view kRemByZero{"trap zero divisor at main.nex:14:12-14:17"};
inline constexpr std::string_view kNegOverflows{"trap overflow at main.nex:17:12-17:14"};

// A signed type: -least is its least value, most its greatest, and least_plus_one is -most.
struct Signed {
    std::string_view type;
    std::uint64_t least{};
    std::uint64_t most{};
    std::string_view least_text;
    std::string_view least_plus_one_text;
    std::string_view most_text;
};

inline constexpr std::array<Signed, 5> kSigned{{{.type = "i8",
                                                 .least = 128,
                                                 .most = 127,
                                                 .least_text = "-128",
                                                 .least_plus_one_text = "-127",
                                                 .most_text = "127"},
                                                {.type = "i16",
                                                 .least = 32768,
                                                 .most = 32767,
                                                 .least_text = "-32768",
                                                 .least_plus_one_text = "-32767",
                                                 .most_text = "32767"},
                                                {.type = "i32",
                                                 .least = 2147483648,
                                                 .most = 2147483647,
                                                 .least_text = "-2147483648",
                                                 .least_plus_one_text = "-2147483647",
                                                 .most_text = "2147483647"},
                                                {.type = "i64",
                                                 .least = 9223372036854775808U,
                                                 .most = 9223372036854775807,
                                                 .least_text = "-9223372036854775808",
                                                 .least_plus_one_text = "-9223372036854775807",
                                                 .most_text = "9223372036854775807"},
                                                {.type = "isize",
                                                 .least = 9223372036854775808U,
                                                 .most = 9223372036854775807,
                                                 .least_text = "-9223372036854775808",
                                                 .least_plus_one_text = "-9223372036854775807",
                                                 .most_text = "9223372036854775807"}}};

struct Unsigned {
    std::string_view type;
    std::uint64_t most{};
    std::string_view most_text;
    std::string_view most_minus_one_text;
};

inline constexpr std::array<Unsigned, 5> kUnsigned{
    {{.type = "u8", .most = 255, .most_text = "255", .most_minus_one_text = "254"},
     {.type = "u16", .most = 65535, .most_text = "65535", .most_minus_one_text = "65534"},
     {.type = "u32",
      .most = 4294967295,
      .most_text = "4294967295",
      .most_minus_one_text = "4294967294"},
     {.type = "u64",
      .most = 18446744073709551615U,
      .most_text = "18446744073709551615",
      .most_minus_one_text = "18446744073709551614"},
     {.type = "usize",
      .most = 18446744073709551615U,
      .most_text = "18446744073709551615",
      .most_minus_one_text = "18446744073709551614"}}};

[[nodiscard]] inline Value minus(std::uint64_t magnitude) { return number(magnitude, true); }

[[nodiscard]] inline std::vector<Case> signed_cases(const Signed& of, std::string_view source) {
    const Value least = minus(of.least);
    const Value most = number(of.most);
    const auto on = [source](std::string_view function, std::string_view name,
                             std::vector<Value> values, std::string_view end) {
        return leaf_case(name, source, function, std::move(values), end);
    };
    return {on("main.add", "most + 0", {most, number(0)}, of.most_text),
            on("main.add", "most + 1", {most, number(1)}, kAddOverflows),
            on("main.add", "least + -1", {least, minus(1)}, kAddOverflows),
            on("main.add", "least + most", {least, most}, "-1"),
            on("main.sub", "least - 0", {least, number(0)}, of.least_text),
            on("main.sub", "least - 1", {least, number(1)}, kSubOverflows),
            on("main.sub", "most - -1", {most, minus(1)}, kSubOverflows),
            on("main.sub", "0 - least", {number(0), least}, kSubOverflows),
            on("main.sub", "-1 - least", {minus(1), least}, of.most_text),
            on("main.mul", "least * 1", {least, number(1)}, of.least_text),
            on("main.mul", "least * -1", {least, minus(1)}, kMulOverflows),
            on("main.mul", "most * -1", {most, minus(1)}, of.least_plus_one_text),
            on("main.mul", "most * 2", {most, number(2)}, kMulOverflows),
            on("main.mul", "least * 0", {least, number(0)}, "0"),
            on("main.div", "least / -1", {least, minus(1)}, kDivOverflows),
            on("main.div", "least / 1", {least, number(1)}, of.least_text),
            on("main.div", "most / -1", {most, minus(1)}, of.least_plus_one_text),
            on("main.div", "least / 0", {least, number(0)}, kDivByZero),
            on("main.div", "-7 / 2", {minus(7), number(2)}, "-3"),
            on("main.div", "7 / -2", {number(7), minus(2)}, "-3"),
            on("main.rem", "least % -1", {least, minus(1)}, "0"),
            on("main.rem", "least % 0", {least, number(0)}, kRemByZero),
            on("main.rem", "-7 % 2", {minus(7), number(2)}, "-1"),
            on("main.rem", "7 % -2", {number(7), minus(2)}, "1"),
            on("main.neg", "-least", {least}, kNegOverflows),
            on("main.neg", "-(-most)", {minus(of.most)}, of.most_text),
            on("main.neg", "-most", {most}, of.least_plus_one_text),
            on("main.neg", "-0", {number(0)}, "0"),
            on("main.compare", "least with most", {least, most}, "14"),
            on("main.compare", "most with least", {most, least}, "50"),
            on("main.compare", "least with least", {least, least}, "41"),
            on("main.compare", "-1 with 0", {minus(1), number(0)}, "14")};
}

[[nodiscard]] inline std::vector<Case> unsigned_cases(const Unsigned& of, std::string_view source) {
    const Value most = number(of.most);
    const auto on = [source](std::string_view function, std::string_view name,
                             std::vector<Value> values, std::string_view end) {
        return leaf_case(name, source, function, std::move(values), end);
    };
    return {on("main.add", "most + 0", {most, number(0)}, of.most_text),
            on("main.add", "most + 1", {most, number(1)}, kAddOverflows),
            on("main.sub", "0 - 1", {number(0), number(1)}, kSubOverflows),
            on("main.sub", "most - 1", {most, number(1)}, of.most_minus_one_text),
            on("main.sub", "most - most", {most, most}, "0"),
            on("main.mul", "most * 1", {most, number(1)}, of.most_text),
            on("main.mul", "most * 2", {most, number(2)}, kMulOverflows),
            on("main.mul", "most * most", {most, most}, kMulOverflows),
            on("main.div", "most / 1", {most, number(1)}, of.most_text),
            on("main.div", "most / most", {most, most}, "1"),
            on("main.div", "1 / most", {number(1), most}, "0"),
            on("main.div", "most / 0", {most, number(0)}, kDivByZero),
            on("main.rem", "most % 2", {most, number(2)}, "1"),
            on("main.rem", "most % most", {most, most}, "0"),
            on("main.rem", "most % 0", {most, number(0)}, kRemByZero),
            on("main.compare", "0 with most", {number(0), most}, "14"),
            on("main.compare", "most with 0", {most, number(0)}, "50"),
            on("main.compare", "most with most", {most, most}, "41")};
}

// ----- Values, control flow and calls -----

inline constexpr std::string_view kValues{
    "fn from_i8(a: i8) -> i64 { return i64(a) }\n"
    "fn from_u8(a: u8) -> i16 { return i16(a) }\n"
    "fn from_i32(a: i32) -> isize { return isize(a) }\n"
    "fn from_u32(a: u32) -> u64 { return u64(a) }\n"
    "fn least() -> i64 { return -9223372036854775808 }\n"
    "fn most() -> u64 { return 18446744073709551615 }\n"
    "fn differ(a: bool, b: bool) -> bool { return (a || b) && !(a == b) }\n"
    "fn many(a: i8, b: u16, c: bool, d: i64, e: i8, f: u8, g: bool) -> i64 {\n"
    "    if c && !g { return i64(a) + i64(b) + d * 2 + i64(e) * 3 + i64(f) }\n"
    "    return 0\n"
    "}\n"};

// The largest and the least value show whether a narrow one is extended with its sign. many has
// more arguments than go in registers: -1 + 65535 - 10 - 384 + 255.
[[nodiscard]] inline std::vector<Case> value_cases() {
    const auto of = [](std::string_view name, std::string_view function, std::vector<Value> values,
                       std::string_view end) {
        return leaf_case(name, kValues, function, std::move(values), end);
    };
    return {of("i8 to i64", "main.from_i8", {minus(128)}, "-128"),
            of("u8 to i16", "main.from_u8", {number(255)}, "255"),
            of("i32 to isize", "main.from_i32", {minus(2147483648)}, "-2147483648"),
            of("u32 to u64", "main.from_u32", {number(4294967295)}, "4294967295"),
            of("the least i64", "main.least", {}, "-9223372036854775808"),
            of("the largest u64", "main.most", {}, "18446744073709551615"),
            of("no and no", "main.differ", {boolean(false), boolean(false)}, "false"),
            of("no and yes", "main.differ", {boolean(false), boolean(true)}, "true"),
            of("yes and no", "main.differ", {boolean(true), boolean(false)}, "true"),
            of("yes and yes", "main.differ", {boolean(true), boolean(true)}, "false"),
            of("seven arguments", "main.many",
               {minus(1), number(65535), boolean(true), minus(5), minus(128), number(255),
                boolean(false)},
               "65395"),
            of("the last argument", "main.many",
               {minus(1), number(65535), boolean(true), minus(5), minus(128), number(255),
                boolean(true)},
               "0")};
}

inline constexpr std::string_view kCalls{"fn one(n: u8) -> u8 { return n + 1 }\n"
                                         "fn two(n: u8) -> u8 { return one(n) * 2 }\n"
                                         "fn both(n: u8) -> u8 { return two(n) - one(n) }\n"
                                         "fn is_zero(n: u8) -> bool { return n == 0 }\n"
                                         "fn is_big(n: u8) -> bool { return 100 / n < 2 }\n"
                                         "fn either(n: u8) -> bool {\n"
                                         "    return is_zero(n) || is_big(n)\n"
                                         "}\n"
                                         "fn gcd(a: u32, b: u32) -> u32 {\n"
                                         "    if b == 0 { return a }\n"
                                         "    return gcd(b, a % b)\n"
                                         "}\n"
                                         "fn sum(n: u8) -> u8 {\n"
                                         "    var all: u8 = 0\n"
                                         "    for i in 0..n {\n"
                                         "        if is_zero(i % 2) { all += i }\n"
                                         "    }\n"
                                         "    return all\n"
                                         "}\n"
                                         "fn small(n: u8) {\n"
                                         "    assert(n > 1 &&\n"
                                         "           n < 9)\n"
                                         "}\n"};

// The operands of a call run from the left, and a trap ends the run where it happens.
[[nodiscard]] inline std::vector<Case> call_cases() {
    const auto of = [](std::string_view name, std::string_view function, std::vector<Value> values,
                       std::string_view end, Events events) {
        return scalar_case(name, kCalls, function, std::move(values), end, std::move(events));
    };
    return {of("calls from the left", "main.both", {number(4)}, "5",
               {"called main.both", "called main.two", "called main.one", "called main.one"}),
            of("a trap two calls down", "main.both", {number(255)},
               "trap overflow at main.nex:1:30-1:35",
               {"called main.both", "called main.two", "called main.one"}),
            of("a trap after a call", "main.both", {number(127)},
               "trap overflow at main.nex:2:30-2:40",
               {"called main.both", "called main.two", "called main.one"}),
            of("the right side is left out", "main.either", {number(0)}, "true",
               {"called main.either", "called main.is_zero"}),
            of("the right side runs", "main.either", {number(50)}, "false",
               {"called main.either", "called main.is_zero", "called main.is_big"}),
            of("recursion", "main.gcd", {number(48), number(18)}, "6",
               {"called main.gcd", "called main.gcd", "called main.gcd", "called main.gcd"}),
            of("a loop of five passes", "main.sum", {number(5)}, "6",
               {"called main.sum", "called main.is_zero", "called main.is_zero",
                "called main.is_zero", "called main.is_zero", "called main.is_zero"}),
            of("a loop of none", "main.sum", {number(0)}, "0", {"called main.sum"}),
            of("no result", "main.small", {number(5)}, "nothing", {"called main.small"}),
            of("an assert of two lines", "main.small", {number(9)},
               "trap assertion at main.nex:21:5-22:18", {"called main.small"})};
}

}  // namespace nex::native::cases
