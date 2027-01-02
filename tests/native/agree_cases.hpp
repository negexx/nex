// The calls that native code and the interpreter must agree on. Each expected end, event and place
// is worked out by hand from docs/reference.md. Columns count from 1, and the end of a
// range is just past it. The File cases are copied from the expectations of the lowering unit
// tests, which were written by hand too, so they are no second derivation.
#pragma once

#include "drop_block_matrix.hpp"
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "native/harness.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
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
    return {.name = std::string{name},
            .source = std::string{source},
            .function = function,
            .arguments = [arguments = std::move(arguments)] { return arguments; },
            .script = {},
            .expected_end = std::string{end},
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

// ----- Memory: storages of the caller -----

using ir::eval::chosen;
using ir::eval::parts;
using ir::eval::reference_to;
using ir::eval::Storage;
using ir::eval::store;
using ir::eval::text;
using ir::eval::view_of;

[[nodiscard]] inline Value list(const std::vector<std::uint64_t>& of) {
    std::vector<Value> values;
    values.reserve(of.size());
    for (const std::uint64_t each : of) {
        values.push_back(number(each));
    }
    return parts(std::move(values));
}

// A view of elements that nothing else names, and a reference to a value.
[[nodiscard]] inline Value viewed(const std::vector<std::uint64_t>& of) {
    return view_of(store(list(of)));
}

[[nodiscard]] inline Value lent(Value value) { return reference_to(store(std::move(value))); }

// The functions that a run enters, without the module, as events.
[[nodiscard]] inline Events calls(const std::vector<std::string_view>& functions) {
    Events events;
    events.reserve(functions.size());
    for (const std::string_view function : functions) {
        events.push_back(std::format("called main.{}", function));
    }
    return events;
}

// What a case that is not of scalars alone expects besides its end.
struct Leaves {
    std::vector<std::string_view> called;
    Strings storage;
};

[[nodiscard]] inline Case memory_case(std::string_view name, std::string_view source,
                                      std::string_view function, Arguments arguments,
                                      std::string_view end, const Leaves& leaves) {
    return {.name = std::string{name},
            .source = std::string{source},
            .function = function,
            .arguments = std::move(arguments),
            .script = {},
            .expected_end = std::string{end},
            .expected_events = calls(leaves.called),
            .expected_storage = leaves.storage};
}

[[nodiscard]] inline std::vector<Value> none() { return {}; }

// The arguments of a function of one str.
[[nodiscard]] inline Arguments given_text(std::string bytes) {
    return [bytes = std::move(bytes)] { return std::vector{ir::eval::text(bytes)}; };
}

// ----- The payload decoder of tests/conformance/pass -----

// The table of Nex.md: a view of the body, or .missing_length (0) or .truncated (1).
[[nodiscard]] inline std::vector<Case> decoder_cases(std::string_view source) {
    const auto on = [source](std::string_view name, const std::vector<std::uint64_t>& input,
                             std::string_view end, std::string storage) {
        return memory_case(name, source, "main.payload",
                           [input = input] { return std::vector{viewed(input)}; }, end,
                           {.called = {"payload"}, .storage = {std::move(storage)}});
    };
    return {on("no input", {}, "case 1(case 0)", "[]"),
            on("an empty body", {0}, "case 0(view 0 in storage 0 at 1)", "[0]"),
            on("a body and more", {0x03, 0x4E, 0x65, 0x78, 0xFF},
               "case 0(view 3 in storage 0 at 1)", "[3, 78, 101, 120, 255]"),
            on("a body cut short", {0x03, 0x4E, 0x65}, "case 1(case 1)", "[3, 78, 101]")};
}

// The words of a case that are made and not written, which the case only names.
struct FirstByte {
    std::string name;
    std::string end;
    std::string storage;
};

// Each first byte before a body of 100 sevens: up to 100 it gives a view of so many bytes, and any
// other is .truncated.
[[nodiscard]] inline std::vector<FirstByte> first_bytes() {
    std::string sevens;
    for (int at = 0; at < 100; ++at) {
        sevens += ", 7";
    }
    std::vector<FirstByte> all;
    all.reserve(256);
    for (int first = 0; first < 256; ++first) {
        all.push_back({.name = std::format("first byte {}", first),
                       .end = first <= 100 ? std::format("case 0(view {} in storage 0 at 1)", first)
                                           : "case 1(case 1)",
                       .storage = std::format("[{}{}]", first, sevens)});
    }
    return all;
}

[[nodiscard]] inline std::vector<Case> first_byte_cases(std::string_view source,
                                                        std::span<const FirstByte> rows) {
    std::vector<Case> all;
    for (std::uint64_t first = 0; first < rows.size(); ++first) {
        const auto& [name, end, storage] = rows[static_cast<std::size_t>(first)];
        const auto input = [first] {
            std::vector<std::uint64_t> bytes(101, 7);
            bytes.front() = first;
            return std::vector{viewed(bytes)};
        };
        all.push_back(memory_case(name, source, "main.payload", input, end,
                                  {.called = {"payload"}, .storage = {storage}}));
    }
    return all;
}

// Each first byte alone: only 0 has its whole body.
[[nodiscard]] inline std::vector<Case> lone_byte_cases(std::string_view source) {
    std::vector<Case> all;
    all.reserve(256);
    for (std::uint64_t first = 0; first < 256; ++first) {
        all.push_back(
            memory_case(std::format("{} alone", first), source, "main.payload",
                        [first] { return std::vector{viewed({first})}; },
                        first == 0 ? "case 0(view 0 in storage 0 at 1)" : "case 1(case 1)",
                        {.called = {"payload"}, .storage = {std::format("[{}]", first)}}));
    }
    return all;
}

// ----- Structs: results that alias what they are made of -----

inline constexpr std::string_view kStructs{
    "struct Big { x: u64, y: u8, z: u32 }\n"
    "struct Two { a: Big, b: Big }\n"
    "fn turned(v: Big) -> Big { return Big { x: u64(v.z), y: v.y + 1, z: v.z * 2 } }\n"
    "fn twice() -> Big {\n"
    "    var x = Big { z: 3, x: 1, y: 2 }\n"
    "    x = turned(x)\n"
    "    x = turned(x)\n"
    "    return x\n"
    "}\n"
    "fn in_place(edit v: Big) { v = turned(v) }\n"
    "fn exchanged(edit v: Two) {\n"
    "    v = Two { a: Big { x: v.b.x, y: v.b.y, z: v.b.z }, b: Big { x: v.a.x, y: v.a.y, z: v.a.z "
    "} }\n"
    "}\n"
    "fn rotated(edit v: [u16; 3]) { v = [v[1], v[2], v[0]] }\n"
    "fn changed(take v: Two, by: u32) -> Two {\n"
    "    v.a.z += by\n"
    "    v.b = turned(v.a)\n"
    "    return v\n"
    "}\n"
    "fn kept(take v: Two) -> u32 {\n"
    "    let w = changed(take v, 10)\n"
    "    return w.a.z * 1000 + w.b.z\n"
    "}\n"
    "fn many(a: u8, take b: Big, c: u16, take d: Big, edit e: Big, f: View<u8>, g: str) -> Big {\n"
    "    assert(g.len == 3)\n"
    "    e = b\n"
    "    return Big { x: d.x + u64(f[1]), y: a, z: u32(c) }\n"
    "}\n"};

[[nodiscard]] inline Value big(std::uint64_t x, std::uint64_t y, std::uint64_t z) {
    return parts({number(x), number(y), number(z)});
}

[[nodiscard]] inline std::vector<Case> struct_cases() {
    const auto of = [](std::string_view name, std::string_view function, Arguments arguments,
                       std::string_view end, const Leaves& leaves) {
        return memory_case(name, kStructs, function, std::move(arguments), end, leaves);
    };
    const auto two = [] { return parts({big(1, 2, 3), big(4, 5, 6)}); };
    return {
        // (1, 2, 3), (3, 3, 6), (6, 4, 12).
        of("x = f(x)", "main.twice", none, "[6, 4, 12]",
           {.called = {"twice", "turned", "turned"}, .storage = {}}),
        of("x = f(x) through a reference", "main.in_place",
           [] { return std::vector{lent(big(1, 2, 3))}; }, "nothing",
           {.called = {"in_place", "turned"}, .storage = {"[3, 3, 6]"}}),
        of("swapped fields", "main.exchanged", [two] { return std::vector{lent(two())}; },
           "nothing", {.called = {"exchanged"}, .storage = {"[[4, 5, 6], [1, 2, 3]]"}}),
        of("rotated elements", "main.rotated", [] { return std::vector{lent(list({1, 2, 3}))}; },
           "nothing", {.called = {"rotated"}, .storage = {"[2, 3, 1]"}}),
        // The run may not write to the argument, which is the caller's.
        of("a take parameter that is written to", "main.changed",
           [two] { return std::vector{two(), number(7)}; }, "[[1, 2, 10], [10, 3, 20]]",
           {.called = {"changed", "turned"}, .storage = {}}),
        of("a take argument that is passed on", "main.kept", [two] { return std::vector{two()}; },
           "13026", {.called = {"kept", "changed", "turned"}, .storage = {}}),
        of("arguments of every shape", "main.many",
           [] {
               return std::vector{number(9),          big(1, 2, 3),    number(500), big(7, 8, 9),
                                  lent(big(0, 0, 0)), viewed({5, 40}), text("nex")};
           },
           "[47, 9, 500]", {.called = {"many"}, .storage = {"[1, 2, 3]", "[5, 40]"}})};
}

// ----- Arrays, views and their bounds -----

inline constexpr std::string_view kArrays{
    "struct Cell { on: bool, n: u32 }\n"
    "fn spread(a: [u16; 2], x: u16) -> [u16; 6] {\n"
    "    let b = [x, ..a]\n"
    "    return [..b, ..a, x + 1]\n"
    "}\n"
    "fn doubled(edit a: [u16; 2], edit b: [u16; 4]) { b = [..a, ..[a[1], a[0]]] }\n"
    "fn empty(a: [u16; 0], x: u16) -> [u16; 1] { return [..a, x, ..a] }\n"
    "fn at(a: [[Cell; 3]; 2], i: usize, j: usize) -> Cell {\n"
    "    return Cell { on: a[i][j].on, n: a[i][j].n }\n"
    "}\n"
    "fn set(edit a: [[Cell; 3]; 2], i: usize, j: usize) {\n"
    "    a[i][j].n += 100\n"
    "    a[i][j].on = !a[i][j].on\n"
    "}\n"
    "fn index(v: View<u32>, i: usize) -> u32 { return v[i] }\n"
    "fn last(v: View<u32>, n: usize) -> u32 { return v[^n] }\n"
    "fn cut(v: View<u32>, a: usize, b: usize) -> View<u32> { return v[a..b] }\n"
    "fn ends(v: View<u32>, a: usize, b: usize) -> View<u32> { return v[^a..^b] }\n"
    "fn again(v: View<u32>) -> View<u32> {\n"
    "    let rest = v[1..]\n"
    "    return rest[..^1]\n"
    "}\n"
    "fn whole(a: [u32; 4]) -> View<u32> { return a }\n"
    "fn size(v: View<Cell>) -> usize { return v.len }\n"
    "fn add(edit w: ViewMut<u32>, by: u32) {\n"
    "    for i in 0..w.len { w[i] += by }\n"
    "}\n"
    "fn fill(edit a: [u32; 4]) {\n"
    "    add(a, 10)\n"
    "    add(a[2..], 1)\n"
    "    a[0] = a[^1]\n"
    "}\n"
    "fn picked(v: Option<View<u32>>) -> View<u32> {\n"
    "    return match v { .some(all) => all[1..], .none => [8, 9] }\n"
    "}\n"};

inline constexpr std::string_view kIndexTraps{"trap index at main.nex:15:50-15:54"};
inline constexpr std::string_view kLastTraps{"trap index at main.nex:16:49-16:54"};
inline constexpr std::string_view kCutTraps{"trap range at main.nex:17:64-17:71"};
inline constexpr std::string_view kEndsTraps{"trap range at main.nex:18:65-18:74"};

[[nodiscard]] inline Value cell(bool on, std::uint64_t n) {
    return parts({boolean(on), number(n)});
}

[[nodiscard]] inline Value cells() {
    return parts({parts({cell(false, 1), cell(true, 2), cell(false, 3)}),
                  parts({cell(true, 4), cell(false, 5), cell(true, 6)})});
}

[[nodiscard]] inline std::vector<Case> array_cases() {
    const auto of = [](std::string_view name, std::string_view function, Arguments arguments,
                       std::string_view end, Strings storage) {
        return memory_case(name, kArrays, function, std::move(arguments), end,
                           {.called = {function.substr(std::string_view{"main."}.size())},
                            .storage = std::move(storage)});
    };
    return {of("spreads", "main.spread", [] { return std::vector{lent(list({2, 3})), number(1)}; },
               "[1, 2, 3, 2, 3, 2]", {"[2, 3]"}),
            of("a spread of a literal", "main.doubled",
               [] { return std::vector{lent(list({2, 3})), lent(list({0, 0, 0, 0}))}; }, "nothing",
               {"[2, 3]", "[2, 3, 3, 2]"}),
            of("spreads of nothing", "main.empty",
               [] { return std::vector{lent(list({})), number(5)}; }, "[5]", {"[]"}),
            of("an element of an element", "main.at",
               [] { return std::vector{lent(cells()), number(1), number(0)}; }, "[true, 4]",
               {"[[[false, 1], [true, 2], [false, 3]], [[true, 4], [false, 5], [true, 6]]]"}),
            of("the first index is checked first", "main.at",
               [] { return std::vector{lent(cells()), number(2), number(3)}; },
               "trap index at main.nex:9:23-9:27", {}),
            of("the second index", "main.at",
               [] { return std::vector{lent(cells()), number(1), number(3)}; },
               "trap index at main.nex:9:23-9:30", {}),
            of("a write to an element", "main.set",
               [] { return std::vector{lent(cells()), number(0), number(2)}; }, "nothing",
               {"[[[false, 1], [true, 2], [true, 103]], [[true, 4], [false, 5], [true, 6]]]"})};
}

[[nodiscard]] inline std::vector<Case> view_cases() {
    const auto of = [](std::string_view name, std::string_view function,
                       const std::vector<std::uint64_t>& bounds, std::string_view end) {
        const auto arguments = [bounds] {
            std::vector<Value> values{viewed({5, 6, 7})};
            for (const std::uint64_t bound : bounds) {
                values.push_back(number(bound));
            }
            return values;
        };
        const bool traps = end.starts_with("trap");
        return memory_case(name, kArrays, function, arguments, end,
                           {.called = {function.substr(std::string_view{"main."}.size())},
                            .storage = traps ? Strings{} : Strings{"[5, 6, 7]"}});
    };
    constexpr std::uint64_t kMost = 18446744073709551615U;
    return {of("the last element", "main.index", {2}, "7"),
            of("one past the last", "main.index", {3}, kIndexTraps),
            of("the largest index", "main.index", {kMost}, kIndexTraps),
            of("from the end", "main.last", {3}, "5"),
            of("the end itself", "main.last", {0}, kLastTraps),
            of("before the start", "main.last", {4}, kLastTraps),
            of("two elements", "main.cut", {1, 3}, "view 2 in storage 0 at 4"),
            of("nothing at the end", "main.cut", {3, 3}, "view 0 in storage 0 at 12"),
            of("bounds in the wrong order", "main.cut", {2, 1}, kCutTraps),
            of("past the end", "main.cut", {1, 4}, kCutTraps),
            of("the largest bound", "main.cut", {0, kMost}, kCutTraps),
            of("both from the end", "main.ends", {3, 1}, "view 2 in storage 0 at 0"),
            of("from the end in the wrong order", "main.ends", {1, 2}, kEndsTraps),
            of("a lower bound before the start", "main.ends", {4, 0}, kEndsTraps),
            of("a part of a part", "main.again", {}, "view 1 in storage 0 at 4")};
}

[[nodiscard]] inline std::vector<Case> more_view_cases() {
    return {memory_case("a view of an array", kArrays, "main.whole",
                        [] { return std::vector{lent(list({1, 2, 3, 4}))}; },
                        "view 4 in storage 0 at 0",
                        {.called = {"whole"}, .storage = {"[1, 2, 3, 4]"}}),
            memory_case(
                "a view of structs", kArrays, "main.size",
                [] { return std::vector{view_of(store(parts({cell(true, 1), cell(false, 2)})))}; },
                "2", {.called = {"size"}, .storage = {"[[true, 1], [false, 2]]"}}),
            // (11, 12, 13, 14), then the last two one more, then the last one first.
            memory_case("writes through exclusive views", kArrays, "main.fill",
                        [] { return std::vector{lent(list({1, 2, 3, 4}))}; }, "nothing",
                        {.called = {"fill", "add", "add"}, .storage = {"[15, 12, 14, 15]"}}),
            memory_case(
                "a view in an Option", kArrays, "main.picked",
                [] { return std::vector{lent(chosen(0, {viewed({2, 3})}))}; },
                "view 1 in storage 1 at 4",
                {.called = {"picked"}, .storage = {"case 0(view 2 in storage 1 at 0)", "[2, 3]"}}),
            memory_case("static data instead of it", kArrays, "main.picked",
                        [] { return std::vector{lent(chosen(1))}; }, "view [8, 9]",
                        {.called = {"picked"}, .storage = {"case 1"}})};
}

// ----- Enums, Option, Result and get -----

inline constexpr std::string_view kEnums{
    "enum E { bad(u8), worse }\n"
    "enum Shape { none, square(u8), rect(u8, u64), named(E, bool) }\n"
    "fn size(s: Shape) -> u64 {\n"
    "    return match s {\n"
    "        .rect(a, b) => u64(a) * 100 + b\n"
    "        .square(a) => u64(a)\n"
    "        .named(.bad(n), _) => u64(n) + 1000\n"
    "        .named(_, _) => 3\n"
    "        .none => 0\n"
    "    }\n"
    "}\n"
    "fn flag(s: Shape) -> bool { return match s { .named(_, on) => on, _ => false } }\n"
    "fn grown(take s: Shape) -> Shape {\n"
    "    return match s {\n"
    "        .none => .square(1)\n"
    "        .square(a) => .rect(a, 300)\n"
    "        .rect(a, b) => .named(.bad(a), b > 200)\n"
    "        .named(_, _) => .none\n"
    "    }\n"
    "}\n"
    "fn grow(edit s: Shape) { s = grown(match s {\n"
    "    .none => .none\n"
    "    .square(a) => .square(a + 1)\n"
    "    .rect(a, b) => .rect(a + 1, b)\n"
    "    .named(_, _) => .none\n"
    "}) }\n"
    "fn nested(r: Result<Option<u32>, E>) -> u32 {\n"
    "    return match r {\n"
    "        .ok(.some(x)) => x\n"
    "        .ok(.none) => 1\n"
    "        .err(.bad(n)) => u32(n) + 2\n"
    "        .err(_) => 4\n"
    "    }\n"
    "}\n"
    "fn half(n: u8) -> Option<u8> throws(E) {\n"
    "    if n > 100 { throw .worse }\n"
    "    if n % 2 == 1 { throw .bad(n) }\n"
    "    if n == 0 { return .none }\n"
    "    return .some(n / 2)\n"
    "}\n"
    "fn wrapped(n: u8) -> Result<Option<u8>, E> throws(E) {\n"
    "    let first = half(n)?\n"
    "    return half(match first { .some(x) => x, .none => 7 })\n"
    "}\n"
    "fn fallback(n: u8) -> Option<u8> { return half(n) catch .some(77) }\n"
    "fn check(n: u8) throws(E) { _ = half(n)? }\n"
    "fn get(v: View<u16>, i: usize) -> Option<u16> { return v.get(i) }\n"
    "fn get_in(v: View<Option<u16>>, i: usize) -> Option<Option<u16>> throws(E) {\n"
    "    return v.get(i)\n"
    "}\n"
    "fn word(v: View<str>, i: usize) -> Option<str> { return v.get(i) }\n"};

[[nodiscard]] inline std::vector<Case> enum_cases() {
    const auto of = [](std::string_view name, std::string_view function,
                       const std::function<Value()>& argument, std::string_view end,
                       const Leaves& leaves) {
        return memory_case(
            name, kEnums, function, [argument] { return std::vector{argument()}; }, end, leaves);
    };
    const auto shape = [](std::uint32_t of_case, const std::vector<Value>& payloads) {
        return [of_case, payloads = payloads] { return lent(chosen(of_case, payloads)); };
    };
    const auto taken = [](std::uint32_t of_case, const std::vector<Value>& payloads) {
        return [of_case, payloads = payloads] { return chosen(of_case, payloads); };
    };
    const Value bad = chosen(0, {number(5)});
    return {of("a case without payloads", "main.size", shape(0, {}), "0",
               {.called = {"size"}, .storage = {"case 0"}}),
            of("one payload", "main.size", shape(1, {number(255)}), "255",
               {.called = {"size"}, .storage = {"case 1(255)"}}),
            of("two payloads of two widths", "main.size", shape(2, {number(2), number(5)}), "205",
               {.called = {"size"}, .storage = {"case 2(2, 5)"}}),
            of("a case in a case", "main.size", shape(3, {bad, boolean(true)}), "1005",
               {.called = {"size"}, .storage = {"case 3(case 0(5), true)"}}),
            of("the arm after it", "main.size", shape(3, {chosen(1), boolean(false)}), "3",
               {.called = {"size"}, .storage = {"case 3(case 1, false)"}}),
            of("the second payload", "main.flag", shape(3, {chosen(1), boolean(true)}), "true",
               {.called = {"flag"}, .storage = {"case 3(case 1, true)"}}),
            of("a case made of another", "main.grown", taken(1, {number(9)}), "case 2(9, 300)",
               {.called = {"grown"}, .storage = {}}),
            of("a payload that moves", "main.grown", taken(2, {number(8), number(201)}),
               "case 3(case 0(8), true)", {.called = {"grown"}, .storage = {}}),
            of("e = f(e)", "main.grow", shape(1, {number(9)}), "nothing",
               {.called = {"grow", "grown"}, .storage = {"case 2(10, 300)"}}),
            of("e = f(e) of the larger case", "main.grow", shape(2, {number(9), number(200)}),
               "nothing", {.called = {"grow", "grown"}, .storage = {"case 3(case 0(10), false)"}}),
            of("ok some", "main.nested", shape(0, {chosen(0, {number(70000)})}), "70000",
               {.called = {"nested"}, .storage = {"case 0(case 0(70000))"}}),
            of("ok none", "main.nested", shape(0, {chosen(1)}), "1",
               {.called = {"nested"}, .storage = {"case 0(case 1)"}}),
            of("err with a payload", "main.nested", shape(1, {bad}), "7",
               {.called = {"nested"}, .storage = {"case 1(case 0(5))"}}),
            of("err without one", "main.nested", shape(1, {chosen(1)}), "4",
               {.called = {"nested"}, .storage = {"case 1(case 1)"}})};
}

[[nodiscard]] inline std::vector<Case> result_cases() {
    const auto of = [](std::string_view name, std::string_view function, std::uint64_t argument,
                       std::string_view end, const std::vector<std::string_view>& called) {
        return memory_case(name, kEnums, function,
                           [argument] { return std::vector{number(argument)}; }, end,
                           {.called = called, .storage = {}});
    };
    return {
        of("a Result of an Option", "main.half", 10, "case 0(case 0(5))", {"half"}),
        of("a Result of none", "main.half", 0, "case 0(case 1)", {"half"}),
        of("an error with a payload", "main.half", 9, "case 1(case 0(9))", {"half"}),
        of("an error without one", "main.half", 101, "case 1(case 1)", {"half"}),
        of("a Result of a Result", "main.wrapped", 12, "case 0(case 0(case 0(3)))",
           {"wrapped", "half", "half"}),
        of("the inner error", "main.wrapped", 0, "case 0(case 1(case 0(7)))",
           {"wrapped", "half", "half"}),
        of("the outer error", "main.wrapped", 9, "case 1(case 0(9))", {"wrapped", "half"}),
        of("no fallback", "main.fallback", 8, "case 0(4)", {"fallback", "half"}),
        of("a fallback", "main.fallback", 7, "case 0(77)", {"fallback", "half"}),
        of("a success of nothing", "main.check", 2, "case 0", {"check", "half"}),
        of("an error instead of nothing", "main.check", 3, "case 1(case 0(3))", {"check", "half"})};
}

[[nodiscard]] inline std::vector<Case> get_cases() {
    const auto of = [](std::string_view name, std::string_view function,
                       const std::function<Value()>& view, std::uint64_t index,
                       std::string_view end, std::string storage) {
        return memory_case(name, kEnums, function,
                           [view, index] { return std::vector{view(), number(index)}; }, end,
                           {.called = {function.substr(std::string_view{"main."}.size())},
                            .storage = {std::move(storage)}});
    };
    const auto three = [] { return viewed({10, 20, 30}); };
    const auto options = [] { return view_of(store(parts({chosen(1), chosen(0, {number(4)})}))); };
    const auto words = [] { return view_of(store(parts({text("a"), text("bc")}))); };
    constexpr std::uint64_t kMost = 18446744073709551615U;
    return {of("the first", "main.get", three, 0, "case 0(10)", "[10, 20, 30]"),
            of("the last", "main.get", three, 2, "case 0(30)", "[10, 20, 30]"),
            of("one past the last", "main.get", three, 3, "case 1", "[10, 20, 30]"),
            of("the largest index", "main.get", three, kMost, "case 1", "[10, 20, 30]"),
            of("an Option", "main.get_in", options, 1, "case 0(case 0(case 0(4)))",
               "[case 1, case 0(4)]"),
            of("no Option", "main.get_in", options, 2, "case 0(case 1)", "[case 1, case 0(4)]"),
            of("a str", "main.word", words, 1, R"(case 0("bc" in text 1 at 0))",
               R"(["a" in text 0 at 0, "bc" in text 1 at 0])")};
}

// ----- str -----

// Characters of 1, 2, 3, 4 and 1 bytes, which start at 0, 1, 3, 6 and 10 of the 11 bytes.
inline constexpr std::string_view kWide{"a\xC3\xA9\xE2\x82\xAC\xF0\x9D\x84\x9E"
                                        "b"};
inline constexpr std::array<std::size_t, 6> kWideBoundaries{0, 1, 3, 6, 10, 11};

inline constexpr std::string_view kTexts{
    "const word = \"n\xC3\xA9\"\n"
    "fn cut(s: str, a: usize, b: usize) -> str { return s[a..b] }\n"
    "fn less(s: str, n: usize) -> str { return s[..^n] }\n"
    "fn inner(s: str, n: usize) -> str { return s[1..][n..] }\n"
    "fn size(s: str) -> usize { return s.len }\n"
    "fn of_word(n: usize) -> str { return word[n..] }\n"
    "fn literal() -> str { return \"a\\\"\\n\" }\n"
    "fn nothing() -> str { return \"\" }\n"};

struct CutEnd {
    std::string name;
    std::string end;
};

// Every range of kWide with bounds up to 12, one past the length, which the first check stops.
[[nodiscard]] inline std::vector<CutEnd> cut_ends() {
    const auto is_boundary = [](std::size_t at) {
        return std::ranges::contains(kWideBoundaries, at);
    };
    std::vector<CutEnd> all;
    for (std::size_t from = 0; from <= 12; ++from) {
        for (std::size_t to = 0; to <= 12; ++to) {
            const bool fits = from <= to && is_boundary(from) && is_boundary(to);
            all.push_back({.name = std::format("{}..{}", from, to),
                           .end = fits ? std::format("\"{}\" in text 0 at {}",
                                                     kWide.substr(from, to - from), from)
                                       : "trap range at main.nex:2:52-2:59"});
        }
    }
    return all;
}

[[nodiscard]] inline std::vector<Case> cut_cases(std::span<const CutEnd> rows) {
    std::vector<Case> all;
    for (std::uint64_t at = 0; at < rows.size(); ++at) {
        const auto arguments = [at] {
            return std::vector{text(std::string{kWide}), number(at / 13), number(at % 13)};
        };
        const auto& [name, end] = rows[static_cast<std::size_t>(at)];
        all.push_back(memory_case(name, kTexts, "main.cut", arguments, end,
                                  {.called = {"cut"}, .storage = {}}));
    }
    return all;
}

[[nodiscard]] inline std::vector<Case> text_cases() {
    const auto of = [](std::string_view name, std::string_view function, Arguments arguments,
                       std::string_view end) {
        return memory_case(
            name, kTexts, function, std::move(arguments), end,
            {.called = {function.substr(std::string_view{"main."}.size())}, .storage = {}});
    };
    const auto wide = [](std::uint64_t bound) -> Arguments {
        return [bound] { return std::vector{text(std::string{kWide}), number(bound)}; };
    };
    const auto one = [](std::uint64_t bound) -> Arguments {
        return [bound] { return std::vector{number(bound)}; };
    };
    return {
        of("from the end", "main.less", wide(8), "\"a\xC3\xA9\" in text 0 at 0"),
        of("from the end in a character", "main.less", wide(9), "trap range at main.nex:3:43-3:50"),
        of("further than the start", "main.less", wide(12), "trap range at main.nex:3:43-3:50"),
        // The offset counts from the start of the slice, not of the text that it was cut from.
        of("a part of a part", "main.inner", wide(2),
           "\"\xE2\x82\xAC\xF0\x9D\x84\x9E"
           "b\" in text 0 at 3"),
        of("a part of a part in a character", "main.inner", wide(3),
           "trap range at main.nex:4:44-4:55"),
        of(
            "bytes and not characters", "main.size",
            [] { return std::vector{text(std::string{kWide})}; }, "11"),
        of(
            "of nothing", "main.size", [] { return std::vector{text("")}; }, "0"),
        of("a part of a constant", "main.of_word", one(1), "\"\xC3\xA9\""),
        of("a constant in a character", "main.of_word", one(2), "trap range at main.nex:6:38-6:47"),
        of("the end of a constant", "main.of_word", one(3), "\"\""),
        of("a literal", "main.literal", none, "\"a\"\n\""),
        of("an empty literal", "main.nothing", none, "\"\"")};
}

// ----- Constants -----

inline constexpr std::string_view kConstants{
    "enum Kind { plain, sized(u8, u32), pair([u16; 2]) }\n"
    "struct Row { id: u8, kind: Kind, cells: [i16; 2], on: bool, wide: i64 }\n"
    "const part: [i16; 2] = [-2, 300]\n"
    "const first = Row { id: 1, kind: .sized(9, 70000), cells: part, on: true, "
    "wide: -5 }\n"
    "const rows: [Row; 2] = [first, Row { id: 2, kind: .pair([500, 6]), cells: [1, 2], "
    "on: false, wide: 7 }]\n"
    "const long: [i16; 7] = [..part, 5, ..part, ..part]\n"
    "const maybe: Option<Row> = .some(first)\n"
    "const nothing: Option<Row> = .none\n"
    "const maybe_word: Option<str> = .some(\"n\xC3\xA9\")\n"
    "const good: Result<[i16; 2], Kind> = .ok([4, 5])\n"
    "fn all() -> View<Row> { return rows }\n"
    "fn tail() -> View<i16> { return long[3..] }\n"
    "fn copied() -> [i16; 7] { return long }\n"
    "fn changed() -> i16 {\n"
    "    var a = long\n"
    "    a[0] = 100\n"
    "    return a[0] + long[0]\n"
    "}\n"
    "fn at(i: usize) -> i16 { return long[i] }\n"
    "fn cells(i: usize) -> View<i16> { return rows[i].cells }\n"
    "fn some() -> Option<Row> { return maybe }\n"
    "fn none() -> Option<Row> { return nothing }\n"
    "fn opened() -> [i16; 2] throws(Kind) { return good? }\n"
    "fn fixed() -> View<i8> { return [7, -(8)] }\n"
    "fn empty() -> View<u8> { return [] }\n"
    "fn words() -> View<str> { return [\"a\", \"b\\t\", \"a\"] }\n"
    "fn size() -> usize { return long.len + empty().len }\n"
    "fn word() -> Option<str> { return maybe_word }\n"};

inline constexpr std::string_view kRows{"view [[1, case 1(9, 70000), [-2, 300], true, -5], "
                                        "[2, case 2([500, 6]), [1, 2], false, 7]]"};

[[nodiscard]] inline std::vector<Case> constant_cases() {
    const auto of = [](std::string_view name, std::string_view function, std::vector<Value> values,
                       std::string_view end) {
        return leaf_case(name, kConstants, function, std::move(values), end);
    };
    constexpr std::string_view kRow{"case 0([1, case 1(9, 70000), [-2, 300], true, -5])"};
    return {of("a view of all rows", "main.all", {}, kRows),
            of("a part of an array", "main.tail", {}, "view [-2, 300, -2, 300]"),
            of("a copy of an array", "main.copied", {}, "[-2, 300, 5, -2, 300, -2, 300]"),
            of("a copy that is changed", "main.changed", {}, "98"),
            of("an element", "main.at", {number(2)}, "5"),
            of("no element", "main.at", {number(7)}, "trap index at main.nex:19:33-19:40"),
            of("a view into a struct", "main.cells", {number(1)}, "view [1, 2]"),
            of("some", "main.some", {}, kRow),
            of("none", "main.none", {}, "case 1"),
            of("ok", "main.opened", {}, "case 0([4, 5])"),
            of("static data", "main.fixed", {}, "view [7, -8]"),
            of("no static data", "main.empty", {}, "view []"),
            of("static texts", "main.words", {}, "view [\"a\", \"b\t\", \"a\"]"),
            of("a text in a case", "main.word", {}, "case 0(\"n\xC3\xA9\")"),
            scalar_case("lengths", kConstants, "main.size", {}, "7",
                        {"called main.size", "called main.empty"})};
}

// ----- What takes no space, and tags of more than a byte -----

inline constexpr std::string_view kNothing{
    "struct Empty { }\n"
    "struct Holder { a: u8, gap: Empty, none: [u64; 0], b: u8 }\n"
    "enum Only { it(Empty) }\n"
    "fn made(a: u8) -> Holder {\n"
    "    return Holder { a: a, gap: Empty { }, none: [], b: a + 1 }\n"
    "}\n"
    "fn passed(take h: Holder, take e: Empty, b: u8) -> u8 { return h.b * 10 + b }\n"
    "fn wrapped(take e: Empty) -> Only { return .it(e) }\n"
    "fn empty() -> Empty { return Empty { } }\n"
    "fn run(edit h: Holder) -> u8 {\n"
    "    h = made(h.b)\n"
    "    return passed(made(4), empty(), h.b)\n"
    "}\n"};

[[nodiscard]] inline std::vector<Case> nothing_cases() {
    const auto nothing = [] { return parts({}); };
    return {
        memory_case("a struct of nothing", kNothing, "main.empty", none, "[]",
                    {.called = {"empty"}, .storage = {}}),
        memory_case("a payload of nothing", kNothing, "main.wrapped",
                    [nothing] { return std::vector{nothing()}; }, "case 0([])",
                    {.called = {"wrapped"}, .storage = {}}),
        memory_case(
            "between other parts", kNothing, "main.run",
            [nothing] {
                return std::vector{lent(parts({number(1), nothing(), nothing(), number(2)}))};
            },
            "53",
            {.called = {"run", "made", "made", "empty", "passed"}, .storage = {"[2, [], [], 3]"}})};
}

// An enum of 300 cases, of which the last has a payload.
[[nodiscard]] inline std::string many_source() {
    std::string source{"enum Many {"};
    for (int at = 0; at < 299; ++at) {
        source += std::format(" c{},", at);
    }
    return source + " last(u8) }\n"
                    "fn next(m: Many) -> Many {\n"
                    "    return match m { .c0 => .c256, .c256 => .last(3), .last(n) => .last(n + "
                    "1), _ => .c0 }\n"
                    "}\n";
}

// c0 and c256 differ in the second byte of the tag alone.
[[nodiscard]] inline std::vector<Case> many_cases(std::string_view source) {
    const auto of = [source](std::string_view name, const Value& value, std::string_view end,
                             std::string storage) {
        return memory_case(name, source, "main.next", [value] { return std::vector{lent(value)}; },
                           end, {.called = {"next"}, .storage = {std::move(storage)}});
    };
    return {of("the first case", chosen(0), "case 256", "case 0"),
            of("a tag of two bytes", chosen(256), "case 299(3)", "case 256"),
            of("a payload after it", chosen(299, {number(8)}), "case 299(9)", "case 299(8)"),
            of("the lower byte of another", chosen(1), "case 0", "case 1")};
}

// ----- File: opens, closes and the order of cleanup -----

using ir::eval::file;

// The helpers of tests/unit/lower_cleanup_test.cpp. A program starts at line 12.
inline constexpr std::string_view kFileHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Two { x: File, y: File }\n"
    "enum Fault { lost(File), other }\n"
    "fn open(name: str) -> File throws(IoError) { return File.open(name)? }\n"
    "fn lose(take file: File) -> File throws(Fault) { throw .lost(file) }\n"
    "fn ready(file: File) -> bool => true\n"
    "fn touch(file: File) { }\n"
    "fn look(x: File, y: File) { }\n"
    "fn keep(take file: File) { }\n"
    "fn pass(take file: File) -> File => file\n"
    "fn pick(x: File, take y: File) -> File => y\n"};

// The events of a run of main.f, from words: "+3 x" for a call of open that opens x as file 3, "-"
// for one that fails, "~3 x" for a cleanup, "opened ...", "closed ...", "allocated ..." and
// "released ..." as they are, and any other is the function that is called.
[[nodiscard]] inline Events steps(const std::vector<std::string_view>& words) {
    Events events{"called main.f"};
    for (const std::string_view word : words) {
        if (word.starts_with('+') || word == "-") {
            events.emplace_back("called main.open");
        }
        if (word.starts_with('+')) {
            events.push_back(std::format("opened {}", word.substr(1)));
        } else if (word.starts_with('~')) {
            events.push_back(std::format("cleaned {}", word.substr(1)));
        } else if (word.starts_with("opened ") || word.starts_with("closed ") ||
                   word.starts_with("allocated ") || word.starts_with("released ")) {
            events.emplace_back(word);
        } else if (word != "-") {
            events.push_back(std::format("called main.{}", word));
        }
    }
    return events;
}

// One run of main.f. The Files of the arguments have the first numbers, and an open takes the next.
struct FileRun {
    std::string name;
    Arguments arguments;
    ir::eval::Script script;
    Events events;
    std::string_view end;
    Strings storage;
};

// The program is what follows the helpers.
struct FileProgram {
    std::string program;
    std::vector<FileRun> runs;
};

[[nodiscard]] inline FileRun file_run(std::string_view name, Arguments arguments,
                                      const std::vector<std::string_view>& words,
                                      std::string_view end, Strings storage = {}) {
    return {.name = std::string{name},
            .arguments = std::move(arguments),
            .script = {},
            .events = steps(words),
            .end = end,
            .storage = std::move(storage)};
}

// The same run where the opens of these numbers fail, and where the first close does.
[[nodiscard]] inline FileRun failing_opens(std::vector<std::uint32_t> opens, FileRun run) {
    run.script.failing_opens = std::move(opens);
    return run;
}

[[nodiscard]] inline FileRun failing_close(FileRun run) {
    run.script.failing_closes = {0};
    return run;
}

[[nodiscard]] inline std::string source_of(const FileProgram& of) {
    return std::format("{}{}", kFileHelpers, of.program);
}

[[nodiscard]] inline std::vector<Case> file_cases(std::string_view source,
                                                  std::span<const FileRun> runs) {
    std::vector<Case> all;
    all.reserve(runs.size());
    for (const FileRun& run : runs) {
        all.push_back({.name = run.name,
                       .source = std::string{source},
                       .function = "main.f",
                       .arguments = run.arguments,
                       .script = run.script,
                       .expected_end = std::string{run.end},
                       .expected_events = run.events,
                       .expected_storage = run.storage});
    }
    return all;
}

[[nodiscard]] inline std::vector<Case> file_cases(const std::vector<FileProgram>& programs) {
    std::vector<Case> all;
    for (const FileProgram& of : programs) {
        all.append_range(file_cases(source_of(of), of.runs));
    }
    return all;
}

// Arguments that no run changes.
[[nodiscard]] inline Arguments given(std::vector<Value> values) {
    return [values = std::move(values)] { return values; };
}

[[nodiscard]] inline Value success(Value value) { return chosen(0, {std::move(value)}); }

[[nodiscard]] inline Value io_error() { return chosen(1, {chosen(0)}); }

inline constexpr std::string_view kDone{"case 0"};
inline constexpr std::string_view kIoError{"case 1(case 0)"};

// Of LowerCleanup, Bindings and parameters.
[[nodiscard]] inline std::vector<FileProgram> binding_programs() {
    const Arguments three = [] {
        return std::vector{file(0, "p"), lent(file(1, "other")), file(2, "q")};
    };
    const Arguments pair = [] { return std::vector{parts({file(0, "a")}), parts({file(1, "b")})}; };
    const auto how = [](const Value& option) -> Arguments {
        return [option] { return std::vector{lent(option), file(0, "a"), file(1, "b")}; };
    };
    const auto count = [](std::uint64_t n) { return given({number(n), file(0, "p")}); };
    return {
        {.program = "fn f(take p: File, other: File, take q: File) throws(IoError) {\n"
                    "    let x = open(\"x\")?\n"
                    "    let y = open(\"y\")?\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("bindings, then parameters", three,
                           {"+3 x", "+4 y", "touch", "~4 y", "~3 x", "~2 q", "~0 p"}, kDone,
                           {"file 1 other"}),
                  failing_opens({1}, file_run("the second open fails", three,
                                              {"+3 x", "-", "~3 x", "~2 q", "~0 p"}, kIoError,
                                              {"file 1 other"})),
                  failing_opens({0}, file_run("the first open fails", three, {"-", "~2 q", "~0 p"},
                                              kIoError, {"file 1 other"}))}},
        {.program = "fn f(take p: File, take q: File) {\n"
                    "    let x = p\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("a parameter that moved to a binding",
                           given({file(0, "p"), file(1, "q")}), {"touch", "~0 p", "~1 q"},
                           "nothing")}},
        {.program = "enum E { bad }\n"
                    "fn f(how: u8, take p: File) throws(E) {\n"
                    "    let x = open(\"x\") catch { throw .bad }\n"
                    "    if how < 2 {\n"
                    "        let y = open(\"y\") catch { throw .bad }\n"
                    "        if how == 0 { return }\n"
                    "        let z = open(\"z\") catch { throw .bad }\n"
                    "        throw .bad\n"
                    "    }\n"
                    "    let w = open(\"w\") catch { throw .bad }\n"
                    "}\n",
         .runs = {file_run("a return from an inner scope", count(0),
                           {"+1 x", "+2 y", "~2 y", "~1 x", "~0 p"}, kDone),
                  file_run("a throw from an inner scope", count(1),
                           {"+1 x", "+2 y", "+3 z", "~3 z", "~2 y", "~1 x", "~0 p"},
                           "case 1(case 0)"),
                  file_run("the end of the function", count(2),
                           {"+1 x", "+2 w", "~2 w", "~1 x", "~0 p"}, kDone)}},
        {.program = "fn f(n: usize) throws(IoError) {\n"
                    "    let x = open(\"x\")?\n"
                    "    for _ in 0..n {\n"
                    "        let y = open(\"y\")?\n"
                    "        touch(y)\n"
                    "    }\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run(
                      "a block in a loop", given({number(2)}),
                      {"+0 x", "+1 y", "touch", "~1 y", "+2 y", "touch", "~2 y", "touch", "~0 x"},
                      kDone),
                  failing_opens({2}, file_run("the second pass fails", given({number(2)}),
                                              {"+0 x", "+1 y", "touch", "~1 y", "-", "~0 x"},
                                              kIoError))}},
        {.program = "struct S {\n"
                    "    file: File\n"
                    "    fn peek() { }\n"
                    "    edit fn change() { }\n"
                    "    take fn end(take other: S) { }\n"
                    "}\n"
                    "fn f(take a: S, take b: S) {\n"
                    "    var c = a\n"
                    "    c.peek()\n"
                    "    c.change()\n"
                    "    c.end(take b)\n"
                    "    touch(open(\"last\") catch { return })\n"
                    "}\n",
         .runs = {file_run(
             "a receiver of each mode", pair,
             {"S.peek", "S.change", "S.end", "~1 b", "~0 a", "+2 last", "touch", "~2 last"},
             "nothing")}},
        {.program = "fn f(how: Option<u8>, take a: File, take b: File) -> File {\n"
                    "    return match how { .some(_) => a, .none => b }\n"
                    "}\n",
         .runs = {file_run("the first is returned", how(chosen(0, {number(1)})), {"~1 b"},
                           "file 0 a", {"case 0(1)"}),
                  file_run("the second is returned", how(chosen(1)), {"~0 a"}, "file 1 b",
                           {"case 1"})}}};
}

// Of LowerCleanup, Moves.
[[nodiscard]] inline std::vector<FileProgram> move_programs() {
    const auto two = [](bool flag) { return given({boolean(flag), file(0, "p"), file(1, "q")}); };
    const auto passes = [](std::uint64_t n, std::uint64_t leave) {
        return given({number(n), number(leave)});
    };
    const auto result = [](bool flag, const Value& r) {
        return given({boolean(flag), r, file(1, "p")});
    };
    const Value opened = success(file(0, "r"));
    return {
        {.program = "fn f(flag: bool, take p: File, take q: File) {\n"
                    "    if flag { keep(take p) }\n"
                    "    touch(q)\n"
                    "}\n",
         .runs = {file_run("moved on this branch", two(true), {"keep", "~0 p", "touch", "~1 q"},
                           "nothing"),
                  file_run("moved on the other", two(false), {"touch", "~1 q", "~0 p"},
                           "nothing")}},
        {.program = "fn f(n: usize) throws(IoError) {\n"
                    "    for i in 0..n {\n"
                    "        let x = open(\"x\")?\n"
                    "        if i % 2 == 0 { keep(take x) }\n"
                    "        touch(open(\"t\")?)\n"
                    "    }\n"
                    "}\n",
         .runs = {file_run("a flag starts anew in each pass", given({number(3)}),
                           {"+0 x", "keep", "~0 x", "+1 t", "touch", "~1 t", "+2 x", "+3 t",
                            "touch", "~3 t", "~2 x", "+4 x", "keep", "~4 x", "+5 t", "touch",
                            "~5 t"},
                           kDone),
                  failing_opens({1}, file_run("an exit where x is moved", given({number(3)}),
                                              {"+0 x", "keep", "~0 x", "-"}, kIoError)),
                  failing_opens({3}, file_run("an exit where x is held", given({number(3)}),
                                              {"+0 x", "keep", "~0 x", "+1 t", "touch", "~1 t",
                                               "+2 x", "-", "~2 x"},
                                              kIoError))}},
        {.program = "fn f(n: usize, leave: usize) throws(IoError) {\n"
                    "    var x = open(\"x\")?\n"
                    "    for i in 0..n {\n"
                    "        if i == leave { return }\n"
                    "        x = open(\"y\")?\n"
                    "        if i % 2 == 1 { keep(take x) }\n"
                    "    }\n"
                    "}\n",
         .runs = {file_run("left in the first pass", passes(3, 0), {"+0 x", "~0 x"}, kDone),
                  file_run("left in the second pass", passes(3, 1),
                           {"+0 x", "+1 y", "~0 x", "~1 y"}, kDone),
                  file_run("left where x is moved", passes(3, 2),
                           {"+0 x", "+1 y", "~0 x", "+2 y", "~1 y", "keep", "~2 y"}, kDone),
                  file_run("a store to a moved x", passes(3, 9),
                           {"+0 x", "+1 y", "~0 x", "+2 y", "~1 y", "keep", "~2 y", "+3 y", "~3 y"},
                           kDone)}},
        {.program = "fn f(flag: bool, take r: Result<File, IoError>, take p: File)"
                    " throws(IoError) {\n"
                    "    if flag {\n"
                    "        let x = r?\n"
                    "        touch(x)\n"
                    "    } else {\n"
                    "        _ = r\n"
                    "    }\n"
                    "    touch(p)\n"
                    "}\n",
         .runs = {file_run("? moves its operand", result(true, opened),
                           {"touch", "~0 r", "touch", "~1 p"}, kDone),
                  file_run("a discard moves its operand", result(false, opened),
                           {"~0 r", "touch", "~1 p"}, kDone),
                  file_run("? passes an error on", result(true, io_error()), {"~1 p"}, kIoError)}},
        {.program = "fn f(take r: Result<File, IoError>, take p: File) {\n"
                    "    let x = r catch p\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("catch moves its operand", given({opened, file(1, "p")}),
                           {"touch", "~0 r", "~1 p"}, "nothing"),
                  file_run("catch moves its handler", given({io_error(), file(1, "p")}),
                           {"touch", "~1 p"}, "nothing")}},
        {.program = "fn f(take p: File, take q: File) throws(IoError) {\n"
                    "    p.close()?\n"
                    "    touch(q)\n"
                    "}\n",
         .runs = {file_run("a close", given({file(0, "p"), file(1, "q")}),
                           {"closed 0 p", "touch", "~1 q"}, kDone),
                  failing_close(file_run("a close that fails consumes too",
                                         given({file(0, "p"), file(1, "q")}),
                                         {"closed 0 p", "~1 q"}, kIoError))}},
        {.program = "fn f(flag: bool, take p: File) {\n"
                    "    if flag { _ = p.close() }\n"
                    "}\n",
         .runs = {failing_close(file_run("a failed close on this branch",
                                         given({boolean(true), file(0, "p")}), {"closed 0 p"},
                                         "nothing")),
                  file_run("a close on the other branch", given({boolean(false), file(0, "p")}),
                           {"~0 p"}, "nothing")}}};
}

// Of LowerCleanup, Temporaries.
[[nodiscard]] inline std::vector<FileProgram> temporary_programs() {
    const Arguments one = given({file(0, "p")});
    std::vector<FileProgram> all{
        {.program = "fn f() throws(IoError) {\n"
                    "    let x = open(\"x\")?\n"
                    "    look(open(\"a\")?, open(\"b\")?)\n"
                    "    let y = pick(open(\"c\")?, open(\"d\")?)\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("temporaries at the end of their statement", none,
                           {"+0 x", "+1 a", "+2 b", "look", "~2 b", "~1 a", "+3 c", "+4 d", "pick",
                            "~3 c", "touch", "~4 d", "~0 x"},
                           kDone),
                  failing_opens({2}, file_run("the second argument fails", none,
                                              {"+0 x", "+1 a", "-", "~1 a", "~0 x"}, kIoError)),
                  failing_opens({4}, file_run("the same in the next statement", none,
                                              {"+0 x", "+1 a", "+2 b", "look", "~2 b", "~1 a",
                                               "+3 c", "-", "~3 c", "~0 x"},
                                              kIoError))}},
        // What pick gives is made after the temporary of pass(a).
        {.program = "fn f(take r: Result<File, IoError>, take a: File, take b: File) {\n"
                    "    touch(r catch pick(pass(take a), take b))\n"
                    "}\n",
         .runs = {file_run("a joined value of the handler",
                           given({io_error(), file(1, "a"), file(2, "b")}),
                           {"pass", "pick", "touch", "~2 b", "~1 a"}, "nothing"),
                  file_run("a joined value of the operand",
                           given({success(file(0, "r")), file(1, "a"), file(2, "b")}),
                           {"touch", "~0 r", "~2 b", "~1 a"}, "nothing")}},
        {.program = "fn f(take r: Result<File, IoError>) throws(IoError) {\n"
                    "    look(open(\"a\")?, r catch pick(open(\"b\")?, open(\"s\") catch"
                    " pick(open(\"c\")?, open(\"d\")?)))\n"
                    "}\n",
         .runs = {file_run("no join runs", given({success(file(0, "r"))}),
                           {"+1 a", "look", "~0 r", "~1 a"}, kDone),
                  file_run("the outer join runs", given({io_error()}),
                           {"+0 a", "+1 b", "+2 s", "pick", "look", "~2 s", "~1 b", "~0 a"}, kDone),
                  failing_opens({2}, file_run("both joins run", given({io_error()}),
                                              {"+0 a", "+1 b", "-", "+2 c", "+3 d", "pick", "pick",
                                               "look", "~3 d", "~2 c", "~1 b", "~0 a"},
                                              kDone)),
                  failing_opens({2, 4},
                                file_run("the inner join fails", given({io_error()}),
                                         {"+0 a", "+1 b", "-", "+2 c", "-", "~2 c", "~1 b", "~0 a"},
                                         kIoError))}},
        {.program = "fn f(take p: File) throws(IoError) {\n"
                    "    match open(\"s\") {\n"
                    "        .ok(_) => look(open(\"a\")?, open(\"b\")?)\n"
                    "        .err(_) => touch(p)\n"
                    "    }\n"
                    "    match open(\"w\") {\n"
                    "        whole => {\n"
                    "            touch(p)\n"
                    "            _ = whole\n"
                    "        }\n"
                    "    }\n"
                    "}\n",
         .runs = {file_run("a scrutinee after its arm", one,
                           {"+1 s", "~1 s", "+2 a", "+3 b", "look", "~3 b", "~2 a", "+4 w", "touch",
                            "~4 w", "~0 p"},
                           kDone),
                  failing_opens({0}, file_run("a scrutinee that is an error", one,
                                              {"-", "touch", "+1 w", "touch", "~1 w", "~0 p"},
                                              kDone)),
                  failing_opens({2}, file_run("an exit from an arm",
                                              one, {"+1 s", "~1 s", "+2 a", "-", "~2 a", "~0 p"},
                                              kIoError))}},
        {.program = "fn f(n: usize, take p: File) throws(IoError) {\n"
                    "    for i in 0..n {\n"
                    "        if i % 2 == 0 && ready(open(\"t\")?) { touch(p) }\n"
                    "    }\n"
                    "}\n",
         .runs = {
             file_run("an operand of every second pass", given({number(4), file(0, "p")}),
                      {"+1 t", "ready", "touch", "~1 t", "+2 t", "ready", "touch", "~2 t", "~0 p"},
                      kDone),
             failing_opens({1},
                           file_run("an operand that fails", given({number(4), file(0, "p")}),
                                    {"+1 t", "ready", "touch", "~1 t", "-", "~0 p"}, kIoError))}}};
    for (const std::string_view value :
         {R"(Two { x: open("a")?, y: open("b")? })", R"([open("a")?, open("b")?])"}) {
        all.push_back(
            {.program = std::format("fn f(take p: File) throws(IoError) {{\n"
                                    "    let t = {}\n"
                                    "    touch(p)\n"
                                    "}}\n",
                                    value),
             .runs = {
                 file_run("all parts are built", one,
                          {"+1 a", "+2 b", "touch", "~2 b", "~1 a", "~0 p"}, kDone),
                 failing_opens({1}, file_run("one part is built", one,
                                             {"+1 a", "-", "~1 a", "~0 p"}, kIoError)),
                 failing_opens({0}, file_run("no part is built", one, {"-", "~0 p"}, kIoError))}});
    }
    return all;
}

// Of LowerCleanup, Temporaries: handlers whose error owns a File.
[[nodiscard]] inline std::vector<FileProgram> handler_programs() {
    const Arguments one = given({file(0, "p")});
    const Arguments two = given({file(0, "p"), file(1, "q")});
    return {{.program = "fn f(take p: File) throws(IoError) {\n"
                        "    touch(lose(take p) catch |e| pick(open(\"a\")?, open(\"b\")?))\n"
                        "}\n",
             .runs = {file_run("the error ends with its handler", one,
                               {"lose", "+1 a", "+2 b", "pick", "~0 p", "touch", "~2 b", "~1 a"},
                               kDone),
                      failing_opens({1}, file_run("an exit cleans it in its place", one,
                                                  {"lose", "+1 a", "-", "~1 a", "~0 p"}, kIoError)),
                      failing_opens({0}, file_run("an exit with the error alone", one,
                                                  {"lose", "-", "~0 p"}, kIoError))}},
            {.program = "fn f(take p: File) throws(IoError) {\n"
                        "    look(lose(take p) catch |e| pick(open(\"a\")?, open(\"b\")?),"
                        " open(\"c\")?)\n"
                        "}\n",
             .runs = {file_run("an argument after the handler", one,
                               {"lose", "+1 a", "+2 b", "pick", "~0 p", "+3 c", "look", "~3 c",
                                "~2 b", "~1 a"},
                               kDone),
                      failing_opens({1}, file_run("an exit from the handler", one,
                                                  {"lose", "+1 a", "-", "~1 a", "~0 p"}, kIoError)),
                      failing_opens({2}, file_run("an exit after the handler", one,
                                                  {"lose", "+1 a", "+2 b", "pick", "~0 p", "-",
                                                   "~2 b", "~1 a"},
                                                  kIoError))}},
            {.program = "fn f(take p: File, take q: File) throws(IoError) {\n"
                        "    look(lose(take p) catch |e| pick(pass(take q), open(\"b\")?),"
                        " open(\"c\")?)\n"
                        "}\n",
             .runs = {failing_opens({0}, file_run("the one exit from the handler", two,
                                                  {"lose", "pass", "-", "~1 q", "~0 p"}, kIoError)),
                      failing_opens({1}, file_run("the exit after it", two,
                                                  {"lose", "pass", "+2 b", "pick", "~0 p", "-",
                                                   "~2 b", "~1 q"},
                                                  kIoError))}}};
}

// Of LowerCleanup, Stores: to the whole of a variable, or to a part of a local.
[[nodiscard]] inline std::vector<FileProgram> store_programs() {
    const Arguments edited = [] { return std::vector{file(0, "p"), lent(file(1, "q"))}; };
    const auto two = [](bool flag) { return given({boolean(flag), file(0, "p"), file(1, "q")}); };
    return {
        {.program = "fn f() throws(IoError) {\n"
                    "    var x = open(\"a\")?\n"
                    "    let y = open(\"y\")?\n"
                    "    x = open(\"b\")?\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("the new value, then the old", none,
                           {"+0 a", "+1 y", "+2 b", "~0 a", "touch", "~1 y", "~2 b"}, kDone),
                  failing_opens({2}, file_run("no new value", none,
                                              {"+0 a", "+1 y", "-", "~1 y", "~0 a"}, kIoError))}},
        {.program = "fn f(take p: File, edit q: File) throws(IoError) {\n"
                    "    p = open(\"a\")?\n"
                    "    q = open(\"b\")?\n"
                    "}\n",
         .runs = {file_run("stores to parameters", edited, {"+2 a", "~0 p", "+3 b", "~1 q", "~2 a"},
                           kDone, {"file 3 b"}),
                  failing_opens({1},
                                file_run("an edit parameter that is kept", edited,
                                         {"+2 a", "~0 p", "-", "~2 a"}, kIoError, {"file 1 q"}))}},
        {.program = "struct S {\n"
                    "    n: u8\n"
                    "    file: Option<File>\n"
                    "    edit fn reset(take next: File) { file = .some(next) }\n"
                    "    edit fn drop_it() { self.file = .none }\n"
                    "}\n"
                    "fn f(take a: File, take b: File) {\n"
                    "    var s = S { n: 1, file: .some(a) }\n"
                    "    s.n = 2\n"
                    "    s.reset(take b)\n"
                    "    s.drop_it()\n"
                    "    s.file = .none\n"
                    "}\n",
         .runs = {file_run("a part of a local and of the receiver",
                           given({file(0, "a"), file(1, "b")}),
                           {"S.reset", "~0 a", "S.drop_it", "~1 b"}, "nothing")}},
        {.program = "fn f(take p: File) {\n"
                    "    var x = p\n"
                    "    x = pass(take x)\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("a store to what its value was made of", given({file(0, "p")}),
                           {"pass", "touch", "~0 p"}, "nothing")}},
        {.program = "fn f(flag: bool, take p: File, take q: File) {\n"
                    "    var x = p\n"
                    "    if flag { keep(take x) }\n"
                    "    x = q\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {
             file_run("a store to a moved var", two(true), {"keep", "~0 p", "touch", "~1 q"},
                      "nothing"),
             file_run("a store to a held var", two(false), {"~0 p", "touch", "~1 q"}, "nothing")}}};
}

// Of LowerCleanup, Stores: to a part of what the caller lent. An element in a Vec waits for
// slice 12. The subscript is at line 13.
[[nodiscard]] inline std::vector<FileProgram> part_store_programs() {
    const auto pair = [] { return lent(parts({file(0, "x"), file(1, "y")})); };
    const auto pairs = [](std::uint64_t index) -> Arguments {
        return [index] {
            return std::vector{lent(parts({parts({file(0, "a"), file(1, "b")}),
                                           parts({file(2, "c"), file(3, "d")})})),
                               number(index), file(4, "p")};
        };
    };
    std::vector<FileProgram> all{
        {.program = "fn f(edit t: Two, take p: File) throws(IoError) {\n"
                    "    t.x = open(\"a\")?\n"
                    "    t.y = p\n"
                    "}\n",
         .runs = {file_run("two fields", [pair] { return std::vector{pair(), file(2, "p")}; },
                           {"+3 a", "~0 x", "~1 y"}, kDone, {"[file 3 a, file 2 p]"})}},
        {.program = "fn f(edit t: Two) throws(IoError) { t.x = open(\"n\")? }\n",
         .runs = {failing_opens({0}, file_run("a field without a new value",
                                              [pair] { return std::vector{pair()}; }, {"-"},
                                              kIoError, {"[file 0 x, file 1 y]"}))}},
        {.program = "fn f(edit files: [File; 2], i: usize) throws(IoError) {\n"
                    "    files[i] = open(\"n\")?\n"
                    "}\n",
         .runs = {failing_opens({0}, file_run("an element without a new value",
                                              [pair] { return std::vector{pair(), number(1)}; },
                                              {"-"}, kIoError, {"[file 0 x, file 1 y]"}))}},
        {.program = "fn f(edit pairs: [Two; 2], i: usize, take p: File) {\n"
                    "    pairs[i].x = p\n"
                    "}\n",
         .runs = {file_run("a field of an element", pairs(1), {"~2 c"}, "nothing",
                           {"[[file 0 a, file 1 b], [file 4 p, file 3 d]]"}),
                  file_run("a field of no element", pairs(2), {},
                           "trap index at main.nex:13:5-13:13")}}};
    all.push_back(
        {.program = "fn f(edit files: Vec<File>, i: usize) throws(IoError) {\n"
                    "    files[i] = open(\"n\")?\n"
                    "}\n",
         .runs = {failing_opens(
             {0}, file_run("an element without a new value",
                           [] {
                               return std::vector{
                                   lent(ir::eval::vec(3, {file(0, "x"), file(1, "y")})), number(1)};
                           },
                           {"-"}, kIoError, {"vec [file 0 x, file 1 y] capacity 2 provider 0"}))}});
    for (const std::string_view type : {"[File; 3]", "ViewMut<File>", "Vec<File>"}) {
        const bool is_vec = type.starts_with("Vec");
        const auto files = [is_view = type.starts_with("View"),
                            is_vec](std::uint64_t index) -> Arguments {
            return [is_view, is_vec, index] {
                const std::vector<Value> held{file(0, "a"), file(1, "b"), file(2, "c")};
                const auto storage = store(is_vec ? ir::eval::vec(3, held) : parts(held));
                return std::vector{is_view ? view_of(storage) : reference_to(storage),
                                   number(index), file(4, "p")};
            };
        };
        all.push_back(
            {.program = std::format("fn f(edit files: {}, i: usize, take p: File) {{\n"
                                    "    files[i] = p\n"
                                    "}}\n",
                                    type),
             .runs = {file_run("an element", files(1), {"~1 b"}, "nothing",
                               {is_vec ? "vec [file 0 a, file 4 p, file 2 c] capacity 3 provider 0"
                                       : "[file 0 a, file 4 p, file 2 c]"}),
                      file_run("no element", files(3), {}, "trap index at main.nex:13:5-13:13")}});
    }
    return all;
}

// Of LowerCleanup, Stores. The ownership check rejects a write to a temporary, so the test lowers
// this program without it.
[[nodiscard]] inline std::vector<FileProgram> temporary_store_program() {
    return {{.program = "fn two() -> Two throws(IoError) {\n"
                        "    return Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                        "}\n"
                        "fn f() throws(IoError) { two()?.x = open(\"n\")? }\n",
             .runs = {file_run("a field of a temporary", none,
                               {"+0 n", "two", "+1 x", "+2 y", "~1 x", "~2 y", "~0 n"}, kDone),
                      failing_opens({0}, file_run("no new value", none, {"-"}, kIoError)),
                      failing_opens({1}, file_run("no temporary", none,
                                                  {"+0 n", "two", "-", "~0 n"}, kIoError)),
                      failing_opens({2}, file_run("half a temporary", none,
                                                  {"+0 n", "two", "+1 x", "-", "~1 x", "~0 n"},
                                                  kIoError))}}};
}

// Of LowerCleanup, Errors and Results. A failed test waits for nex test.
[[nodiscard]] inline std::vector<FileProgram> error_programs() {
    const Arguments two = given({file(0, "p"), file(1, "q")});
    const Arguments one = given({file(0, "p")});
    return {
        {.program = "enum RecordsError { unreadable }\n"
                    "fn open_records() -> File throws(RecordsError) {\n"
                    "    let file = File.open(\"records\") catch |err| {\n"
                    "        throw .unreadable\n"
                    "    }\n"
                    "    return file\n"
                    "}\n"
                    "fn f() throws(RecordsError) {\n"
                    "    let file = open_records()?\n"
                    "    _ = file.close()\n"
                    "}\n",
         .runs = {file_run("a handler that converts the error", none,
                           {"open_records", "opened 0 records", "closed 0 records"}, kDone),
                  failing_opens({0}, file_run("the converted error", none, {"open_records"},
                                              "case 1(case 0)"))}},
        {.program = "fn f(take p: File, take q: File) throws(Fault) {\n"
                    "    let x = lose(take p)?\n"
                    "}\n",
         .runs = {file_run("an error that owns a File is passed on", two, {"lose", "~1 q"},
                           "case 1(case 0(file 0 p))")}},
        {.program = "fn f(take p: File, take q: File) {\n"
                    "    let x = lose(take p) catch |e| {\n"
                    "        touch(q)\n"
                    "        return\n"
                    "    }\n"
                    "}\n",
         .runs = {file_run("it is cleaned with its binding", two, {"lose", "touch", "~0 p", "~1 q"},
                           "nothing")}},
        {.program = "fn f(take p: File, take q: File) {\n"
                    "    touch(lose(take p) catch q)\n"
                    "}\n",
         .runs = {file_run("it is cleaned without a name", two, {"lose", "touch", "~1 q", "~0 p"},
                           "nothing")}},
        {.program = "enum Outer { plain, wrapped(Fault) }\n"
                    "fn f(take p: File, take q: File) throws(Outer) {\n"
                    "    touch(lose(take p) catch |e| { throw .wrapped(e) })\n"
                    "}\n",
         .runs = {file_run("it is wrapped in another", two, {"lose", "~1 q"},
                           "case 1(case 1(case 0(file 0 p)))")}},
        {.program = "fn fresh(name: str) -> Result<File, IoError> {\n"
                    "    return File.open(name)\n"
                    "}\n"
                    "fn wrapped(take p: File) -> File throws(IoError) {\n"
                    "    return pass(take p)\n"
                    "}\n"
                    "fn named(take p: File) -> File {\n"
                    "    let x = pass(take p)\n"
                    "    return x\n"
                    "}\n"
                    "fn f(take p: File) throws(IoError) {\n"
                    "    let a = fresh(\"a\")?\n"
                    "    let b = wrapped(take a)?\n"
                    "    look(named(take b), p)\n"
                    "    _ = fresh(\"c\")\n"
                    "}\n",
         .runs = {file_run("results that are built in place or moved", one,
                           {"fresh", "opened 1 a", "wrapped", "pass", "named", "pass", "look",
                            "~1 a", "fresh", "opened 2 c", "~2 c", "~0 p"},
                           kDone),
                  failing_opens({1}, file_run("a discarded error", one,
                                              {"fresh", "opened 1 a", "wrapped", "pass", "named",
                                               "pass", "look", "~1 a", "fresh", "~0 p"},
                                              kDone))}},
        {.program = "fn fallback() -> File { return open(\"d\") catch fallback() }\n"
                    "struct S { file: File = fallback(), n: u8, more: File }\n"
                    "fn f(take p: File) throws(IoError) {\n"
                    "    let s = S { n: 1, more: open(\"m\")? }\n"
                    "    touch(p)\n"
                    "}\n",
         .runs = {file_run("the default of a field", one,
                           {"+1 m", "S.file", "fallback", "+2 d", "touch", "~1 m", "~2 d", "~0 p"},
                           kDone)}},
        {.program = "fn f() -> Option<File> { return .none }\n",
         .runs = {file_run("a File that is not there", none, {}, "case 1")}},
        // Of LowerBuiltins, whose other programs with a File have a Vec or a test.
        {.program = "fn give(take file: File) -> File throws(Fault) { return file }\n"
                    "fn f(take p: File) -> File throws(Fault) { return give(take p)? }\n",
         .runs = {file_run("a File in a Result", one, {"give"}, "case 0(file 0 p)")}}};
}

// The files with this number and the next: f0 and f1 from 0.
[[nodiscard]] inline Value two_files(std::uint32_t from) {
    return parts(
        {file(from, std::format("f{}", from)), file(from + 1, std::format("f{}", from + 1))});
}

// Of LowerCleanup, Parts: a take parameter of each type, or, as a Result must be handled, a
// discard. The types after the Result are of this file alone: a payload that owns nothing is no
// File, an array may have no elements, and an element has a stride and a case of its own.
[[nodiscard]] inline std::vector<FileProgram> part_programs() {
    const auto of = [](std::string_view type, std::vector<FileRun> runs) {
        return FileProgram{
            .program = std::format("struct Deep {{ n: u8, first: File, two: Two, last: [File; 2] "
                                   "}}\n"
                                   "enum Many {{ none, both(File, u8, File), one(Two) }}\n"
                                   "enum Mixed {{ number(u64), held(File) }}\n"
                                   "struct Odd {{ file: File, n: u8 }}\n"
                                   "fn f(take value: {}) {{ {} }}\n",
                                   type, type.starts_with("Result") ? "_ = value" : ""),
            .runs = std::move(runs)};
    };
    const auto run = [](std::string_view name, Value value,
                        const std::vector<std::string_view>& words) {
        return file_run(name, given({std::move(value)}), words, "nothing");
    };
    return {
        of("Two", {run("fields", two_files(0), {"~1 f1", "~0 f0"})}),
        of("[File; 2]", {run("elements", two_files(0), {"~1 f1", "~0 f0"})}),
        of("Deep",
           {run("parts of parts", parts({number(1), file(0, "f0"), two_files(1), two_files(3)}),
                {"~4 f4", "~3 f3", "~2 f2", "~1 f1", "~0 f0"})}),
        of("Many", {run("a case of nothing", chosen(0), {}),
                    run("payloads", chosen(1, {file(0, "f0"), number(1), file(1, "f1")}),
                        {"~1 f1", "~0 f0"}),
                    run("the fields of a payload", chosen(2, {two_files(0)}), {"~1 f1", "~0 f0"})}),
        of("Option<Two>", {run("some", chosen(0, {two_files(0)}), {"~1 f1", "~0 f0"}),
                           run("none", chosen(1), {})}),
        of("Result<File, IoError>",
           {run("ok", success(file(0, "f0")), {"~0 f0"}), run("err", io_error(), {})}),
        of("Mixed", {run("a payload that owns nothing", chosen(0, {number(7)}), {}),
                     run("a payload at the same place", chosen(1, {file(0, "f0")}), {"~0 f0"})}),
        of("[File; 0]", {run("no elements", parts({}), {})}),
        of("[Odd; 3]",
           {run("elements that are larger than a File",
                parts({parts({file(0, "f0"), number(1)}), parts({file(1, "f1"), number(2)}),
                       parts({file(2, "f2"), number(3)})}),
                {"~2 f2", "~1 f1", "~0 f0"})}),
        of("[Option<File>; 3]",
           {run("elements of two cases",
                parts({success(file(0, "f0")), chosen(1), success(file(1, "f1"))}),
                {"~1 f1", "~0 f0"})})};
}

// An enum of 300 cases, of which the last owns a File. c43 differs from it in the second byte of
// the tag alone: 299 is 256 + 43.
[[nodiscard]] inline std::vector<FileProgram> wide_tag_program() {
    std::string program{"enum Wide {"};
    for (int at = 0; at < 299; ++at) {
        program += std::format(" c{},", at);
    }
    program += " held(File) }\nfn f(take value: Wide) { }\n";
    return {{.program = std::move(program),
             .runs = {file_run("a tag of two bytes", given({chosen(299, {file(0, "f0")})}),
                               {"~0 f0"}, "nothing"),
                      file_run("the lower byte of it", given({chosen(43)}), {}, "nothing")}}};
}

// A trap ends the run, whatever is held: by the function, by its caller, or by both.
[[nodiscard]] inline std::vector<FileProgram> held_programs() {
    const auto one = [](std::uint64_t n) { return given({file(0, "p"), number(n)}); };
    const auto two = [](std::uint64_t n) { return given({file(0, "p"), file(1, "q"), number(n)}); };
    return {{.program = "fn f(take p: File, n: u8) throws(IoError) {\n"
                        "    let x = open(\"x\")?\n"
                        "    touch(x)\n"
                        "    assert(n > 0)\n"
                        "}\n",
             .runs = {file_run("a trap while files are held", one(0), {"+1 x", "touch"},
                               "trap assertion at main.nex:15:5-15:18"),
                      file_run("the same without the trap", one(1),
                               {"+1 x", "touch", "~1 x", "~0 p"}, kDone)}},
            {.program =
                 "fn deep(take file: File, n: u8) -> u8 { return 10 / n }\n"
                 "fn f(take p: File, take q: File, n: u8) -> u8 { return deep(take p, n) }\n",
             .runs = {file_run("a trap in a callee", two(0), {"deep"},
                               "trap zero divisor at main.nex:12:48-12:54"),
                      file_run("a callee without one", two(2), {"deep", "~0 p", "~1 q"}, "5")}}};
}

// Of LowerCleanup, Field moves (ADR 0055). f(how: u8) makes t of three files and then does the
// rest.
[[nodiscard]] inline FileProgram with_three(std::string_view rest, std::vector<FileRun> runs) {
    return {.program = std::format(
                "struct Three {{ a: File, b: File, c: File }}\n"
                "enum E {{ bad }}\n"
                "fn eat(take t: Three) {{ }}\n"
                "fn f(how: u8) throws(IoError) {{\n"
                "    var t = Three {{ a: open(\"a\")?, b: open(\"b\")?, c: open(\"c\")? }}\n"
                "{}}}\n",
                rest),
            .runs = std::move(runs)};
}

[[nodiscard]] inline std::vector<FileProgram> field_programs() {
    // A run of such an f, of which the events after the three opens are given.
    const auto three = [](std::string_view name, std::uint64_t how,
                          const std::vector<std::string_view>& then, std::string_view end = kDone) {
        std::vector<std::string_view> words{"+0 a", "+1 b", "+2 c"};
        words.append_range(then);
        return file_run(name, given({number(how)}), words, end);
    };
    return {
        with_three("    keep(take t.b)\n",
                   {three("one field moved", 0, {"keep", "~1 b", "~2 c", "~0 a"})}),
        with_three("    keep(take t.a)\n    keep(take t.c)\n",
                   {three("two fields moved", 0, {"keep", "~0 a", "keep", "~2 c", "~1 b"})}),
        with_three(
            "    keep(take t.a)\n    keep(take t.c)\n    keep(take t.b)\n",
            {three("every field moved", 0, {"keep", "~0 a", "keep", "~2 c", "keep", "~1 b"})}),
        with_three("    let d = open(\"d\")?\n    keep(take t.b)\n    t.b = d\n    touch(t.a)\n",
                   {three("a moved field filled", 0,
                          {"+3 d", "keep", "~1 b", "touch", "~2 c", "~3 d", "~0 a"})}),
        with_three(
            "    t.b = open(\"d\")?\n    keep(take t.b)\n",
            {three("a held field replaced", 0, {"+3 d", "~1 b", "keep", "~3 d", "~2 c", "~0 a"})}),
        with_three("    keep(take t.b)\n"
                   "    t = Three { a: open(\"x\")?, b: open(\"y\")?, c: open(\"z\")? }\n",
                   {three("a store to the whole", 0,
                          {"keep", "~1 b", "+3 x", "+4 y", "+5 z", "~2 c", "~0 a", "~5 z", "~4 y",
                           "~3 x"})}),
        with_three("    if how == 1 { keep(take t.b) }\n"
                   "    if how == 2 { keep(take t.c) }\n"
                   "    if how == 3 { t.b = open(\"d\")? }\n",
                   {three("no way taken", 0, {"~2 c", "~1 b", "~0 a"}),
                    three("b moved on a way", 1, {"keep", "~1 b", "~2 c", "~0 a"}),
                    three("c moved on a way", 2, {"keep", "~2 c", "~1 b", "~0 a"}),
                    three("b replaced on a way", 3, {"+3 d", "~1 b", "~2 c", "~3 d", "~0 a"})}),
        with_three(
            "    if how == 1 { keep(take t.b) }\n    t.b = open(\"d\")?\n",
            {three("a field that is held", 0, {"+3 d", "~1 b", "~2 c", "~3 d", "~0 a"}),
             three("a field that was moved", 1, {"keep", "~1 b", "+3 d", "~2 c", "~3 d", "~0 a"})}),
        with_three("    if how == 1 { keep(take t.b) } else if how == 2 { eat(take t) }\n"
                   "    t = Three { a: open(\"x\")?, b: open(\"y\")?, c: open(\"z\")? }\n",
                   {three("a whole that is held", 0,
                          {"+3 x", "+4 y", "+5 z", "~2 c", "~1 b", "~0 a", "~5 z", "~4 y", "~3 x"}),
                    three("a whole with a field moved", 1,
                          {"keep", "~1 b", "+3 x", "+4 y", "+5 z", "~2 c", "~0 a", "~5 z", "~4 y",
                           "~3 x"}),
                    three("a whole that was moved", 2,
                          {"eat", "~2 c", "~1 b", "~0 a", "+3 x", "+4 y", "+5 z", "~5 z", "~4 y",
                           "~3 x"})}),
        with_three("    if how == 1 { keep(take t.b) } else if how == 2 { eat(take t) }\n",
                   {three("neither", 0, {"~2 c", "~1 b", "~0 a"}),
                    three("a field on one way", 1, {"keep", "~1 b", "~2 c", "~0 a"}),
                    three("the whole on one way", 2, {"eat", "~2 c", "~1 b", "~0 a"})}),
        with_three("    keep(take t.b)\n    t.b = open(\"d\")?\n",
                   {failing_opens({3}, three("a ? after a move", 0,
                                             {"keep", "~1 b", "-", "~2 c", "~0 a"}, kIoError))}),
        with_three(
            "    for _ in 0..how {\n"
            "        keep(take t.b)\n"
            "        t.b = open(\"d\")?\n"
            "    }\n",
            {three("a loop that refills", 2,
                   {"keep", "~1 b", "+3 d", "keep", "~3 d", "+4 d", "~2 c", "~4 d", "~0 a"})}),
        {.program = "fn f(n: u8) throws(IoError) {\n"
                    "    for i in 0..n {\n"
                    "        let t = Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                    "        if i == 1 { keep(take t.x) }\n"
                    "    }\n"
                    "}\n",
         .runs = {file_run("a binding of a loop body", given({number(3)}),
                           {"+0 x", "+1 y", "~1 y", "~0 x", "+2 x", "+3 y", "keep", "~2 x", "~3 y",
                            "+4 x", "+5 y", "~5 y", "~4 x"},
                           kDone)}},
        {.program = "struct Three { a: File, b: File, c: File }\n"
                    "struct S { x: File, y: File\n"
                    "    take fn first(take other: File) -> File => self.x\n"
                    "}\n"
                    "fn split(take t: Three) -> File => t.b\n"
                    "fn f() throws(IoError) {\n"
                    "    let t = Three { a: open(\"a\")?, b: open(\"b\")?, c: open(\"c\")? }\n"
                    "    let got = split(take t)\n"
                    "    let s = S { x: open(\"x\")?, y: open(\"y\")? }\n"
                    "    let x = s.first(open(\"o\")?)\n"
                    "}\n",
         .runs = {file_run("a take parameter and self", given({}),
                           {"+0 a", "+1 b", "+2 c", "split", "~2 c", "~0 a", "+3 x", "+4 y", "+5 o",
                            "S.first", "~5 o", "~4 y", "~3 x", "~1 b"},
                           kDone)}},
        {.program = "struct P { n: u8 }\n"
                    "struct S { p: P, file: File }\n"
                    "fn eat(take p: P) { }\n"
                    "fn f(how: u8) throws(IoError) {\n"
                    "    var s = S { p: P { n: 1 }, file: open(\"a\")? }\n"
                    "    if how == 1 { eat(take s.p) }\n"
                    "    if how == 2 { s.p = P { n: 2 } }\n"
                    "}\n",
         .runs = {file_run("nothing done", given({number(0)}), {"+0 a", "~0 a"}, kDone),
                  file_run("moved", given({number(1)}), {"+0 a", "eat", "~0 a"}, kDone),
                  file_run("replaced", given({number(2)}), {"+0 a", "~0 a"}, kDone)}}};
}

// Every exit between a move and its refill.
[[nodiscard]] inline std::vector<FileProgram> field_exit_programs() {
    const auto run = [](std::string_view name, std::uint64_t how, bool some,
                        const std::vector<std::string_view>& then, std::string_view end) {
        std::vector<std::string_view> words{"+0 a", "+1 b", "+2 c", "keep", "~1 b"};
        words.append_range(then);
        return file_run(
            name,
            [how, some] {
                return std::vector{number(how), lent(some ? chosen(0, {number(1)}) : chosen(1))};
            },
            words, end,
            end.starts_with("trap") ? Strings{} : Strings{some ? "case 0(1)" : "case 1"});
    };
    constexpr std::string_view kBad{"case 1(case 0)"};
    return {
        {.program = "struct Three { a: File, b: File, c: File }\n"
                    "enum E { bad }\n"
                    "fn f(how: u8, pick: Option<u8>) throws(E) {\n"
                    "    var t = Three { a: open(\"a\") catch { throw .bad }, b: open(\"b\") "
                    "catch { throw .bad }, c: open(\"c\") catch { throw .bad } }\n"
                    "    keep(take t.b)\n"
                    "    if how == 1 { return }\n"
                    "    if how == 2 { throw .bad }\n"
                    "    let w = open(\"w\") catch { return }\n"
                    "    let n = match pick { .some(x) => x, .none => { return } }\n"
                    "    assert(how != 3)\n"
                    "    t.b = open(\"d\") catch { throw .bad }\n"
                    "}\n",
         .runs = {run("the end", 0, true, {"+3 w", "+4 d", "~3 w", "~2 c", "~4 d", "~0 a"}, kDone),
                  run("return", 1, true, {"~2 c", "~0 a"}, kDone),
                  run("throw", 2, true, {"~2 c", "~0 a"}, kBad),
                  failing_opens(
                      {3}, run("a return from a catch", 0, true, {"-", "~2 c", "~0 a"}, kDone)),
                  run("a leaving arm", 0, false, {"+3 w", "~3 w", "~2 c", "~0 a"}, kDone),
                  failing_opens({4}, run("a throw from a catch", 0, true,
                                         {"+3 w", "-", "~3 w", "~2 c", "~0 a"}, kBad)),
                  run("a trap cleans nothing", 3, true, {"+3 w"},
                      "trap assertion at main.nex:21:5-21:21")}}};
}

// Of LowerCleanup, a plain match on a place (ADR 0056): nothing leaves what is matched, and its
// owner cleans it once.
[[nodiscard]] inline std::vector<FileProgram> match_lend_programs() {
    constexpr std::string_view kJobs{
        "enum Job { all(File, File, File), nest(Option<File>, File), tagged(u8, File), done }\n"
        "fn file(name: str) -> File throws(Fault) {\n"
        "    return File.open(name) catch |e| { throw .other }\n"
        "}\n"
        "fn job() -> Job throws(Fault) {\n"
        "    return .all(file(\"a\")?, file(\"b\")?, file(\"c\")?)\n"
        "}\n"
        "fn nest() -> Job throws(Fault) { return .nest(.some(file(\"s\")?), file(\"n\")?) }\n"
        "fn fail() throws(Fault) { throw .other }\n"};
    constexpr std::string_view kOther{"case 1(case 1)"};
    const auto exit = [](std::string_view name, std::uint64_t value,
                         const std::vector<std::string_view>& then, std::string_view end) {
        std::vector<std::string_view> words{"job",        "file", "opened 0 a", "file",
                                            "opened 1 b", "file", "opened 2 c", "look"};
        words.append_range(then);
        return file_run(name, given({number(value)}), words, end);
    };
    return {{.program = std::format("{}fn f(how: u8) throws(Fault) {{\n"
                                    "    let j = job()?\n"
                                    "    match j {{\n"
                                    "        .all(a, _, c) => {{\n"
                                    "            look(a, c)\n"
                                    "            if how == 1 {{ return }}\n"
                                    "            if how == 2 {{ throw .other }}\n"
                                    "            if how == 3 {{ fail()? }}\n"
                                    "            assert(how != 4)\n"
                                    "            touch(a)\n"
                                    "        }}\n"
                                    "        _ => {{}}\n"
                                    "    }}\n"
                                    "    seen(j)\n"
                                    "}}\n"
                                    "fn seen(j: Job) {{ }}\n",
                                    kJobs),
             .runs = {exit("the end of an arm that is lent", 0,
                           {"touch", "seen", "~2 c", "~1 b", "~0 a"}, kDone),
                      exit("a return under a lent payload", 1, {"~2 c", "~1 b", "~0 a"}, kDone),
                      exit("a throw under a lent payload", 2, {"~2 c", "~1 b", "~0 a"}, kOther),
                      exit("a failing ? under a lent payload", 3, {"fail", "~2 c", "~1 b", "~0 a"},
                           kOther),
                      exit("a trap under a lent payload", 4, {},
                           "trap assertion at main.nex:29:13-29:29")}},
            {.program = std::format("{}fn show(n: u8) {{ }}\n"
                                    "fn f() throws(Fault) {{\n"
                                    "    var j = job()?\n"
                                    "    for i in 0..3 {{\n"
                                    "        match j {{\n"
                                    "            .all(_, b, _) => {{\n"
                                    "                touch(b)\n"
                                    "                j = nest()?\n"
                                    "            }}\n"
                                    "            .nest(.some(s), n) => {{\n"
                                    "                look(s, n)\n"
                                    "                j = .tagged(7, file(\"t\")?)\n"
                                    "            }}\n"
                                    "            .tagged(n, t) => {{\n"
                                    "                show(n)\n"
                                    "                touch(t)\n"
                                    "            }}\n"
                                    "            _ => {{}}\n"
                                    "        }}\n"
                                    "    }}\n"
                                    "}}\n",
                                    kJobs),
             .runs = {file_run("a lent payload in a loop", given({}),
                               {"job",        "file",  "opened 0 a", "file", "opened 1 b", "file",
                                "opened 2 c", "touch", "nest",       "file", "opened 3 s", "file",
                                "opened 4 n", "~2 c",  "~1 b",       "~0 a", "look",       "file",
                                "opened 5 t", "~4 n",  "~3 s",       "show", "touch",      "~5 t"},
                               kDone)}},
            {.program = "struct Holder { slot: Option<File>, other: File }\n"
                        "fn holder() -> Holder throws(IoError) {\n"
                        "    return Holder { slot: .some(open(\"s\")?), other: open(\"o\")? }\n"
                        "}\n"
                        "fn eat(take o: Option<File>) { }\n"
                        "fn f() throws(IoError) {\n"
                        "    let h = holder()?\n"
                        "    match h.slot {\n"
                        "        .some(s) => {\n"
                        "            touch(s)\n"
                        "            eat(take h.slot)\n"
                        "        }\n"
                        "        .none => {}\n"
                        "    }\n"
                        "    match holder()?.slot {\n"
                        "        .some(s) => touch(s)\n"
                        "        .none => {}\n"
                        "    }\n"
                        "    touch(h.other)\n"
                        "}\n",
             .runs = {file_run("a lent field and a part of a temporary", given({}),
                               {"holder", "+0 s", "+1 o", "touch", "eat", "~0 s", "holder", "+2 s",
                                "+3 o", "touch", "~3 o", "~2 s", "touch", "~1 o"},
                               kDone)}}};
}

// Of LowerCleanup, match edit (ADR 0056): a store through a binding cleans the old payload once,
// and the owner cleans the last one.
[[nodiscard]] inline std::vector<FileProgram> match_edit_programs() {
    constexpr std::string_view kJobs{
        "enum Job { all(File, File, File), nest(Option<File>, File), tagged(u8, File), done }\n"
        "fn file(name: str) -> File throws(Fault) {\n"
        "    return File.open(name) catch |e| { throw .other }\n"
        "}\n"
        "fn job() -> Job throws(Fault) {\n"
        "    return .all(file(\"a\")?, file(\"b\")?, file(\"c\")?)\n"
        "}\n"
        "fn nest() -> Job throws(Fault) { return .nest(.some(file(\"s\")?), file(\"n\")?) }\n"
        "fn fail() throws(Fault) { throw .other }\n"};
    constexpr std::string_view kOther{"case 1(case 1)"};
    const auto exit = [](std::string_view name, std::uint64_t value,
                         const std::vector<std::string_view>& then, std::string_view end) {
        std::vector<std::string_view> words{"job",        "file", "opened 0 a", "file",
                                            "opened 1 b", "file", "opened 2 c", "file"};
        words.append_range(then);
        return file_run(name, given({number(value)}), words, end);
    };
    return {
        {.program = std::format("{}fn f(how: u8) throws(Fault) {{\n"
                                "    var j = job()?\n"
                                "    match edit j {{\n"
                                "        .all(a, _, c) => {{\n"
                                "            a = file(\"x\")?\n"
                                "            if how == 1 {{ return }}\n"
                                "            if how == 2 {{ throw .other }}\n"
                                "            if how == 3 {{ fail()? }}\n"
                                "            assert(how != 4)\n"
                                "            c = file(\"y\")?\n"
                                "            a = file(\"z\")?\n"
                                "        }}\n"
                                "        _ => {{}}\n"
                                "    }}\n"
                                "    seen(j)\n"
                                "}}\n"
                                "fn seen(j: Job) {{ }}\n",
                                kJobs),
         .runs = {exit("a store through a binding", 0,
                       {"opened 3 x", "~0 a", "file", "opened 4 y", "~2 c", "file", "opened 5 z",
                        "~3 x", "seen", "~4 y", "~1 b", "~5 z"},
                       kDone),
                  exit("a return after a store", 1, {"opened 3 x", "~0 a", "~2 c", "~1 b", "~3 x"},
                       kDone),
                  exit("a throw after a store", 2, {"opened 3 x", "~0 a", "~2 c", "~1 b", "~3 x"},
                       kOther),
                  exit("a failing ? after a store", 3,
                       {"opened 3 x", "~0 a", "fail", "~2 c", "~1 b", "~3 x"}, kOther),
                  exit("a trap after a store", 4, {"opened 3 x", "~0 a"},
                       "trap assertion at main.nex:29:13-29:29"),
                  failing_opens(
                      {3}, exit("a right side that fails", 0, {"~2 c", "~1 b", "~0 a"}, kOther)),
                  failing_opens({4}, exit("the next right side that fails", 0,
                                          {"opened 3 x", "~0 a", "file", "~2 c", "~1 b", "~3 x"},
                                          kOther))}},
        {.program = std::format("{}fn f() throws(Fault) {{\n"
                                "    var j = nest()?\n"
                                "    for i in 0..3 {{\n"
                                "        match edit j {{\n"
                                "            .nest(.some(s), _) => {{\n"
                                "                s = file(\"p\")?\n"
                                "                match edit j {{\n"
                                "                    .nest(slot, _) => {{ slot = .none }}\n"
                                "                    _ => {{}}\n"
                                "                }}\n"
                                "            }}\n"
                                "            .nest(slot, n) => {{\n"
                                "                slot = .some(file(\"r\")?)\n"
                                "                match edit slot {{\n"
                                "                    .some(r) => touch(r)\n"
                                "                    .none => {{}}\n"
                                "                }}\n"
                                "                n = file(\"q\")?\n"
                                "            }}\n"
                                "            _ => {{}}\n"
                                "        }}\n"
                                "    }}\n"
                                "}}\n",
                                kJobs),
         .runs = {file_run("stores in a loop", given({}),
                           {"nest",       "file",       "opened 0 s", "file",       "opened 1 n",
                            "file",       "opened 2 p", "~0 s",       "~2 p",       "file",
                            "opened 3 r", "touch",      "file",       "opened 4 q", "~1 n",
                            "file",       "opened 5 p", "~3 r",       "~5 p",       "~4 q"},
                           kDone)}},
        {.program = std::format("{}fn swap(edit slot: File, take n: File) -> File {{\n"
                                "    return replace(edit slot, take n)\n"
                                "}}\n"
                                "fn f() throws(Fault) {{\n"
                                "    var j = job()?\n"
                                "    match edit j {{\n"
                                "        .all(a, b, _) => {{\n"
                                "            let old = replace(edit a, file(\"x\")?)\n"
                                "            touch(a)\n"
                                "            keep(swap(edit b, file(\"y\")?))\n"
                                "            b = old\n"
                                "        }}\n"
                                "        _ => {{}}\n"
                                "    }}\n"
                                "}}\n",
                                kJobs),
         .runs = {file_run("replace of a payload", given({}),
                           {"job", "file", "opened 0 a", "file", "opened 1 b", "file", "opened 2 c",
                            "file", "opened 3 x", "touch", "file", "opened 4 y", "swap", "keep",
                            "~1 b", "~4 y", "~2 c", "~0 a", "~3 x"},
                           kDone)}},
        {.program = std::format("{}struct Shelf {{ pair: Option<Two>, n: u8 }}\n"
                                "fn change(edit s: Shelf, edit w: ViewMut<Option<File>>)"
                                " throws(Fault) {{\n"
                                "    match edit s.pair {{\n"
                                "        .some(t) => {{\n"
                                "            t.x = file(\"x2\")?\n"
                                "            s.n = 1\n"
                                "        }}\n"
                                "        .none => {{}}\n"
                                "    }}\n"
                                "    match edit w[1] {{\n"
                                "        .some(g) => {{ g = file(\"g2\")? }}\n"
                                "        .none => {{}}\n"
                                "    }}\n"
                                "}}\n"
                                "fn f() throws(Fault) {{\n"
                                "    var s = Shelf {{ pair: .some(Two {{ x: file(\"x\")?, "
                                "y: file(\"y\")? }}), n: 0 }}\n"
                                "    var w: [Option<File>; 2] = [.none, .some(file(\"g\")?)]\n"
                                "    change(edit s, edit w)?\n"
                                "    assert(s.n == 1)\n"
                                "}}\n",
                                kJobs),
         .runs = {file_run("a field, an element and a parameter", given({}),
                           {"file", "opened 0 x", "file", "opened 1 y", "file", "opened 2 g",
                            "change", "file", "opened 3 x2", "~0 x", "file", "opened 4 g2", "~2 g",
                            "~4 g2", "~1 y", "~3 x2"},
                           kDone)}}};
}

// Of LowerCleanup, match take (ADR 0056): each payload is cleaned once by every exit.
[[nodiscard]] inline std::vector<FileProgram> match_take_programs() {
    struct Shape {
        std::string_view name;
        std::string_view arms;  // the pattern of the first arm, and what is after it
        std::string_view use;
        std::vector<std::string_view> events;  // of the arm, from its entry to its end
    };

    const std::array shapes{
        Shape{.name = "all bound",
              .arms = ".all(a, b, c)",
              .use = "touch(b)",
              .events = {"touch", "~2 c", "~1 b", "~0 a"}},
        Shape{.name = "the first bound",
              .arms = ".all(a, _, _)",
              .use = "touch(a)",
              .events = {"~2 c", "~1 b", "touch", "~0 a"}},
        Shape{.name = "the last bound",
              .arms = ".all(_, _, c)",
              .use = "touch(c)",
              .events = {"~1 b", "~0 a", "touch", "~2 c"}},
        Shape{.name = "none bound",
              .arms = ".all(_, _, _)",
              .use = "",
              .events = {"~2 c", "~1 b", "~0 a"}},
        Shape{.name = "the whole cleaned",
              .arms = "_",
              .use = "",
              .events = {"~2 c", "~1 b", "~0 a"}},
        Shape{.name = "one moved on",
              .arms = ".all(a, _, c)",
              .use = "keep(take c)",
              .events = {"~1 b", "keep", "~2 c", "~0 a"}},
    };
    const auto how = [](std::uint64_t value) { return given({number(value)}); };
    std::vector<FileProgram> all;
    for (const Shape& shape : shapes) {
        std::vector<std::string_view> words{"+0 a", "+1 b", "+2 c"};
        words.append_range(shape.events);
        const auto named = [&shape](std::string_view exit) {
            return std::format("{}, {}", shape.name, exit);
        };
        all.push_back({.program = std::format("enum Job {{ all(File, File, File), done }}\n"
                                              "fn f(how: u8) throws(IoError) {{\n"
                                              "    let j: Job = .all(open(\"a\")?, open(\"b\")?, "
                                              "open(\"c\")?)\n"
                                              "    match take j {{\n"
                                              "        {} => {{\n"
                                              "            {}\n"
                                              "            if how == 1 {{ return }}\n"
                                              "            if how == 2 {{ let z = open(\"z\")? }}\n"
                                              "        }}\n"
                                              "        .done => {{}}\n"
                                              "    }}\n"
                                              "}}\n",
                                              shape.arms, shape.use),
                       .runs = {file_run(named("the end of the arm"), how(0), words, kDone),
                                file_run(named("return"), how(1), words, kDone)}});
        std::vector<std::string_view> failed{"+0 a", "+1 b", "+2 c"};
        // What the arm does before the open, then the failure, then what is still held.
        std::size_t at = 0;
        while (at < shape.events.size() && shape.events[at].starts_with('~') &&
               !shape.use.empty()) {
            failed.push_back(shape.events[at++]);
        }
        if (!shape.use.empty()) {
            failed.push_back(shape.events[at++]);
            // keep cleans what it takes before it returns.
            if (shape.use == "keep(take c)") {
                failed.push_back(shape.events[at++]);
            }
            failed.emplace_back("-");
        } else {
            while (at < shape.events.size()) {
                failed.push_back(shape.events[at++]);
            }
            failed.emplace_back("-");
        }
        while (at < shape.events.size()) {
            failed.push_back(shape.events[at++]);
        }
        all.back().runs.push_back(
            failing_opens({3}, file_run(named("a failing ?"), how(2), failed, kIoError)));
    }

    // A nested payload, by each exit and a trap.
    struct Nested {
        std::string_view name;
        std::string_view arm;
        std::string_view use;
        std::vector<std::string_view> entry;  // cleaned on entry
        std::vector<std::string_view> used;
        std::vector<std::string_view> held;  // cleaned at the exit
    };

    const std::array nested{
        Nested{.name = "a nested part bound",
               .arm = ".nest(.some(inner), _)",
               .use = "touch(inner)",
               .entry = {"~1 n"},
               .used = {"touch"},
               .held = {"~0 s"}},
        Nested{.name = "a nested part cleaned",
               .arm = ".nest(_, _)",
               .use = "",
               .entry = {"~1 n", "~0 s"},
               .used = {},
               .held = {}},
    };
    for (const Nested& shape : nested) {
        std::vector<std::string_view> before{"+0 s", "+1 n"};
        before.append_range(shape.entry);
        before.append_range(shape.used);
        const auto exit = [&](std::string_view name, std::uint64_t value, std::string_view end,
                              bool failing = false) {
            std::vector<std::string_view> words = before;
            if (failing) {
                words.emplace_back("fail");
            }
            if (!end.starts_with("trap")) {
                words.append_range(shape.held);
            }
            return file_run(std::format("{}, {}", shape.name, name), how(value), words, end);
        };
        constexpr std::string_view kOther{"case 1(case 1)"};
        all.push_back({.program = std::format(
                           "enum Job {{ nest(Option<File>, File), done }}\n"
                           "fn fail() throws(Fault) {{ throw .other }}\n"
                           "fn f(how: u8) throws(Fault) {{\n"
                           "    let j: Job = .nest(.some(open(\"s\") catch {{ throw .other "
                           "}}), open(\"n\") catch {{ throw .other }})\n"
                           "    match take j {{\n"
                           "        {} => {{\n"
                           "            {}\n"
                           "            if how == 1 {{ return }}\n"
                           "            if how == 2 {{ throw .other }}\n"
                           "            if how == 3 {{ fail()? }}\n"
                           "            assert(how != 4)\n"
                           "        }}\n"
                           "        _ => {{}}\n"
                           "    }}\n"
                           "}}\n",
                           shape.arm, shape.use),
                       .runs = {exit("the end of the arm", 0, kDone), exit("return", 1, kDone),
                                exit("a throw", 2, kOther), exit("a failing ?", 3, kOther, true),
                                exit("a trap", 4, "trap assertion at main.nex:22:13-22:29")}});
    }
    all.push_back({.program = "enum Job { all(File, File, File), done }\n"
                              "fn f() throws(IoError) {\n"
                              "    let j: Job = .all(open(\"a\")?, open(\"b\")?, open(\"c\")?)\n"
                              "    match Job.all(open(\"d\")?, open(\"e\")?, open(\"g\")?) {\n"
                              "        .all(_, b, _) => touch(b)\n"
                              "        .done => {}\n"
                              "    }\n"
                              "}\n",
                   .runs = {file_run("a temporary", given({}),
                                     {"+0 a", "+1 b", "+2 c", "+3 d", "+4 e", "+5 g", "~5 g",
                                      "~3 d", "touch", "~4 e", "~2 c", "~1 b", "~0 a"},
                                     kDone)}});
    all.push_back({.program = "enum Job { nest(Option<File>, File), tagged(u8, File), done }\n"
                              "fn show(n: u8) { }\n"
                              "fn made(how: u8) -> Job throws(IoError) {\n"
                              "    if how == 1 { return .nest(.none, open(\"n\")?) }\n"
                              "    if how == 2 { return .tagged(7, open(\"t\")?) }\n"
                              "    return .nest(.some(open(\"s\")?), open(\"n\")?)\n"
                              "}\n"
                              "fn f(how: u8) throws(IoError) {\n"
                              "    let j = made(how)?\n"
                              "    match take j {\n"
                              "        .nest(.some(inner), _) => { touch(inner) }\n"
                              "        .nest(.none, outer) => { touch(outer) }\n"
                              "        .nest(_, _) => {}\n"
                              "        .tagged(n, t) => {\n"
                              "            show(n)\n"
                              "            touch(t)\n"
                              "        }\n"
                              "        .done => {}\n"
                              "    }\n"
                              "}\n",
                   .runs = {file_run("a nested payload", how(0),
                                     {"made", "+0 s", "+1 n", "~1 n", "touch", "~0 s"}, kDone),
                            file_run("a nested case with none", how(1),
                                     {"made", "+0 n", "touch", "~0 n"}, kDone),
                            file_run("a Copy payload", how(2),
                                     {"made", "+0 t", "show", "touch", "~0 t"}, kDone)}});
    all.push_back(
        {.program = "enum Job { all(File, File, File), done }\n"
                    "fn job() -> Job throws(IoError) {\n"
                    "    return .all(open(\"a\")?, open(\"b\")?, open(\"c\")?)\n"
                    "}\n"
                    "fn f() throws(IoError) {\n"
                    "    var j = job()?\n"
                    "    for i in 0..2 {\n"
                    "        match take j {\n"
                    "            .all(_, b, _) => touch(b)\n"
                    "            .done => {}\n"
                    "        }\n"
                    "        j = job()?\n"
                    "    }\n"
                    "}\n",
         .runs = {file_run("a loop", given({}),
                           {"job", "+0 a", "+1 b", "+2 c", "~2 c", "~0 a", "touch", "~1 b",
                            "job", "+3 a", "+4 b", "+5 c", "~5 c", "~3 a", "touch", "~4 b",
                            "job", "+6 a", "+7 b", "+8 c", "~8 c", "~7 b", "~6 a"},
                           kDone)}});
    all.push_back({.program =
                       "struct Holder { slot: Option<File>, other: File }\n"
                       "fn f() throws(IoError) {\n"
                       "    let pair = Holder { slot: .some(open(\"s\")?), other: open(\"o\")? }\n"
                       "    match take pair.slot {\n"
                       "        .some(s) => touch(s)\n"
                       "        .none => {}\n"
                       "    }\n"
                       "    touch(pair.other)\n"
                       "}\n",
                   .runs = {file_run("a field taken", given({}),
                                     {"+0 s", "+1 o", "touch", "~0 s", "touch", "~1 o"}, kDone)}});
    all.push_back({.program =
                       "fn f(early: bool) throws(IoError) {\n"
                       "    let o: Option<Two> = .some(Two { x: open(\"x\")?, y: open(\"y\")? })\n"
                       "    match take o {\n"
                       "        .some(two) => {\n"
                       "            keep(take two.x)\n"
                       "            if early { return }\n"
                       "            touch(two.y)\n"
                       "        }\n"
                       "        .none => {}\n"
                       "    }\n"
                       "}\n",
                   .runs = {file_run("a field of a binding", given({boolean(false)}),
                                     {"+0 x", "+1 y", "keep", "~0 x", "touch", "~1 y"}, kDone),
                            file_run("a field of a binding, left early", given({boolean(true)}),
                                     {"+0 x", "+1 y", "keep", "~0 x", "~1 y"}, kDone)}});
    return all;
}

// Of LowerCleanup, replace (ADR 0036, ADR 0055).
[[nodiscard]] inline std::vector<FileProgram> replace_programs() {
    const auto done = [](std::string_view name, Arguments arguments,
                         const std::vector<std::string_view>& words) {
        return file_run(name, std::move(arguments), words, kDone);
    };
    const auto nothing = [] { return given({}); };
    const auto how = [](std::uint64_t value) { return given({number(value)}); };
    const auto option = [](bool some) -> Arguments {
        return [some] { return std::vector{lent(some ? chosen(0, {number(1)}) : chosen(1))}; };
    };
    return {
        {.program = "fn f() throws(IoError) {\n"
                    "    var x = open(\"a\")?\n"
                    "    let n = open(\"b\")?\n"
                    "    touch(x)\n"
                    "    let old = replace(edit x, take n)\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {done("a local", nothing(), {"+0 a", "+1 b", "touch", "touch", "~0 a", "~1 b"})}},
        {.program = "fn swap(edit slot: File, take fresh: File) -> File throws(IoError) {\n"
                    "    return replace(edit slot, take fresh)\n"
                    "}\n"
                    "fn f() throws(IoError) {\n"
                    "    var x = open(\"a\")?\n"
                    "    let old = swap(edit x, open(\"b\")?)?\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {done("an edit parameter", nothing(),
                       {"+0 a", "+1 b", "swap", "touch", "~0 a", "~1 b"})}},
        {.program = "fn f() throws(IoError) {\n"
                    "    var t = Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                    "    let old = replace(edit t.x, open(\"n\")?)\n"
                    "    touch(t.x)\n"
                    "}\n",
         .runs = {done("a field", nothing(),
                       {"+0 x", "+1 y", "+2 n", "touch", "~0 x", "~1 y", "~2 n"})}},
        {.program = "fn f() throws(IoError) {\n"
                    "    var v: [File; 2] = [open(\"a\")?, open(\"b\")?]\n"
                    "    let old = replace(edit v[1], open(\"n\")?)\n"
                    "    touch(v[1])\n"
                    "}\n",
         .runs = {done("an element", nothing(),
                       {"+0 a", "+1 b", "+2 n", "touch", "~1 b", "~2 n", "~0 a"})}},
        {.program = "fn f() throws(IoError) {\n"
                    "    var o: Option<File> = .some(open(\"a\")?)\n"
                    "    let old = replace(edit o, .none)\n"
                    "    keep(open(\"m\")?)\n"
                    "}\n",
         .runs = {done("an Option", nothing(), {"+0 a", "+1 m", "keep", "~1 m", "~0 a"})}},
        {.program = "fn f() throws(IoError) {\n"
                    "    var x = open(\"a\")?\n"
                    "    _ = replace(edit x, open(\"b\")?)\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {done("a discarded result", nothing(),
                       {"+0 a", "+1 b", "~0 a", "touch", "~1 b"})}},
        {.program = "fn f() throws(IoError) {\n"
                    "    var x = open(\"a\")?\n"
                    "    x = replace(edit x, open(\"b\")?)\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {done("a result stored to its place", nothing(),
                       {"+0 a", "+1 b", "~1 b", "touch", "~0 a"})}},
        {.program = "fn swap(edit slot: File) throws(IoError) {\n"
                    "    _ = replace(edit slot, open(\"b\")?)\n"
                    "}\n"
                    "fn f() throws(IoError) {\n"
                    "    var x = open(\"a\")?\n"
                    "    swap(edit x)?\n"
                    "}\n",
         .runs = {failing_opens({1}, file_run("a second argument that fails", nothing(),
                                              {"+0 a", "swap", "-", "~0 a"}, kIoError))}},
        {.program = "fn f(i: usize) throws(IoError) {\n"
                    "    var v: [File; 2] = [open(\"a\")?, open(\"b\")?]\n"
                    "    _ = replace(edit v[i], open(\"n\")?)\n"
                    "}\n",
         .runs = {file_run("an index out of range", how(2), {"+0 a", "+1 b"},
                           "trap index at main.nex:14:22-14:26")}},
        {.program =
             "struct Holder { file: File\n"
             "    edit fn swap(take fresh: File) -> File => replace(edit self.file, take fresh)\n"
             "    edit fn reset(take fresh: Holder) -> Holder => replace(edit self, take fresh)\n"
             "}\n"
             "fn f() throws(IoError) {\n"
             "    var h = Holder { file: open(\"a\")? }\n"
             "    let old = h.swap(open(\"b\")?)\n"
             "    let was = h.reset(Holder { file: open(\"c\")? })\n"
             "    touch(h.file)\n"
             "}\n",
         .runs = {done("self", nothing(),
                       {"+0 a", "+1 b", "Holder.swap", "+2 c", "Holder.reset", "touch", "~1 b",
                        "~0 a", "~2 c"})}},
        {.program = "fn f(how: u8) throws(IoError) {\n"
                    "    var t = Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                    "    if how == 1 { keep(take t.y) }\n"
                    "    let old = replace(edit t.x, open(\"n\")?)\n"
                    "    if how == 2 { keep(take old) }\n"
                    "}\n",
         .runs = {done("beside a held field", how(0),
                       {"+0 x", "+1 y", "+2 n", "~0 x", "~1 y", "~2 n"}),
                  done("beside a moved field", how(1),
                       {"+0 x", "+1 y", "keep", "~1 y", "+2 n", "~0 x", "~2 n"}),
                  done("an old value that moves on", how(2),
                       {"+0 x", "+1 y", "+2 n", "keep", "~0 x", "~1 y", "~2 n"}),
                  failing_opens({2}, file_run("a failure beside a moved field", how(1),
                                              {"+0 x", "+1 y", "keep", "~1 y", "-", "~0 x"},
                                              kIoError))}},
        {.program = "fn f() throws(IoError) {\n"
                    "    var x = open(\"x\")?\n"
                    "    var y = open(\"y\")?\n"
                    "    let old = replace(edit x, replace(edit y, open(\"n\")?))\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {done("a call in the second argument", nothing(),
                       {"+0 x", "+1 y", "+2 n", "touch", "~0 x", "~2 n", "~1 y"})}},
        {.program = "fn f(n: u8) throws(IoError) {\n"
                    "    var x = open(\"x\")?\n"
                    "    for _ in 0..n {\n"
                    "        _ = replace(edit x, open(\"n\")?)\n"
                    "        touch(x)\n"
                    "    }\n"
                    "}\n",
         .runs = {done("in a loop", how(2),
                       {"+0 x", "+1 n", "~0 x", "touch", "+2 n", "~1 n", "touch", "~2 n"})}},
        {.program = "fn f(how: u8) throws(IoError) {\n"
                    "    var x = open(\"x\")?\n"
                    "    let n = open(\"n\")?\n"
                    "    if how == 1 { _ = replace(edit x, take n) }\n"
                    "    touch(x)\n"
                    "    if how == 2 { keep(take x) }\n"
                    "}\n",
         .runs = {done("not on the branch", how(0), {"+0 x", "+1 n", "touch", "~1 n", "~0 x"}),
                  done("on the branch", how(1), {"+0 x", "+1 n", "~0 x", "touch", "~1 n"}),
                  done("a place that moves later", how(2),
                       {"+0 x", "+1 n", "touch", "keep", "~0 x", "~1 n"})}},
        {.program = "fn f(pick: Option<u8>) throws(IoError) {\n"
                    "    var x = open(\"x\")?\n"
                    "    let old = replace(edit x, match pick {\n"
                    "        .some(_) => open(\"n\")?,\n"
                    "        .none => { return },\n"
                    "    })\n"
                    "    touch(x)\n"
                    "}\n",
         .runs = {file_run("an arm that leaves", option(false), {"+0 x", "~0 x"}, kDone,
                           {"case 1"}),
                  file_run("an arm that gives", option(true),
                           {"+0 x", "+1 n", "touch", "~0 x", "~1 n"}, kDone, {"case 0(1)"})}},
        {.program = "fn swap(edit w: ViewMut<File>, take n: File) -> File {\n"
                    "    return replace(edit w[0], take n)\n"
                    "}\n"
                    "fn f() throws(IoError) {\n"
                    "    var v: [File; 1] = [open(\"a\")?]\n"
                    "    let old = swap(v, open(\"n\")?)\n"
                    "    touch(v[0])\n"
                    "}\n",
         .runs = {done("an element of a ViewMut", nothing(),
                       {"+0 a", "+1 n", "swap", "touch", "~0 a", "~1 n"})}}};
}

// Of LowerCleanup, the drop block of a struct (ADR 0057). The block of a Mark opens the file of its
// id, so the events say which value it ran on.
inline constexpr std::string_view kMarks{
    "const marks: str = \"m0m1m2m3\"\n"
    "struct Mark {\n"
    "    id: usize\n"
    "    drop { let m = open(marks[id * 2..id * 2 + 2]) catch { return } }\n"
    "}\n"};

[[nodiscard]] inline std::vector<FileProgram> drop_block_programs() {
    const auto with_marks = [](std::string_view program) {
        return std::format("{}{}", kMarks, program);
    };
    const auto nothing = [] { return given({}); };
    FileRun push_fails =
        file_run("a push that fails", nothing(),
                 {"allocated 0 provider 0 size 8 align 8", "Mark.{drop}", "+0 m1", "~0 m1",
                  "Mark.{drop}", "+1 m0", "~1 m0", "released 0 provider 0 size 8 align 8"},
                 kIoError);
    push_fails.script.failing_allocations = {1};
    return {{.program = with_marks("fn hold(take m: Mark) { }\n"
                                   "fn f(give: bool) {\n"
                                   "    let a = Mark { id: 0 }\n"
                                   "    var b = Mark { id: 1 }\n"
                                   "    b = Mark { id: 2 }\n"
                                   "    _ = Mark { id: 3 }\n"
                                   "    if give { hold(take b) }\n"
                                   "}\n"),
             .runs = {file_run("a block for each value", given({boolean(false)}),
                               {"Mark.{drop}", "+0 m1", "~0 m1", "Mark.{drop}", "+1 m3", "~1 m3",
                                "Mark.{drop}", "+2 m2", "~2 m2", "Mark.{drop}", "+3 m0", "~3 m0"},
                               "nothing"),
                      file_run("a block at the last owner", given({boolean(true)}),
                               {"Mark.{drop}", "+0 m1", "~0 m1", "Mark.{drop}", "+1 m3", "~1 m3",
                                "hold", "Mark.{drop}", "+2 m2", "~2 m2", "Mark.{drop}", "+3 m0",
                                "~3 m0"},
                               "nothing")}},
            {.program = with_marks("struct Pair {\n"
                                   "    first: Mark, file: File, second: Mark\n"
                                   "    drop { let m = open(\"pair\") catch { return } }\n"
                                   "}\n"
                                   "fn f() throws(IoError) {\n"
                                   "    let p = Pair { first: Mark { id: 1 }, file: open(\"f\")?,"
                                   " second: Mark { id: 2 } }\n"
                                   "}\n"),
             .runs = {file_run("a block before the fields", nothing(),
                               {"+0 f", "Pair.{drop}", "+1 pair", "~1 pair", "Mark.{drop}", "+2 m2",
                                "~2 m2", "~0 f", "Mark.{drop}", "+3 m1", "~3 m1"},
                               kDone),
                      failing_opens({0},
                                    file_run("no block of a struct that was never built", nothing(),
                                             {"-", "Mark.{drop}", "+0 m1", "~0 m1"}, kIoError))}},
            {.program = with_marks("enum Held { two(Mark, Mark), none }\n"
                                   "fn f() {\n"
                                   "    let a = [Mark { id: 0 }, Mark { id: 1 }]\n"
                                   "    let h = Held.two(Mark { id: 2 }, Mark { id: 3 })\n"
                                   "    let n = Held.none\n"
                                   "}\n"),
             .runs = {file_run("blocks of elements and payloads", nothing(),
                               {"Mark.{drop}", "+0 m3", "~0 m3", "Mark.{drop}", "+1 m2", "~1 m2",
                                "Mark.{drop}", "+2 m1", "~2 m1", "Mark.{drop}", "+3 m0", "~3 m0"},
                               "nothing")}},
            {.program = with_marks("fn f() throws(AllocError) {\n"
                                   "    var v: Vec<Mark> = Vec.new()\n"
                                   "    v.push(Mark { id: 0 })?\n"
                                   "    v.push(Mark { id: 1 })?\n"
                                   "    v.clear()\n"
                                   "    v.push(Mark { id: 2 })?\n"
                                   "}\n"),
             .runs = {file_run("blocks of the elements of a Vec", nothing(),
                               {"allocated 0 provider 0 size 8 align 8",
                                "allocated 1 provider 0 size 16 align 8",
                                "released 0 provider 0 size 8 align 8", "Mark.{drop}", "+0 m1",
                                "~0 m1", "Mark.{drop}", "+1 m0", "~1 m0", "Mark.{drop}", "+2 m2",
                                "~2 m2", "released 1 provider 0 size 16 align 8"},
                               kDone),
                      push_fails}},
            {.program = "struct Empty { drop { } }\n"
                        "fn f() { let e = [Empty { }, Empty { }, Empty { }] }\n",
             .runs = {file_run("blocks of elements of size zero", nothing(),
                               {"Empty.{drop}", "Empty.{drop}", "Empty.{drop}"}, "nothing")}},
            {.program = "struct Holder {\n"
                        "    file: File\n"
                        "    drop { file = open(\"new\") catch { return } }\n"
                        "}\n"
                        "fn f(take h: Holder) { }\n",
             .runs = {file_run("a block that stores a field", given({parts({file(0, "old")})}),
                               {"Holder.{drop}", "+1 new", "~0 old", "~1 new"}, "nothing"),
                      failing_opens({0}, file_run("a block that returns early",
                                                  given({parts({file(0, "old")})}),
                                                  {"Holder.{drop}", "-", "~0 old"}, "nothing"))}},
            {.program = "struct Bad {\n"
                        "    file: File, n: u8\n"
                        "    drop { n = n - 1 }\n"
                        "}\n"
                        "fn f(take b: Bad) { }\n",
             .runs = {file_run("a trap in a block", given({parts({file(0, "a"), number(0)})}),
                               {"Bad.{drop}"}, "trap overflow at main.nex:14:16-14:21")}},
            {.program = "struct Again {\n"
                        "    left: u8\n"
                        "    drop { if left > 0 { let next = Again { left: left - 1 } } }\n"
                        "}\n"
                        "fn f(take a: Again) { }\n",
             .runs = {file_run("a block that makes its own type", given({parts({number(2)})}),
                               {"Again.{drop}", "Again.{drop}", "Again.{drop}"}, "nothing")}}};
}

// An error with a drop block, by the way that it is handled.
[[nodiscard]] inline std::vector<FileProgram> drop_block_error_programs() {
    const auto of = [](std::string_view name, std::uint64_t how,
                       const std::vector<std::string_view>& words, std::string_view end) {
        return file_run(name, given({number(how)}), words, end);
    };
    return {{.program = "struct Refused {\n"
                        "    id: usize\n"
                        "    drop { let m = open(\"refused\") catch { return } }\n"
                        "}\n"
                        "fn ask() throws(Refused) { throw Refused { id: 1 } }\n"
                        "fn pass_on() throws(Refused) { ask()? }\n"
                        "fn f(how: u8) throws(Refused) {\n"
                        "    if how == 0 { pass_on()? }\n"
                        "    if how == 1 { ask() catch { } }\n"
                        "    if how == 2 { ask() catch |e| { return } }\n"
                        "    if how == 3 { _ = ask() }\n"
                        "}\n",
             .runs = {of("an error that is passed on", 0, {"pass_on", "ask"}, "case 1([1])"),
                      of("an error that a handler drops", 1,
                         {"ask", "Refused.{drop}", "+0 refused", "~0 refused"}, kDone),
                      of("an error that a handler binds", 2,
                         {"ask", "Refused.{drop}", "+0 refused", "~0 refused"}, kDone),
                      of("an error that is discarded", 3,
                         {"ask", "Refused.{drop}", "+0 refused", "~0 refused"}, kDone)}}};
}

// Drop blocks beside field moves, `match take`, `match edit`, `replace` and `pop`: each block runs
// once, where its value is cleaned (ADR 0055, ADR 0056 rows 17 to 21, and ADR 0057 rows 19 to 22).
// beep shows what comes before the end of a scope.
[[nodiscard]] inline std::vector<FileProgram> drop_block_mixed_programs() {
    const auto with_marks = [](std::string_view program) {
        return std::format("{}struct Marks {{ g: Mark, v: Mark }}\n"
                           "fn hold(take m: Mark) {{ }}\n"
                           "fn beep() {{ }}\n{}",
                           kMarks, program);
    };
    const auto nothing = [] { return given({}); };
    return {
        {.program = with_marks("enum Item { held(Marks), idle }\n"
                               "fn f(early: bool) {\n"
                               "    let x = Item.held(Marks { g: Mark { id: 1 },"
                               " v: Mark { id: 2 } })\n"
                               "    match take x {\n"
                               "        .held(t) => {\n"
                               "            hold(take t.v)\n"
                               "            if early { return }\n"
                               "            beep()\n"
                               "        }\n"
                               "        .idle => {}\n"
                               "    }\n"
                               "}\n"),
         .runs = {file_run("a field moved out of a taken payload", given({boolean(false)}),
                           {"hold", "Mark.{drop}", "+0 m2", "~0 m2", "beep", "Mark.{drop}", "+1 m1",
                            "~1 m1"},
                           "nothing"),
                  file_run(
                      "a field moved out of a taken payload, then a return", given({boolean(true)}),
                      {"hold", "Mark.{drop}", "+0 m2", "~0 m2", "Mark.{drop}", "+1 m1", "~1 m1"},
                      "nothing")}},
        {.program = with_marks("fn f() {\n"
                               "    var x: Option<Mark> = .some(Mark { id: 1 })\n"
                               "    match edit x {\n"
                               "        .some(g) => {\n"
                               "            let old = replace(edit g, Mark { id: 2 })\n"
                               "            g = Mark { id: 3 }\n"
                               "        }\n"
                               "        .none => {}\n"
                               "    }\n"
                               "}\n"),
         .runs = {file_run("a payload replaced and then overwritten", nothing(),
                           {"Mark.{drop}", "+0 m2", "~0 m2", "Mark.{drop}", "+1 m1", "~1 m1",
                            "Mark.{drop}", "+2 m3", "~2 m3"},
                           "nothing")}},
        {.program = with_marks("enum Bad { bad }\n"
                               "fn make(fails: bool) -> usize throws(Bad) {\n"
                               "    if fails { throw .bad }\n"
                               "    return 3\n"
                               "}\n"
                               "fn f(fails: bool) throws(Bad) {\n"
                               "    var t = Marks { g: Mark { id: 1 }, v: Mark { id: 2 } }\n"
                               "    hold(take t.v)\n"
                               "    t.v = Mark { id: make(fails)? }\n"
                               "}\n"),
         .runs = {file_run("a moved field whose refill fails", given({boolean(true)}),
                           {"hold", "Mark.{drop}", "+0 m2", "~0 m2", "make", "Mark.{drop}", "+1 m1",
                            "~1 m1"},
                           "case 1(case 0)"),
                  file_run("a moved field that is refilled", given({boolean(false)}),
                           {"hold", "Mark.{drop}", "+0 m2", "~0 m2", "make", "Mark.{drop}", "+1 m3",
                            "~1 m3", "Mark.{drop}", "+2 m1", "~2 m1"},
                           kDone)}},
        {.program = with_marks("enum Slot { held(Mark), idle }\n"
                               "fn f() throws(AllocError) {\n"
                               "    var v: Vec<Slot> = Vec.new()\n"
                               "    v.push(.held(Mark { id: 1 }))?\n"
                               "    v.push(.idle)?\n"
                               "    v.push(.held(Mark { id: 3 }))?\n"
                               "    match v.pop() {\n"
                               "        .some(.held(g)) => beep()\n"
                               "        _ => {}\n"
                               "    }\n"
                               "}\n"),
         .runs = {file_run(
             "a popped payload and the elements that stay", nothing(),
             {"allocated 0 provider 0 size 16 align 8", "allocated 1 provider 0 size 32 align 8",
              "released 0 provider 0 size 16 align 8", "allocated 2 provider 0 size 64 align 8",
              "released 1 provider 0 size 32 align 8", "beep", "Mark.{drop}", "+0 m3", "~0 m3",
              "Mark.{drop}", "+1 m1", "~1 m1", "released 2 provider 0 size 64 align 8"},
             kDone)}}};
}

// Each place where a value with a drop block is cleaned, by each way out.
[[nodiscard]] inline std::vector<Case> drop_block_matrix_cases() {
    std::vector<Case> all;
    for (const drop_block_matrix::Run& run : drop_block_matrix::runs()) {
        all.push_back({.name = run.name,
                       .source = std::format("{}{}", kFileHelpers, run.program),
                       .function = "main.f",
                       .arguments = given({number(run.how)}),
                       .script = {.failing_allocations = run.failing_allocations},
                       .expected_end = std::string{run.end},
                       .expected_events = run.events,
                       .expected_storage = {}});
    }
    return all;
}

// The blocks of two Vec, which are released where their owners end: old, then v.
inline constexpr std::string_view kReplacedVec{"fn mark() { }\n"
                                               "fn f() throws(AllocError) {\n"
                                               "    var v: Vec<u8> = Vec.new()\n"
                                               "    v.push(1)?\n"
                                               "    var n: Vec<u8> = Vec.new()\n"
                                               "    n.push(2)?\n"
                                               "    let old = replace(edit v, take n)\n"
                                               "    mark()\n"
                                               "    assert(old[0] == 1 && v[0] == 2)\n"
                                               "}\n"};

inline constexpr std::string_view kReplacedCopies{
    "const pair: [u8; 2] = [3, 4]\n"
    "fn swap(edit a: u8, take b: u8) -> u8 => replace(edit a, b)\n"
    "fn f() {\n"
    "    var a: u8 = 1\n"
    "    let old = swap(edit a, 2)\n"
    "    assert(old == 1 && a == 2)\n"
    "    let same = replace(edit a, a + 1)\n"
    "    assert(same == 2 && a == 3)\n"
    "    let kept = replace(edit a, a)\n"
    "    assert(kept == 3 && a == 3)\n"
    "    var b: [u8; 2] = [1, 2]\n"
    "    let was = replace(edit b, pair)\n"
    "    assert(was[0] == 1 && was[1] == 2 && b[0] == 3 && b[1] == 4)\n"
    "}\n"};

inline constexpr std::string_view kOwnReplace{"fn replace(a: u8, b: u8) -> u8 => a - b\n"
                                              "fn f() { assert(replace(9, 4) == 5) }\n"};

inline constexpr std::string_view kReplacedVoid{
    "struct S { v: void }\n"
    "fn mark() { }\n"
    "fn last() { }\n"
    "fn param(edit a: void, take b: void) { _ = replace(edit a, b) }\n"
    "fn field(edit s: S) { replace(edit s.v, mark()) }\n"
    "fn f() {\n"
    "    var a: void = mark()\n"
    "    let old = replace(edit a, last())\n"
    "    param(edit a, mark())\n"
    "    var s = S { v: mark() }\n"
    "    field(edit s)\n"
    "}\n"};

[[nodiscard]] inline std::vector<Case> replace_cases() {
    std::vector<Case> all;
    all.push_back(scalar_case("blocks of a Vec", kReplacedVec, "main.f", {}, kDone,
                              {"called main.f", "allocated 0 provider 0 size 1 align 1",
                               "allocated 1 provider 0 size 1 align 1", "called main.mark",
                               "released 0 provider 0 size 1 align 1",
                               "released 1 provider 0 size 1 align 1"}));
    all.push_back(scalar_case("Copy values", kReplacedCopies, "main.f", {}, "nothing",
                              {"called main.f", "called main.swap"}));
    all.push_back(scalar_case("void values", kReplacedVoid, "main.f", {}, "nothing",
                              {"called main.f", "called main.mark", "called main.last",
                               "called main.mark", "called main.param", "called main.mark",
                               "called main.field", "called main.mark"}));
    all.push_back(scalar_case("a replace of the program", kOwnReplace, "main.f", {}, "nothing",
                              {"called main.f", "called main.replace"}));
    return all;
}

// ----- The programs that the comparison is tried on -----

inline constexpr std::string_view kControl{"fn a(n: u8) -> u8 { return n }\n"
                                           "fn b(n: u8) -> u8 { return n / 3 }\n"
                                           "fn f(n: u8) -> u8 { return a(n) / b(n) }\n"};
inline constexpr std::string_view kControlTrap{"fn f(n: u8) -> u8 { return n / 3 }\n"
                                               "fn g(n: u8) -> u8 { return n + 255 }\n"};

[[nodiscard]] inline std::vector<Case> control_cases() {
    return {scalar_case("control", kControl, "main.f", {number(9)}, "3",
                        {"called main.f", "called main.a", "called main.b"}),
            leaf_case("control trap", kControlTrap, "main.g", {number(9)},
                      "trap overflow at main.nex:2:28-2:35")};
}

// ----- The traps of a main -----

// Every kind of trap that native code has, from a main, whose arguments the optimizer knows. The
// kind that is left, no capacity, needs a Vec.
[[nodiscard]] inline std::vector<Case> main_trap_cases() {
    const auto row = [](std::string_view kind, std::string_view callee, std::string_view source,
                        std::string_view end) {
        return memory_case(kind, source, "main.main", none, end,
                           {.called = {"main", callee}, .storage = {}});
    };
    return {row("overflow", "next",
                "fn next(x: u8) -> u8 { return x + 1 }\n"
                "fn main() { _ = next(255) }\n",
                "trap overflow at main.nex:1:31-1:36"),
            row("zero divisor", "over",
                "fn over(x: u8, y: u8) -> u8 { return x / y }\n"
                "fn main() { _ = over(1, 0) }\n",
                "trap zero divisor at main.nex:1:38-1:43"),
            row("index", "at",
                "fn at(v: View<u8>, i: usize) -> u8 { return v[i] }\n"
                "fn main() { _ = at([1, 2], 2) }\n",
                "trap index at main.nex:1:45-1:49"),
            row("range", "tail",
                "fn tail(v: View<u8>, i: usize) -> View<u8> { return v[i..] }\n"
                "fn main() { _ = tail([1, 2], 3) }\n",
                "trap range at main.nex:1:53-1:59"),
            row("assertion", "need",
                "fn need(ok: bool) { assert(ok) }\n"
                "fn main() { need(false) }\n",
                "trap assertion at main.nex:1:21-1:31")};
}

// ----- Vec -----

inline constexpr std::string_view kVecs{"import std.fs.{File, IoError}\n"
                                        "struct P { a: u8, b: u32 }\n"
                                        "struct Gap { gap: void }\n"
                                        "struct Holder { bytes: Vec<u8> }\n"
                                        "fn size(v: Vec<u8>) -> usize { return v.len }\n"
                                        "fn at(v: Vec<u8>, i: usize) -> u8 {\n"
                                        "    return v[i]\n"
                                        "}\n"
                                        "fn put(edit v: Vec<u8>, i: usize, x: u8) { v[i] = x }\n"
                                        "fn part(v: Vec<u8>) -> u8 {\n"
                                        "    let s: View<u8> = v\n"
                                        "    return s[1]\n"
                                        "}\n"
                                        "fn cut(v: Vec<u8>) -> usize { return v[1..].len }\n"
                                        "fn pair(v: Vec<P>) -> u32 { return v[1].b }\n"
                                        "fn gaps(v: Vec<Gap>) -> usize { return v.len }\n"
                                        "fn empty() -> usize {\n"
                                        "    let v: Vec<u8> = Vec.new()\n"
                                        "    return v.len\n"
                                        "}\n"
                                        "fn consume(take v: Vec<u8>) {}\n"
                                        "fn rows(take v: Vec<Vec<u16>>) {}\n"
                                        "fn chosen(take v: Vec<u8>) {\n"
                                        "    let o: Option<Vec<u8>> = .some(v)\n"
                                        "}\n"
                                        "fn held(take v: Vec<u8>) -> usize {\n"
                                        "    let h = Holder { bytes: v }\n"
                                        "    return h.bytes.len\n"
                                        "}\n"
                                        "fn back(take v: Vec<u8>) -> Vec<u8> { return v }\n"
                                        "fn file(name: str) throws(IoError) {\n"
                                        "    let v: Vec<u8> = Vec.new()\n"
                                        "    let f = File.open(name)?\n"
                                        "}\n"};

// A Vec of bytes of the provider, with room for that many more.
[[nodiscard]] inline Value byte_vec(const std::vector<std::uint64_t>& of, std::uint64_t spare = 0,
                                    std::uint32_t provider = 0) {
    std::vector<Value> elements;
    elements.reserve(of.size());
    for (const std::uint64_t byte : of) {
        elements.push_back(number(byte));
    }
    Value made = ir::eval::vec(0, std::move(elements), spare);
    std::get<ir::eval::FakeVec>(made.data).provider = provider;
    return made;
}

[[nodiscard]] inline std::vector<Case> vec_access_cases() {
    const auto of = [](std::string_view name, std::string_view function, Arguments arguments,
                       std::string_view end, Strings storage = {}, const Events& more = {}) {
        Case made = memory_case(name, kVecs, function, std::move(arguments), end,
                                {.called = {function.substr(std::string_view{"main."}.size())},
                                 .storage = std::move(storage)});
        made.expected_events.append_range(more);
        return made;
    };
    const auto lent_bytes = [](std::uint64_t index) -> Arguments {
        return [index] { return std::vector{lent(byte_vec({10, 20, 30}, 1)), number(index)}; };
    };
    const auto bytes = [] { return std::vector{lent(byte_vec({10, 20, 30}, 1))}; };
    const auto taken = [](std::uint32_t provider) -> Arguments {
        return [provider] { return std::vector{byte_vec({1, 2}, 2, provider)}; };
    };
    const std::string three{"vec [10, 20, 30] capacity 4 provider 0"};
    const std::string released{"released 0 provider 0 size 4 align 1"};
    const auto pairs = [] {
        return std::vector{lent(
            ir::eval::vec(0, {parts({number(1), number(100)}), parts({number(2), number(200)})}))};
    };
    const auto gaps = [] { return std::vector{lent(ir::eval::vec(0, {parts({}), parts({})}, 3))}; };
    const auto rows = [] {
        Value second = ir::eval::vec(2, {number(2), number(3)});
        std::get<ir::eval::FakeVec>(second.data).provider = 2;
        Value outer = ir::eval::vec(0, {ir::eval::vec(1, {number(1)}), second});
        std::get<ir::eval::FakeVec>(outer.data).provider = 1;
        return std::vector{outer};
    };
    Case opened = of("a File after a Vec", "main.file", given_text("a"), "case 0", {},
                     {"opened 0 a", "cleaned 0 a"});
    return {
        of("the length", "main.size", bytes, "3", {three}),
        of("an element", "main.at", lent_bytes(2), "30", {three}),
        of("past the length, inside the room", "main.at", lent_bytes(3),
           "trap index at main.nex:7:12-7:16"),
        of("an assignment", "main.put",
           [] { return std::vector{lent(byte_vec({10, 20, 30}, 1)), number(1), number(7)}; },
           "nothing", {"vec [10, 7, 30] capacity 4 provider 0"}),
        of("a view of it", "main.part", bytes, "20", {three}),
        of("a slice of it", "main.cut", bytes, "2", {three}),
        of("a field of an element", "main.pair", pairs, "200",
           {"vec [[1, 100], [2, 200]] capacity 2 provider 0"}),
        of("elements of size zero", "main.gaps", gaps, "2", {"vec [[], []] capacity 5 provider 0"}),
        of("an empty one that is made", "main.empty", none, "0"),
        of("a drop", "main.consume", taken(0), "nothing", {}, {released}),
        of("a drop through another provider", "main.consume", taken(2), "nothing", {},
           {"released 0 provider 2 size 4 align 1"}),
        of("elements before their block", "main.rows", rows, "nothing", {},
           {"released 2 provider 2 size 4 align 2", "released 1 provider 0 size 2 align 2",
            "released 0 provider 1 size 64 align 8"}),
        of("a drop of an Option", "main.chosen", taken(0), "nothing", {}, {released}),
        of("a drop of a struct", "main.held", taken(0), "2", {}, {released}),
        of("a Vec that is given back", "main.back", taken(1), "vec [1, 2] capacity 4 provider 1"),
        std::move(opened)};
}

// ----- clone, insert, remove, extend and pop -----

// [u8; 0] is an element of size zero. It is not Copy, and the one Copy type of size zero, void, is
// not lowered in a Vec, so no clone or extend has such elements.
inline constexpr std::string_view kChanges{
    "fn insert(edit v: Vec<u8>, i: usize, x: u8) throws(AllocError) {\n"
    "    v.insert(i, x)?\n"
    "}\n"
    "fn remove(edit v: Vec<u8>, i: usize) -> u8 {\n"
    "    return v.remove(i)\n"
    "}\n"
    "fn pop(edit v: Vec<u8>) -> Option<u8> => v.pop()\n"
    "fn extend(edit v: Vec<u8>, more: View<u8>) throws(AllocError) { v.extend(more)? }\n"
    "fn clone(v: Vec<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {\n"
    "    return v.clone(mem)?\n"
    "}\n"
    "fn wide(v: Vec<u32>, mem: Allocator) -> Vec<u32> throws(AllocError) {\n"
    "    return v.clone(mem)?\n"
    "}\n"
    "struct P { a: u8, b: u32 }\n"
    "fn pairs(edit v: Vec<P>, take p: P) throws(AllocError) { v.insert(1, take p)? }\n"
    "fn first(edit v: Vec<P>) -> P { return v.remove(0) }\n"
    "fn group(edit v: Vec<Vec<u8>>, take one: Vec<u8>) throws(AllocError) {\n"
    "    v.insert(0, take one)?\n"
    "}\n"
    "fn ungroup(edit v: Vec<Vec<u8>>, i: usize) -> Vec<u8> { return v.remove(i) }\n"
    "fn gap(edit v: Vec<[u8; 0]>, i: usize, take g: [u8; 0]) throws(AllocError) {\n"
    "    v.insert(i, take g)?\n"
    "}\n"
    "fn ungap(edit v: Vec<[u8; 0]>, i: usize) -> [u8; 0] { return v.remove(i) }\n"
    "fn last_gap(edit v: Vec<[u8; 0]>) -> Option<[u8; 0]> => v.pop()\n"
    "fn drop_last(edit rows: Vec<Vec<u8>>) { _ = rows.pop() }\n"};

[[nodiscard]] inline std::vector<Case> vec_change_cases() {
    const auto of = [](std::string_view name, std::string_view function, Arguments arguments,
                       std::string_view end, Strings storage = {}, const Events& more = {}) {
        Case made = memory_case(name, kChanges, function, std::move(arguments), end,
                                {.called = {function.substr(std::string_view{"main."}.size())},
                                 .storage = std::move(storage)});
        made.expected_events.append_range(more);
        return made;
    };
    constexpr std::string_view kFailed{"case 1(case 0)"};
    const auto failing = [](Case made) {
        made.script.failing_allocations = {0};
        return made;
    };
    // Room for one more.
    const auto room = [](std::uint64_t index) -> Arguments {
        return [index] {
            return std::vector{lent(byte_vec({10, 20, 30}, 1)), number(index), number(7)};
        };
    };
    const auto full = [](std::uint64_t index) -> Arguments {
        return [index] { return std::vector{lent(byte_vec({10, 20})), number(index), number(7)}; };
    };
    const auto at = [](std::uint64_t index) -> Arguments {
        return [index] { return std::vector{lent(byte_vec({10, 20, 30}, 1)), number(index)}; };
    };
    const auto bare = [](std::uint64_t spare) -> Arguments {
        return [spare] { return std::vector{lent(byte_vec({}, spare))}; };
    };
    const auto extended = [](const std::vector<std::uint64_t>& held, std::uint64_t spare,
                             const std::vector<std::uint64_t>& more) -> Arguments {
        return [held = held, spare, more = more] {
            return std::vector{lent(byte_vec(held, spare)), viewed(more)};
        };
    };
    const auto cloned = [](const std::vector<std::uint64_t>& held) -> Arguments {
        return [held = held] {
            return std::vector{lent(byte_vec(held, 3)), lent(ir::eval::allocator(2))};
        };
    };
    const auto pair = [](std::uint64_t a, std::uint64_t b) {
        return parts({number(a), number(b)});
    };
    const auto two_pairs = [pair] { return ir::eval::vec(0, {pair(1, 100), pair(2, 200)}); };
    const auto one_group = [] { return ir::eval::vec(0, {ir::eval::vec(1, {number(1)})}); };
    const auto groups = [] {
        return std::vector{lent(ir::eval::vec(0, {ir::eval::vec(1, {number(1)}),
                                                  ir::eval::vec(2, {number(2), number(3)})})),
                           number(0)};
    };
    const auto gap = [] { return parts({}); };
    const auto two_gaps = [gap] { return ir::eval::vec(0, {gap(), gap()}); };
    const auto at_gap = [two_gaps, gap](std::uint64_t index) -> Arguments {
        return
            [two_gaps, gap, index] { return std::vector{lent(two_gaps()), number(index), gap()}; };
    };
    // Each row has a block of its own provider.
    const auto two_rows = [] {
        Value first = ir::eval::vec(1, {number(1)});
        std::get<ir::eval::FakeVec>(first.data).provider = 1;
        Value second = ir::eval::vec(2, {number(2), number(3)});
        std::get<ir::eval::FakeVec>(second.data).provider = 2;
        return std::vector{lent(ir::eval::vec(0, {first, second}))};
    };
    const std::string two{"vec [10, 20] capacity 2 provider 0"};
    const Events grown{"allocated 1 provider 0 size 4 align 1",
                       "released 0 provider 0 size 2 align 1"};
    return {
        of("insert first", "main.insert", room(0), kDone,
           {"vec [7, 10, 20, 30] capacity 4 provider 0"}),
        of("insert in the middle", "main.insert", room(1), kDone,
           {"vec [10, 7, 20, 30] capacity 4 provider 0"}),
        of("insert behind the last", "main.insert", room(3), kDone,
           {"vec [10, 20, 30, 7] capacity 4 provider 0"}),
        of("insert past the length", "main.insert", room(4), "trap index at main.nex:2:5-2:19"),
        of("insert that grows", "main.insert", full(1), kDone,
           {"vec [10, 7, 20] capacity 4 provider 0"}, grown),
        of("insert past the length of a full one", "main.insert", full(3),
           "trap index at main.nex:2:5-2:19"),
        failing(of("insert without memory", "main.insert", full(1), kFailed, {two})),
        of("remove first", "main.remove", at(0), "10", {"vec [20, 30] capacity 4 provider 0"}),
        of("remove in the middle", "main.remove", at(1), "20",
           {"vec [10, 30] capacity 4 provider 0"}),
        of("remove last", "main.remove", at(2), "30", {"vec [10, 20] capacity 4 provider 0"}),
        of("remove at the length", "main.remove", at(3), "trap index at main.nex:5:12-5:23"),
        of("pop", "main.pop", [] { return std::vector{lent(byte_vec({10, 20, 30}, 1))}; },
           "case 0(30)", {"vec [10, 20] capacity 4 provider 0"}),
        of("pop of an empty one", "main.pop", bare(2), "case 1", {"vec [] capacity 2 provider 0"}),
        of("extend that grows", "main.extend", extended({10}, 0, {1, 2, 3}), kDone,
           {"vec [10, 1, 2, 3] capacity 4 provider 0", "[1, 2, 3]"},
           {"allocated 1 provider 0 size 4 align 1", "released 0 provider 0 size 1 align 1"}),
        of("extend within the room", "main.extend", extended({10}, 2, {1, 2}), kDone,
           {"vec [10, 1, 2] capacity 3 provider 0", "[1, 2]"}),
        of("extend by nothing", "main.extend", extended({}, 0, {}), kDone,
           {"vec [] capacity 0 provider 0", "[]"}),
        failing(of("extend without memory", "main.extend", extended({10}, 0, {1}), kFailed,
                   {"vec [10] capacity 1 provider 0", "[1]"})),
        of("clone", "main.clone", cloned({7, 8}), "case 0(vec [7, 8] capacity 2 provider 2)",
           {"vec [7, 8] capacity 5 provider 0", "allocator 2"},
           {"allocated 1 provider 2 size 2 align 1"}),
        of("clone of an empty one", "main.clone", cloned({}),
           "case 0(vec [] capacity 0 provider 2)", {"vec [] capacity 3 provider 0", "allocator 2"}),
        failing(of("clone without memory", "main.clone", cloned({7, 8}), kFailed,
                   {"vec [7, 8] capacity 5 provider 0", "allocator 2"})),
        of("clone of a wider element", "main.wide",
           [] {
               return std::vector{lent(ir::eval::vec(0, {number(5), number(6)})),
                                  lent(ir::eval::allocator(1))};
           },
           "case 0(vec [5, 6] capacity 2 provider 1)",
           {"vec [5, 6] capacity 2 provider 0", "allocator 1"},
           {"allocated 1 provider 1 size 8 align 4"}),
        of("insert of a struct", "main.pairs",
           [two_pairs, pair] { return std::vector{lent(two_pairs()), pair(3, 300)}; }, kDone,
           {"vec [[1, 100], [3, 300], [2, 200]] capacity 4 provider 0"},
           {"allocated 1 provider 0 size 32 align 4", "released 0 provider 0 size 16 align 4"}),
        of("remove of a struct", "main.first",
           [two_pairs] { return std::vector{lent(two_pairs())}; }, "[1, 100]",
           {"vec [[2, 200]] capacity 2 provider 0"}),
        of("insert of an owner", "main.group",
           [one_group] { return std::vector{lent(one_group()), byte_vec({9})}; }, kDone,
           {"vec [vec [9] capacity 1 provider 0, vec [1] capacity 1 provider 0] capacity 2 "
            "provider 0"},
           {"allocated 3 provider 0 size 64 align 8", "released 0 provider 0 size 32 align 8"}),
        failing(of("insert of an owner without memory", "main.group",
                   [one_group] { return std::vector{lent(one_group()), byte_vec({9})}; }, kFailed,
                   {"vec [vec [1] capacity 1 provider 0] capacity 1 provider 0"},
                   {"released 2 provider 0 size 1 align 1"})),
        of("remove of an owner", "main.ungroup", groups, "vec [1] capacity 1 provider 0",
           {"vec [vec [2, 3] capacity 2 provider 0] capacity 2 provider 0"}),
        of("insert of size zero", "main.gap", at_gap(1), kDone,
           {"vec [[], [], []] capacity 4 provider 0"}),
        of("insert of size zero past the length", "main.gap", at_gap(3),
           "trap index at main.nex:23:5-23:24"),
        of("remove of size zero", "main.ungap",
           [two_gaps] { return std::vector{lent(two_gaps()), number(1)}; }, "[]",
           {"vec [[]] capacity 2 provider 0"}),
        of(
            "remove of size zero at the length", "main.ungap",
            [two_gaps] { return std::vector{lent(two_gaps()), number(2)}; },
            "trap index at main.nex:25:62-25:73"),
        of("pop of size zero", "main.last_gap",
           [two_gaps] { return std::vector{lent(two_gaps())}; }, "case 0([])",
           {"vec [[]] capacity 2 provider 0"}),
        of("a popped owner that is not kept", "main.drop_last", two_rows, "nothing",
           {"vec [vec [1] capacity 1 provider 1] capacity 2 provider 0"},
           {"released 2 provider 2 size 2 align 1"}),
        of("a pop of no owner", "main.drop_last",
           [] { return std::vector{lent(ir::eval::vec(0))}; }, "nothing",
           {"vec [] capacity 0 provider 0"})};
}

// ----- Each request for memory of a Vec fails in turn, with two providers -----

inline constexpr std::string_view kProviders{
    "fn assigned(mem: Allocator, other: Allocator) throws(AllocError) {\n"
    "    var v: Vec<u8> = Vec.new_in(mem)\n"
    "    v.push(1)?\n"
    "    var w: Vec<u8> = Vec.new_in(other)\n"
    "    w.push(2)?\n"
    "    v = w\n"
    "}\n"
    "fn cloned(mem: Allocator, other: Allocator) throws(AllocError) {\n"
    "    var v: Vec<u32> = Vec.new_in(mem)\n"
    "    v.push(1)?\n"
    "    let w = v.clone(other)?\n"
    "    let x = w.clone(w.allocator())?\n"
    "}\n"
    "fn nested(mem: Allocator, other: Allocator) throws(AllocError) {\n"
    "    var rows: Vec<Vec<u8>> = Vec.new_in(mem)\n"
    "    var row: Vec<u8> = Vec.new_in(other)\n"
    "    row.push(7)?\n"
    "    rows.push(take row)?\n"
    "    var more: Vec<u8> = Vec.new_in(mem)\n"
    "    more.push(8)?\n"
    "    rows.insert(0, take more)?\n"
    "    _ = rows.remove(1)\n"
    "}\n"
    "fn build(mem: Allocator) -> Vec<u8> throws(AllocError) {\n"
    "    var out: Vec<u8> = Vec.new_in(mem)\n"
    "    out.push(1)?\n"
    "    return out\n"
    "}\n"
    "fn early(mem: Allocator, other: Allocator) throws(AllocError) {\n"
    "    let held = build(mem)?\n"
    "    let more = build(other)?\n"
    "    var all: Vec<u8> = Vec.new_in(mem)\n"
    "    all.extend(held)?\n"
    "    all.extend(more)?\n"
    "    let last = all.pop()\n"
    "}\n"};

// Every block is made and released in the run. A run without failing is the first of each function,
// and then one for each request that it makes.
[[nodiscard]] inline std::vector<Case> vec_failure_cases() {
    const auto run = [](std::string_view function, std::optional<std::uint32_t> failing,
                        const std::vector<std::string_view>& events) {
        const std::string_view short_name = function.substr(std::string_view{"main."}.size());
        const std::string name = failing ? std::format("{}, request {} fails", short_name, *failing)
                                         : std::string{short_name};
        Case made = memory_case(
            name, kProviders, function,
            [] { return std::vector{lent(ir::eval::allocator(1)), lent(ir::eval::allocator(2))}; },
            failing ? "case 1(case 0)" : kDone,
            {.called = {short_name}, .storage = {"allocator 1", "allocator 2"}});
        if (failing) {
            made.script.failing_allocations = {*failing};
        }
        for (const std::string_view event : events) {
            made.expected_events.emplace_back(event);
        }
        return made;
    };
    constexpr std::string_view kBuild{"called main.build"};
    return {run("main.assigned", {},
                {"allocated 0 provider 1 size 1 align 1", "allocated 1 provider 2 size 1 align 1",
                 "released 0 provider 1 size 1 align 1", "released 1 provider 2 size 1 align 1"}),
            run("main.assigned", 0, {}),
            run("main.assigned", 1,
                {"allocated 0 provider 1 size 1 align 1", "released 0 provider 1 size 1 align 1"}),
            run("main.cloned", {},
                {"allocated 0 provider 1 size 4 align 4", "allocated 1 provider 2 size 4 align 4",
                 "allocated 2 provider 2 size 4 align 4", "released 2 provider 2 size 4 align 4",
                 "released 1 provider 2 size 4 align 4", "released 0 provider 1 size 4 align 4"}),
            run("main.cloned", 0, {}),
            run("main.cloned", 1,
                {"allocated 0 provider 1 size 4 align 4", "released 0 provider 1 size 4 align 4"}),
            run("main.cloned", 2,
                {"allocated 0 provider 1 size 4 align 4", "allocated 1 provider 2 size 4 align 4",
                 "released 1 provider 2 size 4 align 4", "released 0 provider 1 size 4 align 4"}),
            run("main.nested", {},
                {"allocated 0 provider 2 size 1 align 1", "allocated 1 provider 1 size 32 align 8",
                 "allocated 2 provider 1 size 1 align 1", "allocated 3 provider 1 size 64 align 8",
                 "released 1 provider 1 size 32 align 8", "released 0 provider 2 size 1 align 1",
                 "released 2 provider 1 size 1 align 1", "released 3 provider 1 size 64 align 8"}),
            run("main.nested", 0, {}),
            run("main.nested", 1,
                {"allocated 0 provider 2 size 1 align 1", "released 0 provider 2 size 1 align 1"}),
            run("main.nested", 2,
                {"allocated 0 provider 2 size 1 align 1", "allocated 1 provider 1 size 32 align 8",
                 "released 0 provider 2 size 1 align 1", "released 1 provider 1 size 32 align 8"}),
            // The insert cleans up the value that it took.
            run("main.nested", 3,
                {"allocated 0 provider 2 size 1 align 1", "allocated 1 provider 1 size 32 align 8",
                 "allocated 2 provider 1 size 1 align 1", "released 2 provider 1 size 1 align 1",
                 "released 0 provider 2 size 1 align 1", "released 1 provider 1 size 32 align 8"}),
            run("main.early", {},
                {kBuild, "allocated 0 provider 1 size 1 align 1", kBuild,
                 "allocated 1 provider 2 size 1 align 1", "allocated 2 provider 1 size 1 align 1",
                 "allocated 3 provider 1 size 2 align 1", "released 2 provider 1 size 1 align 1",
                 "released 3 provider 1 size 2 align 1", "released 1 provider 2 size 1 align 1",
                 "released 0 provider 1 size 1 align 1"}),
            run("main.early", 0, {kBuild}),
            run("main.early", 1,
                {kBuild, "allocated 0 provider 1 size 1 align 1", kBuild,
                 "released 0 provider 1 size 1 align 1"}),
            run("main.early", 2,
                {kBuild, "allocated 0 provider 1 size 1 align 1", kBuild,
                 "allocated 1 provider 2 size 1 align 1", "released 1 provider 2 size 1 align 1",
                 "released 0 provider 1 size 1 align 1"}),
            run("main.early", 3,
                {kBuild, "allocated 0 provider 1 size 1 align 1", kBuild,
                 "allocated 1 provider 2 size 1 align 1", "allocated 2 provider 1 size 1 align 1",
                 "released 2 provider 1 size 1 align 1", "released 1 provider 2 size 1 align 1",
                 "released 0 provider 1 size 1 align 1"})};
}

}  // namespace nex::native::cases
