// Every test of tests/unit/lower_*_test.cpp, once: what a test of the lowering runs in the
// interpreter is run as native code too, or is out of scope with its reason, or the test runs no
// program. The programs here are copies of those of the tests that agree_cases.hpp has no case for,
// with the ends, calls and storages that the test expects. What a test leaves open, such as the
// other calls of a run, is worked out by hand from docs/reference.md.
#pragma once

#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "native/agree_cases.hpp"
#include "native/harness.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::native::slice9 {

using cases::boolean;
using cases::given;
using cases::kWide;
using cases::kWideBoundaries;
using cases::lent;
using cases::list;
using cases::minus;
using cases::none;
using cases::viewed;
using ir::eval::chosen;
using ir::eval::file;
using ir::eval::number;
using ir::eval::parts;
using ir::eval::store;
using ir::eval::text;
using ir::eval::Value;
using ir::eval::view_of;

// ----- Programs that are copied from a test -----

struct Run {
    std::string_view function;  // such as "main.f"
    Arguments arguments;
    std::string end;  // as Case::expected_end, or a trap as the tests write it: "trap index at
                      // 'v[i]'", with a source that the program has once
    // After the call of the function itself: each function that is entered, without its module, and
    // "cleaned ...", "allocated ..." and "released ..." as they are.
    std::vector<std::string_view> events;
    Strings storage;
    ir::eval::Script script;
};

// A test may have several.
struct Program {
    std::string_view test;
    std::string source;
    std::vector<Run> runs;
};

[[nodiscard]] inline Run on(std::string_view function, Arguments arguments, std::string end,
                            std::vector<std::string_view> events = {}, Strings storage = {}) {
    return {.function = function,
            .arguments = std::move(arguments),
            .end = std::move(end),
            .events = std::move(events),
            .storage = std::move(storage),
            .script = {}};
}

// The run in which one request for memory fails, counted from 0.
[[nodiscard]] inline Run failing_allocation(std::uint32_t request, Run run) {
    run.script.failing_allocations = {request};
    return run;
}

// "main.nex:2:12-2:17", for a place in one line. A column is one code point.
[[nodiscard]] inline std::string place_of(std::string_view source, std::size_t from,
                                          std::size_t size) {
    const std::string_view before = source.substr(0, from);
    const auto line = std::ranges::count(before, '\n') + 1;
    const auto points = [](std::string_view of) {
        return std::ranges::count_if(
            of, [](char byte) { return (static_cast<unsigned char>(byte) & 0xC0U) != 0x80U; });
    };
    const auto column = points(before.substr(before.rfind('\n') + 1)) + 1;
    return std::format("main.nex:{0}:{1}-{0}:{2}", line, column,
                       column + points(source.substr(from, size)));
}

// The end of a run with the place of a trap instead of its source.
[[nodiscard]] inline std::string placed(std::string_view source, const std::string& end) {
    const std::size_t quote = end.find(" at '");
    if (!end.starts_with("trap ") || quote == std::string::npos) {
        return end;
    }
    const std::size_t from = quote + 5;
    const std::string_view trapped = std::string_view{end}.substr(from, end.size() - from - 1);
    const std::size_t at = source.find(trapped);
    if (at == std::string_view::npos || at != source.rfind(trapped)) {
        return std::format("the program does not have '{}' once", trapped);
    }
    return std::format("{} at {}", end.substr(0, quote), place_of(source, at, trapped.size()));
}

[[nodiscard]] inline std::vector<Case> cases_of(const std::vector<Program>& programs) {
    std::vector<Case> all;
    for (const Program& of : programs) {
        for (const Run& run : of.runs) {
            Events events{std::format("called {}", run.function)};
            for (const std::string_view event : run.events) {
                events.push_back(event.starts_with("cleaned ") || event.starts_with("allocated ") ||
                                         event.starts_with("released ") ||
                                         event.starts_with("opened ")
                                     ? std::string{event}
                                     : std::format("called main.{}", event));
            }
            all.push_back({.name = std::string{of.test},
                           .source = of.source,
                           .function = run.function,
                           .arguments = run.arguments,
                           .script = run.script,
                           .expected_end = placed(of.source, run.end),
                           .expected_events = std::move(events),
                           .expected_storage = run.storage});
        }
    }
    return all;
}

// ----- Of lower_scalars_test.cpp -----

[[nodiscard]] inline std::vector<Program> scalar_programs() {
    return {{.test = "LowerScalars.Literals",
             .source = "fn f() -> i64 { return -9223372036854775808 }",
             .runs = {on("main.f", none, "-9223372036854775808")}},
            {.test = "LowerScalars.Literals",
             .source = "fn f() -> u64 { return 0xFFFF_FFFF_FFFF_FFFF }",
             .runs = {on("main.f", none, "18446744073709551615")}},
            {.test = "LowerScalars.Literals",
             .source = "fn f() -> i8 { return -(128) }",
             .runs = {on("main.f", none, "-128")}},
            {.test = "LowerScalars.Literals",
             .source = "fn f() -> bool { return (false) }",
             .runs = {on("main.f", none, "false")}},
            {.test = "LowerScalars.Literals",
             .source = R"(fn f() -> str { return "a\"\n" })",
             .runs = {on("main.f", none, "\"a\"\n\"")}},
            {.test = "LowerScalars.EachArithmeticOperator",
             .source = "fn f(a: i32, b: i32) -> i32 { return a * b - a / b + a % b }",
             .runs = {on("main.f", given({minus(7), number(2)}), "-12")}},
            {.test = "LowerScalars.EachArithmeticOperator",
             .source = "fn f(a: i32) -> i32 { return -a }",
             .runs = {on("main.f", given({number(7)}), "-7")}},
            {.test = "LowerScalars.EachComparison",
             .source = "fn f(a: i8, b: i8) -> u8 {\n"
                       "    var bits: u8 = 0\n"
                       "    if a == b { bits += 1 }\n"
                       "    if a != b { bits += 2 }\n"
                       "    if a < b { bits += 4 }\n"
                       "    if a <= b { bits += 8 }\n"
                       "    if a > b { bits += 16 }\n"
                       "    if a >= b { bits += 32 }\n"
                       "    return bits\n"
                       "}\n"
                       "fn same(a: bool, b: bool) -> bool { return a == b }\n",
             .runs = {on("main.f", given({minus(1), number(1)}), "14"),
                      on("main.f", given({number(1), number(1)}), "41"),
                      on("main.f", given({number(1), minus(1)}), "50"),
                      on("main.same", given({boolean(true), boolean(false)}), "false")}},
            {.test = "LowerScalars.ConversionsKeepTheValue",
             .source = "fn f(a: i8, b: u8) -> i64 { return i64(a) + i64(i16(b)) }",
             .runs = {on("main.f", given({minus(128), number(255)}), "127")}},
            {.test = "LowerScalars.ConversionsKeepTheValue",
             .source = "fn f(a: u8) -> u8 { return u8(a) }",
             .runs = {on("main.f", given({number(9)}), "9")}},
            {.test = "LowerScalars.AConversionOfALiteralAndOfAnUntypedConstant",
             .source = "const step = 300\n"
                       "fn f() -> u64 { return u64(5) + u64(u16(step)) + u64(step) }",
             .runs = {on("main.f", none, "605")}},
            {.test = "LowerScalars.OverflowTrapsAtTheOperation",
             .source = "fn f() {\n    let x: u8 = 200 + 100\n}",
             .runs = {on("main.f", none, "trap overflow at '200 + 100'")}},
            {.test = "LowerScalars.OverflowTrapsAtTheOperation",
             .source = "fn f(a: u8) -> u8 { return 1 + (a - 1) }",
             .runs = {on("main.f", given({number(0)}), "trap overflow at 'a - 1'")}},
            {.test = "LowerScalars.OverflowTrapsAtTheOperation",
             .source = "fn f(a: i16) -> i16 { return a * 2 }",
             .runs = {on("main.f", given({number(16'385)}), "trap overflow at 'a * 2'")}},
            {.test = "LowerScalars.OverflowTrapsAtTheOperation",
             .source = "fn f(a: i8) -> i8 { return -a }",
             .runs = {on("main.f", given({minus(128)}), "trap overflow at '-a'")}},
            {.test = "LowerScalars.OverflowTrapsAtTheOperation",
             .source = "fn f(a: u8) {\n    var x = a\n    x += 1\n}",
             .runs = {on("main.f", given({number(255)}), "trap overflow at 'x += 1'")}},
            {.test = "LowerScalars.AssertTrapsWhenItIsFalse",
             .source = "fn f(a: u8) -> u8 {\n    assert(a > 1)\n    return a\n}",
             .runs = {on("main.f", given({number(2)}), "2"),
                      on("main.f", given({number(1)}), "trap assertion at 'assert(a > 1)'")}}};
}

// ----- Control flow and calls -----

[[nodiscard]] inline std::vector<Program> control_programs() {
    return {
        {.test = "LowerScalars.TheRightOperandRunsOnlyWhereItDecides",
         .source = "fn both(a: u8) -> bool { return a != 0 && 10 / a > 1 }\n"
                   "fn either(a: u8) -> bool { return a == 0 || 10 / a > 1 }\n"
                   "fn branch(a: u8) -> u8 {\n"
                   "    if !(a == 0 || 10 / a > 1) { return 1 } else { return 2 }\n"
                   "}\n",
         .runs = {on("main.both", given({number(0)}), "false"),
                  on("main.both", given({number(5)}), "true"),
                  on("main.both", given({number(10)}), "false"),
                  on("main.either", given({number(0)}), "true"),
                  on("main.either", given({number(10)}), "false"),
                  on("main.branch", given({number(0)}), "2"),
                  on("main.branch", given({number(10)}), "1")}},
        {.test = "LowerScalars.WhatIsOnNoPathIsUnreachable",
         .source = "fn arm(a: View<u8>, x: Option<u8>) -> u8 {\n"
                   "    match x {\n"
                   "        _ => {},\n"
                   "        .none => { a[0] = 3 }\n"
                   "    }\n"
                   "    return a[0]\n"
                   "}\n"
                   "fn thrown(a: View<u8>) throws(bool) {\n"
                   "    throw true\n"
                   "    a[0] = 3\n"
                   "}\n",
         .runs = {on("main.arm", [] { return std::vector{viewed({8}), lent(chosen(1))}; }, "8", {},
                     {"[8]", "case 1"}),
                  on("main.thrown", [] { return std::vector{viewed({8})}; }, "case 1(true)", {},
                     {"[8]"})}},
        {.test = "LowerScalars.WhatFollowsAReturnMovesNothing",
         .source = "import std.fs.{File}\n"
                   "fn f(a: View<u8>, take one: File, flag: bool) {\n"
                   "    var held = one\n"
                   "    if flag { return }\n"
                   "    return\n"
                   "    a[0] = 3\n"
                   "    let moved = held\n"
                   "    held = moved\n"
                   "}\n",
         .runs = {on("main.f",
                     [] { return std::vector{viewed({8}), file(1, "a"), boolean(false)}; },
                     "nothing", {"cleaned 1 a"}, {"[8]"}),
                  on("main.f", [] { return std::vector{viewed({8}), file(1, "a"), boolean(true)}; },
                     "nothing", {"cleaned 1 a"}, {"[8]"})}},
        {.test = "LowerScalars.ElseIfTakesOneBranch",
         .source = "fn f(a: u8) -> u8 {\n"
                   "    var x: u8 = 0\n"
                   "    if a < 10 { x = 1 } else if a < 20 { x = 2 } else { x = 3 }\n"
                   "    return x\n"
                   "}\n",
         .runs = {on("main.f", given({number(9)}), "1"), on("main.f", given({number(10)}), "2"),
                  on("main.f", given({number(20)}), "3")}},
        {.test = "LowerScalars.NestedLoops",
         .source = "fn f(n: u32) -> u32 {\n"
                   "    var sum: u32 = 0\n"
                   "    for i in 0..n {\n"
                   "        for j in 0..i { sum += i * j }\n"
                   "    }\n"
                   "    return sum\n"
                   "}\n"
                   "fn first(n: u8) -> u8 {\n"
                   "    for i in 3..n { if i * i > 20 { return i } }\n"
                   "    return 0\n"
                   "}\n",
         .runs = {on("main.f", given({number(4)}), "11"), on("main.f", given({number(0)}), "0"),
                  on("main.first", given({number(9)}), "5"),
                  on("main.first", given({number(2)}), "0")}},
        {.test = "LowerScalars.ArgumentsRunFromTheLeftAndTheBoundsOnce",
         .source = "fn one() -> u8 { return 1 }\n"
                   "fn two() -> u8 { return 2 }\n"
                   "fn minus(a: u8, b: u8) -> u8 { return a - b }\n"
                   "fn f() -> u8 {\n"
                   "    var x = minus(two(), one())\n"
                   "    for _ in one()..two() { x += 5 }\n"
                   "    return x\n"
                   "}\n",
         .runs = {on("main.f", none, "6", {"two", "one", "minus", "one", "two"})}},
        {.test = "LowerScalars.AnEditParameterChangesTheVariableOfTheCaller",
         .source = "fn bump(edit x: u32, by: u32) { x += by }\n"
                   "fn twice(edit x: u32) {\n    bump(x, 1)\n    bump(x, x)\n}\n"
                   "fn f() -> u32 {\n    var a: u32 = 4\n    twice(a)\n    return a\n}\n",
         .runs = {on("main.f", none, "10", {"twice", "bump", "bump"})}},
        {.test = "LowerScalars.MethodsAndFieldDefaultsAreFunctions",
         .source = "interface Sized { fn size() -> usize }\n"
                   "impl Sized for str { fn size() -> usize { return self.len } }\n"
                   "struct Cell {\n"
                   "    item: u8 = 40 + 2\n"
                   "    static fn twice(n: u8) -> u8 { return n * 2 }\n"
                   "}\n"
                   "fn f(s: str) -> usize { return s.size() + usize(Cell.twice(3)) }\n",
         .runs = {on("main.f", given({text("nex")}), "9", {"str.size", "Cell.twice"}),
                  on("main.Cell.item", none, "42")}},
        {.test = "LowerScalars.AReceiverOfVoidIsLeftOut",
         .source = "interface I { fn v(x: u8) -> u8 }\n"
                   "impl I for void { fn v(x: u8) -> u8 { return x } }\n"
                   "fn nothing() { }\n"
                   "fn next() -> u8 { return 6 }\n"
                   "fn f() -> u8 { return nothing().v(next()) }\n"
                   "fn g() -> u8 { return assert(false).v(next()) }\n"
                   "fn h() -> u8 {\n    let n = nothing()\n    return n.v(next())\n}\n",
         .runs = {on("main.f", none, "6", {"nothing", "next", "void.v"}),
                  on("main.g", none, "trap assertion at 'assert(false)'"),
                  on("main.h", none, "6", {"nothing", "next", "void.v"})}},
        {.test = "LowerScalars.ArgumentsOfVoidAreLeftOut",
         .source = "fn nothing() { }\n"
                   "fn second(x: void, take y: u8) -> u8 { return y }\n"
                   "fn swap(z: u8, w: void) -> u8 {\n"
                   "    return second(w, z) + second(nothing(), 1)\n"
                   "}\n"
                   "fn f() -> u8 {\n    let q = nothing()\n    return swap(4, q)\n}\n",
         .runs = {on("main.f", none, "5", {"nothing", "swap", "second", "nothing", "second"})}},
        // Without the functions that have no IR yet, and the one that calls them.
        {.test = "LowerScalars.WhatHasNoIrYetIsReportedOnceForEachFunction",
         .source = "fn fine() -> u8 { return 3 }\n",
         .runs = {on("main.fine", none, "3")}}};
}

// ----- Indexes, ranges and views -----

inline constexpr std::string_view kGrid{"fn i(at: usize) -> usize { return at }\n"
                                        "fn j(at: usize) -> usize { return at }\n"
                                        "fn next() -> u8 { return 9 }\n"
                                        "fn get(a: [[u8; 2]; 2], x: usize, y: usize) -> u8 {\n"
                                        "    return a[i(x)][j(y)]\n"
                                        "}\n"
                                        "fn set(edit a: [[u8; 2]; 2], x: usize, y: usize) {\n"
                                        "    a[i(x)][j(y)] = next()\n"
                                        "}\n"};

[[nodiscard]] inline std::vector<Program> index_programs() {
    const auto view_with = [](const std::vector<std::uint64_t>& of,
                              const std::vector<std::uint64_t>& bounds) -> Arguments {
        return [of = of, bounds = bounds] {
            std::vector<Value> values{viewed(of)};
            for (const std::uint64_t bound : bounds) {
                values.push_back(number(bound));
            }
            return values;
        };
    };
    const auto grid_at = [](std::uint64_t x, std::uint64_t y) -> Arguments {
        return [x, y] {
            return std::vector{lent(parts({list({1, 2}), list({3, 4})})), number(x), number(y)};
        };
    };
    const Strings two{"[5, 6]"};
    const Strings three{"[5, 6, 7]"};
    const Strings four{"[5, 6, 7, 8]"};
    return {
        {.test = "LowerScalars.AnIndexIsCheckedAgainstTheLength",
         .source = "fn f(v: View<u8>, i: usize) -> u8 { return v[i] }",
         .runs = {on("main.f", view_with({5, 6, 7}, {2}), "7", {}, three),
                  on("main.f", view_with({5, 6, 7}, {3}), "trap index at 'v[i]'")}},
        {.test = "LowerScalars.BoundsFromTheEnd",
         .source = "fn at(v: View<u8>, n: usize) -> u8 { return v[^n] }\n"
                   "fn head(v: View<u8>, n: usize) -> usize { return v[..^n].len }\n"
                   "fn tail(v: View<u8>, n: usize) -> usize { return v[^n..].len }\n"
                   "fn mid(v: View<u8>, a: usize, b: usize) -> usize {\n"
                   "    return v[^a..^b].len\n"
                   "}\n",
         .runs = {on("main.at", view_with({5, 6}, {2}), "5", {}, two),
                  on("main.at", view_with({5, 6}, {9}), "trap index at 'v[^n]'"),
                  on("main.at", view_with({5, 6}, {0}), "trap index at 'v[^n]'"),
                  on("main.head", view_with({5, 6}, {2}), "0", {}, two),
                  on("main.head", view_with({5, 6}, {9}), "trap range at 'v[..^n]'"),
                  on("main.tail", view_with({5, 6}, {1}), "1", {}, two),
                  on("main.tail", view_with({5, 6}, {3}), "trap range at 'v[^n..]'"),
                  on("main.mid", view_with({5, 6}, {2, 1}), "1", {}, two),
                  on("main.mid", view_with({5, 6}, {1, 2}), "trap range at 'v[^a..^b]'"),
                  on("main.mid", view_with({5, 6}, {2, 3}), "trap range at 'v[^a..^b]'")}},
        {.test = "LowerScalars.ASubtractionFromALengthOverflows",
         .source = "fn f(v: View<u8>) -> u8 { return v[v.len - 9] }",
         .runs = {on("main.f", view_with({5, 6}, {}), "trap overflow at 'v.len - 9'")}},
        {.test = "LowerScalars.RangesOutsideTheLengthTrap",
         .source = "fn f(v: View<u8>, a: usize, b: usize) -> usize { return v[a..b].len }",
         .runs = {on("main.f", view_with({5, 6, 7}, {1, 3}), "2", {}, three),
                  on("main.f", view_with({5, 6, 7}, {3, 3}), "0", {}, three),
                  on("main.f", view_with({5, 6, 7}, {2, 1}), "trap range at 'v[a..b]'"),
                  on("main.f", view_with({5, 6, 7}, {1, 4}), "trap range at 'v[a..b]'")}},
        {.test = "LowerScalars.AViewPointsIntoTheStorageOfTheCaller",
         .source = "fn f(v: View<u8>) -> View<u8> {\n"
                   "    let rest = v[1..]\n"
                   "    return rest[..^1]\n"
                   "}\n"
                   "fn all(a: [u8; 4]) -> View<u8> { return a }\n",
         .runs = {on("main.f", view_with({5, 6, 7, 8}, {}), "view 2 in storage 0 at 1", {}, four),
                  on(
                      "main.all", [] { return std::vector{lent(list({5, 6, 7, 8}))}; },
                      "view 4 in storage 0 at 0", {}, four)}},
        {.test = "LowerScalars.AWriteThroughAnExclusiveViewIsSeenByTheCaller",
         .source = "fn fill(edit w: ViewMut<u8>, by: u8) {\n"
                   "    for i in 0..w.len { w[i] += by }\n"
                   "}\n"
                   "fn f(edit a: [u8; 4]) {\n"
                   "    fill(a, 10)\n"
                   "    fill(a[2..], 1)\n"
                   "    a[0] = a[^1]\n"
                   "}\n",
         .runs = {on("main.f", [] { return std::vector{lent(list({1, 2, 3, 4}))}; }, "nothing",
                     {"fill", "fill"}, {"[15, 12, 14, 15]"})}},
        {.test = "LowerScalars.IndexesOfIndexesRunFromTheLeft",
         .source = std::string{kGrid},
         .runs = {on("main.get", grid_at(1, 0), "3", {"i", "j"}, {"[[1, 2], [3, 4]]"}),
                  on("main.get", grid_at(2, 2), "trap index at main.nex:5:12-5:19", {"i"})}},
        {.test = "LowerScalars.AnIndexedWriteChecksBeforeItsRightSide",
         .source = std::string{kGrid},
         .runs = {on("main.set", grid_at(0, 1), "nothing", {"i", "j", "next"},
                     {"[[1, 9], [3, 4]]"}),
                  on("main.set", grid_at(0, 2), "trap index at main.nex:8:5-8:18", {"i", "j"})}},
        {.test = "LowerScalars.OnlyARangeOfAStrIsCheckedForCharacters",
         .source = "fn f(v: View<u8>) -> usize { return v[1..2].len }",
         .runs = {on("main.f", view_with({0xC3, 0xA9, 0x80}, {}), "1", {}, {"[195, 169, 128]"})}}};
}

// ----- str -----

// Each form with one bound, cut at every offset of kWide.
[[nodiscard]] inline std::vector<Run> one_bound_cuts() {
    std::vector<Run> runs;
    for (std::size_t at = 0; at <= kWide.size(); ++at) {
        const bool starts = std::ranges::contains(kWideBoundaries, at);
        const auto cut = [&runs, starts](std::string_view function, std::uint64_t bound,
                                         std::size_t from, std::size_t to,
                                         std::string_view trapped) {
            runs.push_back(on(
                function, given({text(std::string{kWide}), number(bound)}),
                starts ? std::format("\"{}\" in text 0 at {}", kWide.substr(from, to - from), from)
                       : std::format("trap range at '{}'", trapped)));
        };
        const std::size_t size = kWide.size();
        cut("main.tail", at, at, size, "s[a..]");
        cut("main.to", at, 0, at, "s[..b]");
        cut("main.less", size - at, 0, at, "s[..^n]");
        cut("main.last", size - at, at, size, "s[^n..]");
        // The offset counts from the start of the slice, not of the text that it was cut from.
        if (at >= 1) {
            cut("main.inner", at - 1, at, size, "s[1..][n..]");
        }
    }
    return runs;
}

[[nodiscard]] inline std::vector<Program> str_programs() {
    return {
        {.test = "LowerScalars.ARangeOfAStr",
         .source = "fn f(s: str) -> str { return s[1..^1] }",
         .runs = {on("main.f", given({text("nexus")}), "\"exu\" in text 0 at 1")}},
        {.test = "LowerScalars.ARangeOfAStr",
         .source = "fn f(s: str) -> usize { return s.len }",
         .runs = {on("main.f", given({text("nexus")}), "5")}},
        {.test = "LowerScalars.ARangeOfAStrThatCutsACharacterTraps",
         .source = "fn f(s: str, a: usize, b: usize) -> str { return s[a..b] }\n"
                   "fn tail(s: str, a: usize) -> str { return s[a..] }\n"
                   "fn to(s: str, b: usize) -> str { return s[..b] }\n"
                   "fn less(s: str, n: usize) -> str { return s[..^n] }\n"
                   "fn last(s: str, n: usize) -> str { return s[^n..] }\n"
                   "fn inner(s: str, n: usize) -> str { return s[1..][n..] }\n",
         .runs = one_bound_cuts()},
        // Its ranges of kWide are in cut_cases.
        {.test = "LowerScalars.ARangeOfAStrWithTwoBoundsChecksBoth",
         .source = "fn f(s: str, a: usize, b: usize) -> str { return s[a..b] }\n",
         .runs = {on("main.f", given({text(""), number(0), number(0)}), "\"\" in text 0 at 0")}},
        {.test = "LowerScalars.ARangeOfAnyStrIsCheckedForCharacters",
         .source = "const word = \"né\"\n"
                   "const maybe: Option<str> = .some(\"né\")\n"
                   "fn literal(n: usize) -> str { return \"né\"[n..] }\n"
                   "fn constant(n: usize) -> str { return word[n..] }\n"
                   "fn part(n: usize) -> str {\n"
                   "    return match maybe { .some(s) => s[n..], .none => \"\" }\n"
                   "}\n"
                   "fn fixed() -> str { return word[..^1] }\n",
         .runs = {on("main.literal", given({number(1)}), "\"é\""),
                  on("main.literal", given({number(2)}), "trap range at '\"né\"[n..]'"),
                  on("main.constant", given({number(1)}), "\"é\""),
                  on("main.constant", given({number(2)}), "trap range at 'word[n..]'"),
                  on("main.part", given({number(1)}), "\"é\""),
                  on("main.part", given({number(2)}), "trap range at 's[n..]'"),
                  on("main.fixed", none, "trap range at 'word[..^1]'")}}};
}

// ----- Constants of scalars and arrays -----

[[nodiscard]] inline std::string word_source() {
    std::string source = "const word = \"abcdefgh\"\nconst again = word\n"
                         "const maybe: Option<str> = .some(word)\n"
                         "fn size(s: str) -> usize { return s.len }\n";
    for (int at = 0; at < 20; ++at) {
        source += std::format("fn f{}() -> usize {{ return size(word) + word.len + "
                              "size(word[1..3]) + again.len }}\n",
                              at);
    }
    return source + "fn whole() -> str { return word }\n"
                    "fn part() -> str { return word[2..^1] }\n"
                    "fn held() -> str { return match maybe { .some(s) => s, .none => again } }\n";
}

[[nodiscard]] inline std::vector<Program> constant_programs() {
    return {
        {.test = "LowerScalars.ScalarConstants",
         .source = "const step = 2 + 1\n"
                   "const least: i8 = -128\n"
                   "const on = !false\n"
                   "const name = \"nex\"\n"
                   "fn small() -> u8 { return step }\n"
                   "fn f() -> i64 {\n"
                   "    const more = step * 10\n"
                   "    if on && name.len == 3 { return i64(least) + more + i64(small()) }\n"
                   "    return 0\n"
                   "}\n",
         .runs = {on("main.f", none, "-95", {"small"})}},
        {.test = "LowerScalars.AStrConstantIsStoredOnce",
         .source = word_source(),
         .runs = {on("main.f19", none, "26", {"size", "size"}),
                  on("main.whole", none, "\"abcdefgh\""), on("main.part", none, "\"cdefg\""),
                  on("main.held", none, "\"abcdefgh\"")}},
        {.test = "LowerScalars.AnArrayConstantIsOneGlobal",
         .source = "const part: [u8; 2] = [2, 3]\n"
                   "const k: [u8; 5] = [1, ..part, ..part]\n"
                   "fn at(i: usize) -> u8 { return k[i] }\n"
                   "fn size() -> usize { return k.len }\n"
                   "fn sum(v: View<u8>) -> u8 {\n"
                   "    var all: u8 = 0\n"
                   "    for i in 0..v.len { all += v[i] }\n"
                   "    return all\n"
                   "}\n"
                   "fn total() -> u8 { return sum(k[1..]) + sum(k) }\n"
                   "fn copy() -> u8 {\n"
                   "    var a = k\n"
                   "    a[0] = 100\n"
                   "    return a[0] + k[0]\n"
                   "}\n",
         .runs = {on("main.at", given({number(3)}), "2"),
                  on("main.at", given({number(5)}), "trap index at 'k[i]'"),
                  on("main.size", none, "5"), on("main.total", none, "21", {"sum", "sum"}),
                  on("main.copy", none, "101")}},
        {.test = "LowerScalars.AViewOfStaticDataOutlivesItsStatement",
         .source = "const k: [u8; 3] = [4, 5, 6]\n"
                   "fn tail() -> View<u8> { return k[1..] }\n"
                   "fn fixed() -> View<i8> { return [7, -(8)] }\n"
                   "fn none() -> View<u8> { return [] }\n"
                   "fn f() -> u8 {\n"
                   "    let v = tail()\n"
                   "    let w = tail()\n"
                   "    return v[1] * 10 + w[0]\n"
                   "}\n"
                   "fn g() -> i8 {\n    let v = fixed()\n    return v[1]\n}\n"
                   "fn h() -> usize { return none().len }\n"
                   "fn rows() -> u8 {\n"
                   "    let v: View<[u8; 2]> = [[1, 2], [3, 4]]\n"
                   "    return v[1][0]\n"
                   "}\n"
                   "fn flags() -> bool {\n"
                   "    let v: View<bool> = [false, (true)]\n"
                   "    return v[1]\n"
                   "}\n"
                   "fn words() -> str {\n"
                   "    let v: View<str> = [\"a\", \"b\\t\"]\n"
                   "    return v[1]\n"
                   "}\n",
         .runs = {on("main.f", none, "65", {"tail", "tail"}), on("main.g", none, "-8", {"fixed"}),
                  on("main.h", none, "0", {"none"}), on("main.rows", none, "3"),
                  on("main.flags", none, "true"), on("main.words", none, "\"b\t\"")}},
        {.test = "LowerScalars.AnUntypedArrayConstantAtTwoTypes",
         .source = "const k = [1, 2]\n"
                   "fn small(v: [u8; 2]) -> u8 { return v[1] }\n"
                   "fn large(v: [u64; 2]) -> u64 { return v[0] }\n"
                   "fn f() -> u64 { return large(k) + u64(small(k)) }\n",
         .runs = {on("main.f", none, "3", {"large", "small"})}}};
}

// ----- Types that hold one another -----

[[nodiscard]] inline std::vector<Program> deep_programs() {
    constexpr int kDepth = 20'000;
    std::string source = "type A0 = u8\n";
    for (int at = 1; at <= kDepth; ++at) {
        source += std::format("type A{} = [A{}; 1]\n", at, at - 1);
    }
    source += std::format("fn f(v: View<A{}>) -> usize {{ return v.len }}\n", kDepth);
    return {{.test = "LowerScalars.ADeepType",
             .source = std::move(source),
             .runs = {on("main.f", [] { return std::vector{viewed({})}; }, "0", {}, {"[]"})}}};
}

// ----- Of lower_aggregates_test.cpp: structs, arrays and enums -----

inline constexpr std::string_view kPoint{
    "struct Point {\n"
    "    x: u8\n"
    "    y: u8\n"
    "    fn sum() -> u8 { return x + self.y }\n"
    "    edit fn move_by(dx: u8) { self.x += dx }\n"
    "    take fn swapped() -> Point { return Point { x: y, y: x } }\n"
    "    static fn at(x: u8) -> Point { return Point { x: x, y: 0 } }\n"
    "}\n"};

[[nodiscard]] inline std::vector<Program> aggregate_programs() {
    const auto outer = [](std::uint64_t a, std::uint64_t b, bool is_on) {
        return lent(parts({number(1), parts({list({a, b}), boolean(is_on)})}));
    };
    const auto pair_at = [](std::uint64_t index) -> Arguments {
        return [index] { return std::vector{lent(parts({list({5}), list({6})})), number(index)}; };
    };
    const auto one = [](const Value& value) -> Arguments {
        return [value] { return std::vector{lent(value)}; };
    };
    return {
        {.test = "LowerAggregates.AStructAndItsMethods",
         .source = std::string{kPoint} +
                   "fn f() -> u8 {\n"
                   "    var p = Point { y: 2, x: 10 }\n"
                   "    p.move_by(30)\n"
                   "    p.y = p.y + 1\n"
                   "    let q = p.swapped()\n"
                   "    return q.x * 50 + q.sum() + Point.at(1).sum()\n"
                   "}\n"
                   "fn g(p: Point) -> Point { return Point { x: p.y, y: p.x } }\n",
         .runs = {on("main.f", none, "194",
                     {"Point.move_by", "Point.swapped", "Point.sum", "Point.at", "Point.sum"}),
                  on("main.g", one(list({1, 2})), "[2, 1]", {}, {"[1, 2]"})}},
        {.test = "LowerAggregates.NestedPartsAreReadAndWritten",
         .source = "struct Inner { items: [u8; 2], on: bool }\n"
                   "struct Outer { before: u16, inner: Inner }\n"
                   "fn f(edit o: Outer, i: usize) -> u8 {\n"
                   "    o.inner.items[i] += 5\n"
                   "    o.inner.on = o.inner.items[0] == 6\n"
                   "    let v: View<u8> = o.inner.items\n"
                   "    return v[1] + v[0]\n"
                   "}\n"
                   "fn g(edit o: Outer) { o.inner = Inner { on: false, items: [8, 9] } "
                   "}\n",
         .runs = {on("main.f", [outer] { return std::vector{outer(1, 2, false), number(0)}; }, "8",
                     {}, {"[1, [[6, 2], true]]"}),
                  on("main.g", [outer] { return std::vector{outer(6, 2, true)}; }, "nothing", {},
                     {"[1, [[8, 9], false]]"})}},
        {.test = "LowerAggregates.FieldsAndThenDefaults",
         .source = "fn one() -> u8 { return 1 }\n"
                   "fn two() -> u8 { return 2 }\n"
                   "struct S {\n"
                   "    a: u8 = one()\n"
                   "    b: u8\n"
                   "    c: u8 = 9\n"
                   "    d: u8\n"
                   "    e: u8 = two()\n"
                   "}\n"
                   "fn f() -> S { return S { d: two(), b: one() } }\n"
                   "fn g() -> S { return S { e: 5, d: 4, b: 3 } }\n",
         .runs = {on("main.f", none, "[1, 1, 9, 2, 2]",
                     {"two", "one", "S.a", "one", "S.c", "S.e", "two"}),
                  on("main.g", none, "[1, 3, 9, 4, 5]", {"S.a", "one", "S.c"})}},
        {.test = "LowerAggregates.TheOrderOfAnAssignment",
         .source = "struct S { a: u8 }\n"
                   "fn next() -> u8 { return 1 }\n"
                   "fn at(i: usize) -> usize { return i }\n"
                   "fn g(edit p: [S; 2], i: usize) { p[at(i)].a = next() }\n",
         .runs = {on("main.g", pair_at(1), "nothing", {"at", "next"}, {"[[5], [1]]"}),
                  on("main.g", pair_at(2), "trap index at 'p[at(i)]'", {"at"})}},
        {.test = "LowerAggregates.AnArrayLiteralAndItsSpreads",
         .source = "fn f(a: [u8; 2], x: u8) -> [u8; 6] {\n"
                   "    let b = [x, ..a]\n"
                   "    return [..b, ..a, x + 1]\n"
                   "}\n"
                   "const k: [u8; 2] = [7, 8]\n"
                   "fn g() -> [u8; 3] { return [..k, 9] }\n"
                   "fn h() -> [u8; 3] { return [..[1, 2], 3] }\n",
         .runs = {on("main.f", [] { return std::vector{lent(list({2, 3})), number(1)}; },
                     "[1, 2, 3, 2, 3, 2]", {}, {"[2, 3]"}),
                  on("main.g", none, "[7, 8, 9]"), on("main.h", none, "[1, 2, 3]")}},
        {.test = "LowerAggregates.AMatchTakesTheFirstArmThatFits",
         .source = "enum Shape { none, square(u8), rect(u8, u8), named(Color, bool) }\n"
                   "enum Color { red, green }\n"
                   "fn size(s: Shape) -> u32 {\n"
                   "    return match s {\n"
                   "        .rect(a, b) => u32(a) * 100 + u32(b)\n"
                   "        .square(a) => u32(a)\n"
                   "        .named(.green, _) => 7\n"
                   "        .named(_, flag) => 3\n"
                   "        .none => 0\n"
                   "    }\n"
                   "}\n"
                   "fn f(a: u8, b: u8) -> u32 { return size(.rect(a, b)) }\n"
                   "fn g() -> u32 {\n"
                   "    return size(.square(4)) * 100 + size(.named(.green, true)) * "
                   "10 + size(.named(.red, true)) + size(Shape.none)\n"
                   "}\n",
         .runs = {on("main.f", given({number(2), number(5)}), "205", {"size"}),
                  on("main.g", none, "473", {"size", "size", "size", "size"})}},
        {.test = "LowerAggregates.AMatchOnATemporary",
         .source = "enum Pair { of(u8, u8), none }\n"
                   "fn make(a: u8) -> Pair {\n"
                   "    if a == 0 { return .none }\n"
                   "    return .of(a, a + 1)\n"
                   "}\n"
                   "fn f(a: u8) -> u8 {\n"
                   "    return match make(a) { .of(x, y) => x * 10 + y, .none => 99 }\n"
                   "}\n"
                   "fn whole(a: u8) -> Pair { return match make(a) { p => p } }\n",
         .runs = {on("main.f", given({number(3)}), "34", {"make"}),
                  on("main.f", given({number(0)}), "99", {"make"}),
                  on("main.whole", given({number(1)}), "case 0(1, 2)", {"make"}),
                  on("main.whole", given({number(0)}), "case 1", {"make"})}},
        {.test = "LowerAggregates.AnOptionInsideAResult",
         .source = "enum E { bad(u8), worse }\n"
                   "fn f(r: Result<Option<u8>, E>) -> u8 {\n"
                   "    return match r {\n"
                   "        .ok(.some(x)) => x\n"
                   "        .ok(.none) => 1\n"
                   "        .err(.bad(n)) => n + 2\n"
                   "        .err(_) => 4\n"
                   "    }\n"
                   "}\n",
         .runs = {on("main.f", one(chosen(0, {chosen(0, {number(9)})})), "9", {},
                     {"case 0(case 0(9))"}),
                  on("main.f", one(chosen(0, {chosen(1)})), "1", {}, {"case 0(case 1)"}),
                  on("main.f", one(chosen(1, {chosen(0, {number(5)})})), "7", {},
                     {"case 1(case 0(5))"}),
                  on("main.f", one(chosen(1, {chosen(1)})), "4", {}, {"case 1(case 1)"})}},
        {.test = "LowerAggregates.ACopyEnumIsLentToAReadParameter",
         .source = "enum Color { red, green }\n"
                   "const plain: Color = .green\n"
                   "interface Coded { fn code() -> u8 }\n"
                   "impl Coded for Color {\n"
                   "    fn code() -> u8 { return match self { .red => 1, .green => 2 } }\n"
                   "}\n"
                   "fn code(c: Color) -> u8 { return c.code() }\n"
                   "fn first(v: Option<View<u8>>) -> u8 {\n"
                   "    return match v { .some(b) => b[0], .none => 0 }\n"
                   "}\n"
                   "fn f(v: View<u8>) -> u8 {\n"
                   "    let red = Color.red\n"
                   "    return code(red) + code(.green) * 10 + code(plain) * 10 + first(.some(v))\n"
                   "}\n",
         .runs = {on("main.f", [] { return std::vector{viewed({100})}; }, "141",
                     {"code", "Color.code", "code", "Color.code", "code", "Color.code", "first"},
                     {"[100]"})}},
        // Without the function whose array of void has no IR yet.
        {.test = "LowerAggregates.PartsOfVoid",
         .source = "fn nothing() { }\n"
                   "struct S { a: u8, gap: void, b: u8 }\n"
                   "enum E { of(void, u8), none }\n"
                   "fn f() -> u8 {\n"
                   "    let s = S { a: 1, gap: nothing(), b: 2 }\n"
                   "    let e = E.of(nothing(), 5)\n"
                   "    return match e { .of(_, x) => s.b * 10 + x, .none => 0 }\n"
                   "}\n"
                   "fn second(x: void, take s: S) -> u8 { return s.b }\n"
                   "fn h() -> u8 { return second(nothing(), S { b: 8, a: 7, gap: nothing() }) }\n",
         .runs = {on("main.f", none, "25", {"nothing", "nothing"}),
                  on("main.h", none, "8", {"nothing", "nothing", "second"})}},
        // Without the types that hold an f64, which has no IR.
        {.test = "LowerAggregates.TypesThatHoldThemselves",
         .source = "struct Node { children: Vec<Node>, more: Option<Vec<Node>> }\n"
                   "fn f(take n: Node) { }\n"
                   "fn h() -> u8 { return 1 }\n",
         .runs = {on("main.h", none, "1"), on("main.f",
                                              [] {
                                                  const Value leaf =
                                                      parts({ir::eval::vec(1), chosen(1)});
                                                  return std::vector{parts(
                                                      {ir::eval::vec(0, {leaf}),
                                                       chosen(0, {ir::eval::vec(2, {}, 1)})})};
                                              },
                                              "nothing",
                                              {"released 1 provider 0 size 72 align 8",
                                               "released 0 provider 0 size 72 align 8"})}}};
}

// The ownership check rejects a write to a temporary, so the test lowers this without it.
[[nodiscard]] inline std::vector<Program> temporary_write_program() {
    return {{.test = "LowerAggregates.AWriteToAPartOfATemporaryRunsItsRightSideFirst",
             .source = "struct S { a: u8 }\n"
                       "fn next() -> u8 { return 1 }\n"
                       "fn make() -> S { return S { a: 0 } }\n"
                       "fn f() { make().a = next() }\n",
             .runs = {on("main.f", none, "nothing", {"next", "make"})}}};
}

// ----- Results -----

inline constexpr std::string_view kErrors{"enum E { odd(u8), big }\n"
                                          "fn half(n: u8) -> u8 throws(E) {\n"
                                          "    if n > 100 { throw .big }\n"
                                          "    if n % 2 == 1 { throw .odd(n) }\n"
                                          "    return n / 2\n"
                                          "}\n"
                                          "fn check(n: u8) throws(E) { _ = half(n)? }\n"};

inline constexpr std::string_view kReturns{
    "struct P { x: u8 }\n"
    "enum E { bad }\n"
    "fn fresh(x: u8) -> P { return P { x: x } }\n"
    "fn called(x: u8) -> P { return fresh(x) }\n"
    "fn wrapped(x: u8) -> P throws(E) { return fresh(x) }\n"
    "fn built(x: u8) -> P throws(E) { return P { x: x } }\n"
    "fn named(x: u8) -> P {\n    let p = fresh(x)\n    return p\n}\n"
    "fn arrow(x: u8) -> P => fresh(x)\n"
    "enum F { of(P) }\n"
    "fn thrown(x: u8) throws(F) { throw .of(fresh(x)) }\n"};

[[nodiscard]] inline std::vector<Program> result_programs() {
    const Arguments seven = given({number(7)});
    return {
        {.test = "LowerAggregates.AnErrorLeavesAtOnce",
         .source = std::string{kErrors} +
                   "fn after() -> u8 { return 1 }\n"
                   "fn f(n: u8) -> u8 throws(E) { return half(half(n)?)? + after() }\n"
                   "fn g(n: u8) -> u8 throws(E) {\n    check(n)?\n    return 0\n}\n",
         .runs = {on("main.f", given({number(12)}), "case 0(4)", {"half", "half", "after"}),
                  on("main.f", given({number(6)}), "case 1(case 0(3))", {"half", "half"}),
                  on("main.f", given({number(200)}), "case 1(case 1)", {"half"}),
                  on("main.check", given({number(2)}), "case 0", {"half"}),
                  on("main.g", given({number(2)}), "case 0(0)", {"check", "half"}),
                  on("main.g", given({number(101)}), "case 1(case 1)", {"check", "half"})}},
        {.test = "LowerAggregates.CatchGivesTheFallbackOnlyOnAnError",
         .source = std::string{kErrors} + "fn other() -> u8 { return 77 }\n"
                                          "fn f(n: u8) -> u8 { return half(n) catch other() }\n"
                                          "enum Mapped { map(u8), rest }\n"
                                          "fn g(n: u8) -> u8 throws(Mapped) {\n"
                                          "    let got = half(n) catch |e| {\n"
                                          "        match e {\n"
                                          "            .odd(x) => { throw .map(x + 1) }\n"
                                          "            .big => { throw .rest }\n"
                                          "        }\n"
                                          "    }\n"
                                          "    return got + 1\n"
                                          "}\n",
         .runs = {on("main.f", given({number(8)}), "4", {"half"}),
                  on("main.f", seven, "77", {"half", "other"}),
                  on("main.g", given({number(8)}), "case 0(5)", {"half"}),
                  on("main.g", seven, "case 1(case 0(8))", {"half"}),
                  on("main.g", given({number(255)}), "case 1(case 1)", {"half"})}},
        {.test = "LowerAggregates.AnErrorOfTheLibrary",
         .source = "import std.fs.{IoError}\n"
                   "fn f(r: Result<void, IoError>) -> u8 {\n"
                   "    return match r { .ok() => 1, .err(_) => 2 }\n"
                   "}\n",
         .runs = {on("main.f", [] { return std::vector{lent(chosen(0))}; }, "1", {}, {"case 0"}),
                  on("main.f", [] { return std::vector{lent(chosen(1, {chosen(0)}))}; }, "2", {},
                     {"case 1(case 0)"})}},
        {.test = "LowerAggregates.AResultIsTheSameWhereverItIsBuilt",
         .source = std::string{kReturns},
         .runs = {on("main.fresh", seven, "[7]"), on("main.called", seven, "[7]", {"fresh"}),
                  on("main.named", seven, "[7]", {"fresh"}),
                  on("main.wrapped", seven, "case 0([7])", {"fresh"}),
                  on("main.built", seven, "case 0([7])")}},
        {.test = "LowerAggregates.AWrappedErrorIsLoweredAsACatchThatThrowsTheCase",
         .source = "enum Io { failed, code(u8) }\n"
                   "enum E { io(from Io), other }\n"
                   "fn open(n: u8) -> u8 throws(Io) {\n"
                   "    if n == 0 { return 7 }\n"
                   "    throw .code(n)\n"
                   "}\n"
                   "fn seen(n: u8) -> u8 {\n"
                   "    return run(n) catch |e| match e {\n"
                   "        .io(.code(c)) => c + 100,\n"
                   "        _ => 0,\n"
                   "    }\n"
                   "}\n"
                   "fn run(n: u8) -> u8 throws(E) { return open(n)? }\n",
         .runs = {on("main.seen", given({number(0)}), "7", {"run", "open"}),
                  on("main.seen", given({number(3)}), "103", {"run", "open"})}},
        {.test = "LowerCleanup.AnErrorThatOwnsAFileIsWrappedByQuestionAndCleanedOnce",
         .source = "import std.fs.{File, IoError}\n"
                   "enum Fault { lost(File), other }\n"
                   "enum Outer { wrapped(from Fault), io(from IoError) }\n"
                   "fn open(name: str) -> File throws(IoError) { return File.open(name)? }\n"
                   "fn lose(take file: File) -> File throws(Fault) { throw .lost(file) }\n"
                   "fn look(x: File, y: File) { }\n"
                   "fn wrap(take p: File, take q: File) throws(Outer) {\n"
                   "    let x = open(\"x\")?\n"
                   "    look(open(\"a\")?, lose(take p)?)\n"
                   "}\n"
                   "fn f(take p: File, take q: File) {\n"
                   "    wrap(take p, take q) catch |e| { return }\n"
                   "}\n",
         .runs = {on("main.f", given({file(0, "p"), file(1, "q")}), "nothing",
                     {"wrap", "open", "opened 2 x", "open", "opened 3 a", "lose", "cleaned 3 a",
                      "cleaned 2 x", "cleaned 1 q", "cleaned 0 p"}),
                  on("main.wrap", given({file(0, "p"), file(1, "q")}),
                     "case 1(case 0(case 0(file 0 p)))",
                     {"open", "opened 2 x", "open", "opened 3 a", "lose", "cleaned 3 a",
                      "cleaned 2 x", "cleaned 1 q"})}}};
}

// ----- Constants of structs and cases -----

[[nodiscard]] inline std::vector<Program> struct_constant_programs() {
    return {{.test = "LowerAggregates.StructAndCaseConstantsAreGlobals",
             .source = "enum Kind { plain, sized(u8, bool) }\n"
                       "struct Row { name: u16, kind: Kind, cells: [u8; 2] }\n"
                       "const first = Row { cells: [1, 2], name: 700, kind: .sized(9, "
                       "true) }\n"
                       "const rows: [Row; 2] = [first, Row { name: 800, kind: .plain, "
                       "cells: [3, 4] }]\n"
                       "const maybe: Option<u8> = .some(6)\n"
                       "fn cells() -> View<u8> { return first.cells }\n"
                       "fn all() -> View<Row> { return rows }\n"
                       "fn kind(k: Kind) -> u8 { return match k { .sized(n, _) => n, .plain "
                       "=> 0 } }\n"
                       "fn f() -> u8 {\n"
                       "    let v = cells()\n"
                       "    let w = cells()\n"
                       "    return v[1] * 100 + w[0] * 10 + kind(rows[0].kind)\n"
                       "}\n"
                       "fn g() -> u8 { return match maybe { .some(x) => x, .none => 0 } }\n"
                       "fn h() -> u16 { return all()[1].name }\n"
                       "fn copied() -> u8 {\n"
                       "    var r = first\n"
                       "    r.cells[0] = 50\n"
                       "    return r.cells[0] + first.cells[0]\n"
                       "}\n",
             .runs = {on("main.f", none, "219", {"cells", "cells", "kind"}),
                      on("main.g", none, "6"), on("main.h", none, "800", {"all"}),
                      on("main.cells", none, "view [1, 2]"), on("main.copied", none, "51")}},
            {.test = "LowerAggregates.APartOfAConstantIsCopied",
             .source = "enum E { big }\n"
                       "const good: Result<[u8; 2], E> = .ok([4, 5])\n"
                       "fn f() -> [u8; 2] throws(E) { return good? }\n"
                       "fn g() -> u8 {\n"
                       "    let a = good catch [0, 0]\n"
                       "    let b = good catch [0, 0]\n"
                       "    return a[0] * 10 + b[1]\n"
                       "}\n",
             .runs = {on("main.f", none, "case 0([4, 5])"), on("main.g", none, "45")}},
            {.test = "LowerAggregates.ConstantsOfTheOtherCases",
             .source = "enum E { big, odd(u8) }\n"
                       "const empty: Option<u8> = .none\n"
                       "const failed: Result<u8, E> = .err(.odd(3))\n"
                       "fn f() -> Option<u8> { return empty }\n"
                       "fn g() -> Result<u8, E> { return failed }\n",
             .runs = {on("main.f", none, "case 1"), on("main.g", none, "case 1(case 1(3))")}}};
}

// ----- Constants that leave out the default of a field -----

inline constexpr std::string_view kRows{
    "fn g() -> u8 { return 3 }\n"
    "fn note() { }\n"
    "struct Row { a: u8 = g(), gap: void = note(), b: u8 = 4, c: u8 }\n"
    "struct Outer { row: Row, z: u8 }\n"
    "const row = Row { c: 5 }\n"
    "const outer = Outer { z: 1, row: row }\n"
    "const list: [Row; 1] = [row]\n"
    "const maybe: Option<Row> = .some(row)\n"
    "fn all() -> Row { return row }\n"
    "fn in_array() -> [Row; 1] { return list }\n"
    "fn in_case() -> Option<Row> { return maybe }\n"
    "fn gap() { _ = row.gap }\n"
    "fn nested() { _ = outer.row.gap }\n"
    "fn given() -> u8 { return outer.z }\n"};

[[nodiscard]] inline std::vector<Program> void_default_programs() {
    const std::vector<std::string_view> defaults{"Row.a", "g", "Row.gap", "note", "Row.b"};
    return {{.test = "LowerAggregates.ADefaultOfVoidInAConstantRuns",
             .source = "fn g() -> u8 { return 3 }\n"
                       "struct S { x: void = assert(false) }\n"
                       "struct T { x: void = assert(false), y: u8 = g() }\n"
                       "const s = S {}\n"
                       "const t = T {}\n"
                       "fn whole() -> S { return s }\n"
                       "fn field() { _ = t.x }\n"
                       "fn other() -> u8 { return t.y }\n",
             .runs = {on("main.whole", none, "trap assertion at main.nex:2:22-2:35", {"S.x"}),
                      on("main.field", none, "trap assertion at main.nex:3:22-3:35", {"T.x"}),
                      on("main.other", none, "3", {"T.y", "g"})}},
            {.test = "LowerAggregates.ADefaultOfVoidRunsInTheOrderOfTheFields",
             .source = std::string{kRows},
             .runs = {on("main.all", none, "[3, 4, 5]", defaults),
                      on("main.in_array", none, "[[3, 4, 5]]", defaults),
                      on("main.in_case", none, "case 0([3, 4, 5])", defaults)}},
            {.test = "LowerAggregates.AReadOfAVoidFieldRunsItsDefaultAlone",
             .source = std::string{kRows},
             .runs = {on("main.gap", none, "nothing", {"Row.gap", "note"}),
                      on("main.nested", none, "nothing", {"Row.gap", "note"}),
                      on("main.given", none, "1")}}};
}

[[nodiscard]] inline std::vector<Program> default_programs() {
    const std::vector<std::string_view> config{"Config.retries", "three", "Config.on"};
    return {
        {.test = "LowerAggregates.AConstantTakesOmittedFieldsFromTheirDefaults",
         .source =
             "fn three() -> u8 { return 3 }\n"
             "struct Config { port: u16, retries: u8 = three(), on: bool = true, bytes: [u8; 3] }\n"
             "const part: [u8; 1] = [6]\n"
             "const c = Config { port: 80, bytes: [..part, 7, ..part] }\n"
             "const list: [Config; 2] = [c, Config { bytes: [0, 0, 0], on: false, port: 9, retries: 4 }]\n"
             "const maybe: Option<Config> = .some(c)\n"
             "fn f() -> Config { return c }\n"
             "fn port() -> u16 { return c.port }\n"
             "fn all() -> [Config; 2] { return list }\n"
             "fn g() -> Option<Config> { return maybe }\n",
         .runs = {on("main.f", none, "[80, 3, true, [6, 7, 6]]", config),
                  on("main.port", none, "80"),
                  on("main.all", none, "[[80, 3, true, [6, 7, 6]], [9, 4, false, [0, 0, 0]]]",
                     config),
                  on("main.g", none, "case 0([80, 3, true, [6, 7, 6]])", config)}},
        {.test = "LowerAggregates.AReadOfAConstantMakesOnlyThePartThatIsRead",
         .source = "const c = S { a: 1 }\n"
                   "const d = T { s: S { a: 6 }, z: 2 }\n"
                   "struct S { a: u8, n: u8 = helper(), m: u8 = c.a + 1 }\n"
                   "struct T { s: S, z: u8 }\n"
                   "fn helper() -> u8 { return c.a + 4 }\n"
                   "fn f() -> u8 { return c.a }\n"
                   "fn g() -> u8 { return c.m }\n"
                   "fn h() -> u8 { return d.s.n * 10 + d.s.a }\n"
                   "fn whole() -> S { return c }\n"
                   "fn total(s: S) -> u8 { return s.a * 20 + s.n * 6 + s.m }\n"
                   "fn inner() -> u8 { return total(d.s) }\n",
         .runs = {on("main.f", none, "1"), on("main.g", none, "2", {"S.m"}),
                  on("main.h", none, "56", {"S.n", "helper"}),
                  on("main.whole", none, "[1, 5, 2]", {"S.n", "helper", "S.m"}),
                  on("main.inner", none, "152", {"S.n", "helper", "S.m", "total"})}},
        {.test = "LowerAggregates.ThePartsOfAConstantThatTakeNoDefaultAreStoredOnce",
         .source = "struct S { bytes: [u8; 3], n: u8 = 7 }\n"
                   "const c = S { bytes: [200, 201, 202] }\n"
                   "const list: [S; 2] = [c, S { bytes: [1, 2, 3], n: 9 }]\n"
                   "fn f() -> S { return c }\n"
                   "fn g() -> S { return c }\n"
                   "fn h() -> [S; 2] { return list }\n",
         .runs = {on("main.f", none, "[[200, 201, 202], 7]", {"S.n"}),
                  on("main.g", none, "[[200, 201, 202], 7]", {"S.n"}),
                  on("main.h", none, "[[[200, 201, 202], 7], [[1, 2, 3], 9]]", {"S.n"})}},
        {.test = "LowerAggregates.APartThatAConstantHoldsTwiceIsMadeOnce",
         .source = "fn four() -> u8 { return 4 }\n"
                   "struct S { a: u8, n: u8 = four() }\n"
                   "const c = S { a: 1 }\n"
                   "const list: [S; 2] = [c, c]\n"
                   "fn f() -> [S; 2] { return list }\n",
         .runs = {on("main.f", none, "[[1, 4], [1, 4]]", {"S.n", "four"})}},
        {.test = "LowerAggregates.AMatchOnAPartOfAConstant",
         .source = "enum E { x, y }\n"
                   "struct S { e: E, o: Option<u8> = .some(four()), n: u8 = four() }\n"
                   "const c = S { e: .y }\n"
                   "fn four() -> u8 { return 4 }\n"
                   "fn f() -> u8 { return match c.e { .x => 1, .y => 2 } }\n"
                   "fn g() -> u8 { return match c.o { .some(v) => v, .none => 0 } }\n",
         .runs = {on("main.f", none, "2"), on("main.g", none, "4", {"S.o", "four"})}},
        // Without the constant whose default needs itself.
        {.test = "LowerAggregates.ADefaultThatNeedsItselfThroughAConstantIsNotLowered",
         .source = "struct S { a: u8, n: u8 = helper() }\n"
                   "fn helper() -> u8 { return 0 }\n"
                   "fn again(n: u8) -> u8 {\n"
                   "    if n == 0 { return S { a: 3, n: 4 }.a }\n"
                   "    return again(n - 1)\n"
                   "}\n",
         .runs = {on("main.again", given({number(2)}), "3", {"again", "again"})}},
        {.test = "LowerAggregates.ARecursiveFunctionMayUseAnOmittedDefault",
         .source = "fn two() -> u8 { return 2 }\n"
                   "struct S { a: u8, n: u8 = two() }\n"
                   "const c = S { a: 1 }\n"
                   "fn f(n: u8) -> u8 {\n"
                   "    if n == 0 { return 0 }\n"
                   "    return c.n + f(n - 1)\n"
                   "}\n",
         .runs = {on("main.f", given({number(3)}), "6",
                     {"S.n", "two", "f", "S.n", "two", "f", "S.n", "two", "f"})}},
        {.test = "LowerAggregates.TheDefaultsOfAConstantRunFromTheLeft",
         .source = "fn one() -> u8 { return 1 }\n"
                   "fn two() -> u8 { return 2 }\n"
                   "struct A { x: u8, p: u8 = one(), q: u8 = two() }\n"
                   "struct B { x: u8, r: u8 = one() }\n"
                   "struct Both { a: A, b: B, c: u8 = two() }\n"
                   "const both = Both { b: B { x: 1 }, a: A { x: 2 } }\n"
                   "const same = Both { a: A { x: 3 }, b: B { x: 4 } }\n"
                   "const list: [Option<A>; 3] = [.some(A { x: 1 }), .some(A { q: 9, "
                   "x: 1 }), .none]\n"
                   "fn f() -> Both { return both }\n"
                   "fn g() -> [Option<A>; 3] { return list }\n"
                   "fn h() -> Both { return same }\n",
         .runs = {on("main.f", none, "[[2, 1, 2], [1, 1], 2]",
                     {"B.r", "one", "A.p", "one", "A.q", "two", "Both.c", "two"}),
                  on("main.h", none, "[[3, 1, 2], [4, 1], 2]",
                     {"A.p", "one", "A.q", "two", "B.r", "one", "Both.c", "two"}),
                  on("main.g", none, "[case 0([1, 1, 2]), case 0([1, 1, 9]), case 1]",
                     {"A.p", "one", "A.q", "two", "A.p", "one"})}},
        {.test = "LowerAggregates.AConstantArgumentIsMadeInItsPlace",
         .source = "fn two() -> u8 { return 2 }\n"
                   "struct S { a: u8, n: u8 = two() }\n"
                   "const c = S { a: 1 }\n"
                   "fn add(s: S, t: u8) -> u8 { return s.n + t }\n"
                   "fn next() -> u8 { return 5 }\n"
                   "fn f() -> u8 { return add(c, next()) }\n",
         .runs = {on("main.f", none, "7", {"S.n", "two", "next", "add"})}},
        // Without the views of a constant that leaves out a default. An index needs the whole
        // array, so rows[0].n makes both defaults of its element.
        {.test = "LowerAggregates.AViewOfAConstantWithAnOmittedDefaultIsNotLowered",
         .source = "struct S { n: u8 = 1, items: [u8; 2], more: [u8; 2] = [7, 8] }\n"
                   "const c = S { items: [1, 2] }\n"
                   "const rows: [S; 1] = [c]\n"
                   "fn all(a: [u8; 2]) -> View<u8> { return a }\n"
                   "fn given() -> View<u8> { return all(c.items) }\n"
                   "fn cut() -> View<u8> { return c.items[1..] }\n"
                   "fn read() -> u8 { return c.items[1] + c.more[0] + rows[0].n }\n",
         .runs = {on("main.read", none, "10", {"S.more", "S.n", "S.more"}),
                  on("main.given", none, "view [1, 2]", {"all"}),
                  on("main.cut", none, "view [2]")}},
        {.test = "LowerAggregates.AViewOfAPayloadOfAnOmittedDefaultIsNotLowered",
         .source = "struct S { n: u8, o: Option<Option<[u8; 2]>> = .some(.some([7, 8])) }\n"
                   "const c = S { n: 1 }\n"
                   "const g = S { n: 1, o: .some(.some([5, 6])) }\n"
                   "fn given() -> View<u8> => match g.o { .some(.some(a)) => a[..], _ => [] }\n"
                   "fn read() -> u8 => match c.o { .some(.some(a)) => a[1], _ => 0 }\n",
         .runs = {on("main.read", none, "8", {"S.o"}), on("main.given", none, "view [5, 6]")}},
        {.test = "LowerAggregates.AConstantWithAnOmittedDefaultAndAMatchEdit",
         .source = "struct S { n: u8, items: [u8; 2] = [7, 8] }\n"
                   "const c = S { n: 1 }\n"
                   "fn all(edit o: Option<S>) -> View<u8> from o {\n"
                   "    match edit o {\n"
                   "        .some(a) => {\n"
                   "            a = c\n"
                   "            return a.items[..]\n"
                   "        }\n"
                   "        .none => { return [] }\n"
                   "    }\n"
                   "}\n"
                   "fn f() -> u8 {\n"
                   "    var o: Option<S> = .some(S { n: 2, items: [1, 2] })\n"
                   "    let v = all(edit o)\n"
                   "    return v[0] * 10 + v[1]\n"
                   "}\n",
         .runs = {on("main.f", none, "78", {"all", "S.items"})}}};
}

// ----- Of lower_builtins_test.cpp -----

// The runs of a get on a Vec, which keeps its room.
[[nodiscard]] inline std::vector<Run> vec_gets() {
    const auto at = [](std::uint64_t index) -> Arguments {
        return
            [index] { return std::vector{lent(cases::byte_vec({10, 20, 30}, 5)), number(index)}; };
    };
    const Strings storage{"vec [10, 20, 30] capacity 8 provider 0"};
    return {on("main.f", at(0), "case 0(10)", {}, storage),
            on("main.f", at(2), "case 0(30)", {}, storage),
            on("main.f", at(3), "case 1", {}, storage),
            on("main.f", at(18446744073709551615U), "case 1", {}, storage)};
}

[[nodiscard]] inline std::vector<Program> builtin_programs() {
    const auto gets = [](bool is_view) {
        const auto at = [is_view](std::uint64_t index) -> Arguments {
            return [is_view, index] {
                const Value all = list({10, 20, 30});
                return std::vector{is_view ? view_of(store(all)) : lent(all), number(index)};
            };
        };
        const Strings storage{"[10, 20, 30]"};
        return std::vector{on("main.f", at(0), "case 0(10)", {}, storage),
                           on("main.f", at(2), "case 0(30)", {}, storage),
                           on("main.f", at(3), "case 1", {}, storage),
                           on("main.f", at(18446744073709551615U), "case 1", {}, storage)};
    };
    const auto cut_at = [](std::uint64_t index) -> Arguments {
        return [index] { return std::vector{viewed({8, 9}), number(index)}; };
    };
    return {
        {.test = "LowerBuiltins.AGetReadsAnElementOrNone",
         .source = "fn f(v: Vec<u8>, i: usize) -> Option<u8> { return v.get(i) }\n",
         .runs = vec_gets()},
        {.test = "LowerBuiltins.AVecIsMadeWithItsAllocator",
         .source = "fn heap() -> Vec<u8> { return Vec.new() }\n"
                   "fn given(mem: Allocator) -> Vec<u8> => Vec.new_in(mem)\n"
                   "fn another(v: Vec<u8>) -> Vec<u8> => Vec.new_in(v.allocator())\n"
                   "fn asked() -> Allocator => Allocator.heap()\n",
         .runs = {on("main.heap", none, "vec [] capacity 0 provider 0"),
                  on("main.given", [] { return std::vector{lent(ir::eval::allocator(2))}; },
                     "vec [] capacity 0 provider 2", {}, {"allocator 2"}),
                  on("main.another", [] { return std::vector{lent(cases::byte_vec({}, 0, 1))}; },
                     "vec [] capacity 0 provider 1", {}, {"vec [] capacity 0 provider 1"}),
                  on("main.asked", none, "allocator 0")}},
        {.test = "LowerBuiltins.AGetReadsAnElementOrNone",
         .source = "fn f(v: View<u8>, i: usize) -> Option<u8> { return v.get(i) }\n",
         .runs = gets(true)},
        {.test = "LowerBuiltins.AGetReadsAnElementOrNone",
         .source = "fn f(v: [u8; 3], i: usize) -> Option<u8> { return v.get(i) }\n",
         .runs = gets(false)},
        {.test = "LowerBuiltins.AGetOfWhatIsNoParameter",
         .source = "const table: [u8; 3] = [4, 5, 6]\n"
                   "fn seven() -> u8 => 7\n"
                   "struct S { n: u8, bytes: [u8; 2] = [seven(), 8] }\n"
                   "const left_out: S = S { n: 1 }\n"
                   "fn three() -> [u8; 3] => [1, 2, 3]\n"
                   "fn of(o: Option<u8>) -> u8 => match o { .some(x) => x, .none => 0 }\n"
                   "fn constant(i: usize) -> u8 => of(table.get(i))\n"
                   "fn temporary(i: usize) -> u8 => of(three().get(i))\n"
                   "fn field(s: S, i: usize) -> u8 => of(s.bytes.get(i))\n"
                   "fn cut(v: View<u8>, i: usize) -> u8 => of(v[1..].get(i))\n"
                   "fn omitted(i: usize) -> u8 => of(left_out.bytes.get(i))\n",
         .runs = {on("main.constant", given({number(1)}), "5", {"of"}),
                  on("main.constant", given({number(3)}), "0", {"of"}),
                  on("main.temporary", given({number(2)}), "3", {"three", "of"}),
                  on("main.field",
                     [] { return std::vector{lent(parts({number(1), list({8, 9})})), number(1)}; },
                     "9", {"of"}, {"[1, [8, 9]]"}),
                  on("main.cut", cut_at(0), "9", {"of"}, {"[8, 9]"}),
                  on("main.cut", cut_at(1), "0", {"of"}, {"[8, 9]"}),
                  on("main.omitted", given({number(0)}), "7", {"S.bytes", "seven", "of"})}},
        {.test = "LowerBuiltins.AReturnedBuiltinIsBuiltInTheResult",
         .source = "enum E { bad }\n"
                   "fn plain(v: View<u8>) -> Option<u8> { return v.get(0) }\n"
                   "fn f(v: View<u8>) -> Option<u8> throws(E) { return v.get(0) }\n",
         .runs = {on("main.f", [] { return std::vector{viewed({6})}; }, "case 0(case 0(6))", {},
                     {"[6]"})}}};
}

// ----- Of lower_cleanup_test.cpp, the programs with a Vec -----

[[nodiscard]] inline std::vector<Program> vec_programs() {
    // Its String waits.
    return {
        {.test = "LowerCleanup.AVecIsCleanedAfterItsElements",
         .source = "import std.fs.{File}\nfn f(take x: Vec<File>) { }\n",
         .runs = {on("main.f",
                     [] { return std::vector{ir::eval::vec(2, {file(0, "f0"), file(1, "f1")})}; },
                     "nothing",
                     {"cleaned 1 f1", "cleaned 0 f0", "released 0 provider 0 size 16 align 8"})}},
        {.test = "LowerCleanup.WhatAVecGivesOrHoldsIsCleanedOnce",
         .source = "import std.fs.{File}\n"
                   "fn made(take a: File, take b: File, take c: File) throws(AllocError) {\n"
                   "    var files: Vec<File> = Vec.new()\n"
                   "    files.push(take a)?\n"
                   "    files.push(take b)?\n"
                   "    files.push(take c)?\n"
                   "    _ = files.remove(0)\n"
                   "    _ = files.pop()\n"
                   "}\n",
         .runs = {
             on("main.made", [] { return std::vector{file(1, "a"), file(2, "b"), file(3, "c")}; },
                "case 0",
                {"allocated 0 provider 0 size 8 align 8", "allocated 1 provider 0 size 16 align 8",
                 "released 0 provider 0 size 8 align 8", "allocated 2 provider 0 size 32 align 8",
                 "released 1 provider 0 size 16 align 8", "cleaned 1 a", "cleaned 3 c",
                 "cleaned 2 b", "released 2 provider 0 size 32 align 8"})}}};
}

// ----- Of lower_builtins_test.cpp, the operations that change a Vec -----

inline constexpr std::string_view kBuiltinHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Two { x: File, y: File }\n"
    "enum Fault { lost(File), other }\n"
    "fn open(name: str) -> File throws(IoError) { return File.open(name)? }\n"
    "fn lose(take file: File) -> File throws(Fault) { throw .lost(file) }\n"
    "fn give(take file: File) -> File throws(Fault) { return file }\n"
    "fn touch(file: File) { }\n"};

// A Result that is an AllocError.
inline constexpr std::string_view kNoMemory{"case 1(case 0)"};

[[nodiscard]] inline std::string with_helpers(std::string_view program) {
    return std::format("{}{}", kBuiltinHelpers, program);
}

// A lent Vec without room, and two files that the function takes.
[[nodiscard]] inline Arguments vec_and_two_files() {
    return [] { return std::vector{lent(ir::eval::vec(0)), file(1, "a"), file(2, "b")}; };
}

[[nodiscard]] inline std::vector<Program> change_programs() {
    const auto cloned = [] {
        return std::vector{lent(cases::byte_vec({7, 8}, 3)), lent(ir::eval::allocator(2))};
    };
    const auto held = [] { return std::vector{lent(cases::byte_vec({10, 20})), number(30)}; };
    const auto last = [](const std::vector<std::uint64_t>& of) -> Arguments {
        return [of = of] { return std::vector{lent(cases::byte_vec(of))}; };
    };
    const auto insert_at = [](std::uint64_t index) -> Arguments {
        return [index] {
            return std::vector{lent(ir::eval::vec(0)), number(index), file(1, "a"), file(2, "b")};
        };
    };
    const auto extended = [] {
        return std::vector{lent(cases::byte_vec({})), lent(cases::byte_vec({1, 2})), viewed({5})};
    };
    constexpr std::string_view kEmpty{"vec [] capacity 0 provider 0"};
    return {
        {.test = "LowerBuiltins.ACloneCopiesThroughTheAllocatorThatItIsGiven",
         .source = "fn f(v: Vec<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {\n"
                   "    return v.clone(mem)?\n"
                   "}\n",
         .runs = {on("main.f", cloned, "case 0(vec [7, 8] capacity 2 provider 2)",
                     {"allocated 1 provider 2 size 2 align 1"},
                     {"vec [7, 8] capacity 5 provider 0", "allocator 2"})}},
        {.test = "LowerBuiltins.InsertRemoveAndPopMoveTheElements",
         .source = "fn f(edit v: Vec<u8>, x: u8) -> u8 throws(AllocError) {\n"
                   "    v.insert(v.len, x)?\n"
                   "    v.insert(0, 1)?\n"
                   "    return v.remove(1)\n"
                   "}\n"
                   "fn last(edit v: Vec<u8>) -> Option<u8> => v.pop()\n",
         .runs = {on("main.f", held, "case 0(10)",
                     {"allocated 1 provider 0 size 4 align 1",
                      "released 0 provider 0 size 2 align 1"},
                     {"vec [1, 20, 30] capacity 4 provider 0"}),
                  on("main.last", last({1, 20, 30}), "case 0(30)", {},
                     {"vec [1, 20] capacity 3 provider 0"}),
                  on("main.last", last({}), "case 1", {}, {std::string{kEmpty}})}},
        {.test = "LowerBuiltins.AnInsertTakesItsValueAlsoWhereItFails",
         .source = with_helpers("fn f(edit files: Vec<File>, i: usize, take a: File, take b: File)"
                                " throws(AllocError) {\n"
                                "    files.insert(i, take a)?\n"
                                "    touch(b)\n"
                                "}\n"
                                "fn g(edit files: Vec<File>, i: usize) -> File {\n"
                                "    return files.remove(i)\n"
                                "}\n"),
         .runs = {failing_allocation(0, on("main.f", insert_at(0), std::string{kNoMemory},
                                           {"cleaned 1 a", "cleaned 2 b"}, {std::string{kEmpty}})),
                  on("main.f", insert_at(1), "trap index at 'files.insert(i, take a)'"),
                  on(
                      "main.g", [] { return std::vector{lent(ir::eval::vec(0)), number(0)}; },
                      "trap index at 'files.remove(i)'")}},
        {.test = "LowerBuiltins.AnExtendCopiesAVecAnArrayASliceOrAView",
         .source = "fn f(edit out: Vec<u8>, more: Vec<u8>, part: View<u8>) throws(AllocError) {\n"
                   "    let fixed: [u8; 2] = [3, 4]\n"
                   "    out.extend(more)?\n"
                   "    out.extend(fixed)?\n"
                   "    out.extend(fixed[1..])?\n"
                   "    out.extend(part)?\n"
                   "}\n",
         .runs = {
             on("main.f", extended, "case 0",
                {"allocated 1 provider 0 size 2 align 1", "allocated 2 provider 0 size 4 align 1",
                 "released 1 provider 0 size 2 align 1", "allocated 3 provider 0 size 8 align 1",
                 "released 2 provider 0 size 4 align 1"},
                {"vec [1, 2, 3, 4, 4, 5] capacity 8 provider 0", "vec [1, 2] capacity 2 provider 0",
                 "[5]"})}}};
}

[[nodiscard]] inline std::vector<Program> push_programs() {
    constexpr std::string_view kEmpty{"vec [] capacity 0 provider 0"};
    constexpr std::string_view kOne{"vec [file 1 a] capacity 1 provider 0"};
    constexpr std::string_view kFirst{"allocated 0 provider 0 size 8 align 8"};
    std::vector<Program> all;

    const Arguments two = vec_and_two_files();
    all.push_back(
        {.test = "LowerBuiltins.APushTakesItsValueAlsoWhereItFails",
         .source = with_helpers("fn f(edit files: Vec<File>, take first: File, take second: File)"
                                " throws(AllocError) {\n"
                                "    files.push(take first)?\n"
                                "    files.push(take second)?\n"
                                "}\n"),
         .runs = {on("main.f", two, std::string{cases::kDone},
                     {kFirst, "allocated 1 provider 0 size 16 align 8",
                      "released 0 provider 0 size 8 align 8"},
                     {"vec [file 1 a, file 2 b] capacity 2 provider 0"}),
                  failing_allocation(0, on("main.f", two, std::string{kNoMemory},
                                           {"cleaned 1 a", "cleaned 2 b"}, {std::string{kEmpty}})),
                  failing_allocation(1, on("main.f", two, std::string{kNoMemory},
                                           {kFirst, "cleaned 2 b"}, {std::string{kOne}}))}});

    for (const std::string_view push :
         {"files.push(take file) catch { }", "_ = files.push(take file)",
          "match files.push(take file) { .ok() => { }, .err(_) => { } }"}) {
        all.push_back({.test = "LowerBuiltins.TheResultOfAPushIsHandledInEveryWay",
                       .source = with_helpers(
                           std::format("fn f(edit files: Vec<File>, take file: File, "
                                       "take other: File) {{\n    {}\n    touch(other)\n}}\n",
                                       push)),
                       .runs = {failing_allocation(0, on("main.f", two, "nothing",
                                                         {"cleaned 1 a", "touch", "cleaned 2 b"},
                                                         {std::string{kEmpty}})),
                                on("main.f", two, "nothing", {kFirst, "touch", "cleaned 2 b"},
                                   {std::string{kOne}})}});
    }

    all.push_back(
        {.test = "LowerBuiltins.ACopyValueStaysUsableAfterAPush",
         .source = with_helpers("fn f(edit out: Vec<u8>, x: u8) -> u8 throws(AllocError) {\n"
                                "    out.push(x)?\n"
                                "    out.push(7)?\n"
                                "    return x\n"
                                "}\n"),
         .runs = {
             on("main.f", [] { return std::vector{lent(cases::byte_vec({1})), number(5)}; },
                "case 0(5)",
                {"allocated 1 provider 0 size 2 align 1", "released 0 provider 0 size 1 align 1",
                 "allocated 2 provider 0 size 4 align 1", "released 1 provider 0 size 2 align 1"},
                {"vec [1, 5, 7] capacity 4 provider 0"})}});

    const Arguments pairs = [] { return std::vector{lent(ir::eval::vec(0))}; };
    Run no_second = on("main.f", pairs, "case 1(case 0)",
                       {"open", "opened 1 x", "open", "cleaned 1 x"}, {std::string{kEmpty}});
    no_second.script.failing_opens = {1};
    all.push_back(
        {.test = "LowerBuiltins.APushOfAFreshValue",
         .source = with_helpers("fn f(edit pairs: Vec<Two>) throws(IoError) {\n"
                                "    _ = pairs.push(Two { x: open(\"x\")?, y: open(\"y\")? })\n"
                                "}\n"),
         .runs = {std::move(no_second),
                  failing_allocation(0, on("main.f", pairs, std::string{cases::kDone},
                                           {"open", "opened 1 x", "open", "opened 2 y",
                                            "cleaned 2 y", "cleaned 1 x"},
                                           {std::string{kEmpty}})),
                  on("main.f", pairs, std::string{cases::kDone},
                     {"open", "opened 1 x", "open", "opened 2 y",
                      "allocated 0 provider 0 size 16 align 8"},
                     {"vec [[file 1 x, file 2 y]] capacity 1 provider 0"})}});

    all.push_back(
        {.test = "LowerBuiltins.AReserveMakesRoomForPushesThatCannotFail",
         .source = with_helpers("fn f(edit files: Vec<File>, take a: File, take b: File)"
                                " throws(AllocError) {\n"
                                "    files.reserve(2)?\n"
                                "    files.push_reserved(take a)\n"
                                "    files.push_reserved(take b)\n"
                                "}\n"),
         .runs = {failing_allocation(0, on("main.f", two, std::string{kNoMemory},
                                           {"cleaned 2 b", "cleaned 1 a"}, {std::string{kEmpty}})),
                  on("main.f", two, std::string{cases::kDone},
                     {"allocated 0 provider 0 size 16 align 8"},
                     {"vec [file 1 a, file 2 b] capacity 2 provider 0"})}});

    const auto with_spare = [](std::uint64_t spare) -> Arguments {
        return [spare] {
            return std::vector{lent(ir::eval::vec(0, {file(3, "c")}, spare)), file(1, "a"),
                               file(2, "b")};
        };
    };
    all.push_back(
        {.test = "LowerBuiltins.APushReservedWithoutCapacityTraps",
         .source = with_helpers("fn f(edit files: Vec<File>, take a: File, take b: File) {\n"
                                "    let held = b\n"
                                "    files.push_reserved(take a)\n"
                                "    touch(held)\n"
                                "}\n"),
         .runs = {on("main.f", with_spare(0), "trap no capacity at 'files.push_reserved(take a)'"),
                  on("main.f", with_spare(1), "nothing", {"touch", "cleaned 2 b"},
                     {"vec [file 3 c, file 1 a] capacity 2 provider 0"})}});

    all.push_back(
        {.test = "LowerBuiltins.AClearCleansTheElementsFromTheLastAndKeepsTheRoom",
         .source = with_helpers("fn f(edit pairs: Vec<Two>, take next: Two) throws(AllocError) {\n"
                                "    pairs.clear()\n"
                                "    pairs.push(take next)?\n"
                                "}\n"),
         .runs = {on("main.f",
                     [] {
                         return std::vector{
                             lent(ir::eval::vec(0, {parts({file(1, "a"), file(2, "b")}),
                                                    parts({file(3, "c"), file(4, "d")})})),
                             parts({file(5, "e"), file(6, "f")})};
                     },
                     std::string{cases::kDone},
                     {"cleaned 4 d", "cleaned 3 c", "cleaned 2 b", "cleaned 1 a"},
                     {"vec [[file 5 e, file 6 f]] capacity 2 provider 0"})}});

    all.push_back(
        {.test = "LowerBuiltins.AVecThatIsAPartIsClearedWhereItIs",
         .source = with_helpers("struct S {\n"
                                "    n: u8\n"
                                "    files: Vec<File>\n"
                                "    edit fn reset() { files.clear() }\n"
                                "}\n"
                                "fn f(edit s: S, edit rows: Vec<Vec<File>>, i: usize) {\n"
                                "    s.reset()\n"
                                "    rows[i].clear()\n"
                                "}\n"),
         .runs = {on("main.f",
                     [] {
                         return std::vector{
                             lent(parts({number(9), ir::eval::vec(0, {file(1, "a")})})),
                             lent(ir::eval::vec(2, {ir::eval::vec(3, {file(4, "b")}),
                                                    ir::eval::vec(5, {file(6, "c")})})),
                             number(1)};
                     },
                     "nothing", {"S.reset", "cleaned 1 a", "cleaned 6 c"},
                     {"[9, vec [] capacity 1 provider 0]",
                      "vec [vec [file 4 b] capacity 1 provider 0, vec [] capacity 1 provider 0] "
                      "capacity 2 provider 0"})}});

    const Arguments rows = [] {
        return std::vector{
            ir::eval::vec(0, {ir::eval::vec(1, {file(2, "a")}), ir::eval::vec(3, {file(4, "b")})}),
            file(5, "c")};
    };
    all.push_back(
        {.test = "LowerBuiltins.AVecIsCleanedAfterItsElementsFromTheLast",
         .source = with_helpers("fn f(take rows: Vec<Vec<File>>, take file: File)"
                                " throws(AllocError) {\n"
                                "    rows[0].push(take file)?\n"
                                "}\n"),
         .runs = {
             on("main.f", rows, std::string{cases::kDone},
                {"allocated 3 provider 0 size 16 align 8", "released 1 provider 0 size 8 align 8",
                 "cleaned 4 b", "released 2 provider 0 size 8 align 8", "cleaned 5 c",
                 "cleaned 2 a", "released 3 provider 0 size 16 align 8",
                 "released 0 provider 0 size 64 align 8"}),
             failing_allocation(
                 0, on("main.f", rows, std::string{kNoMemory},
                       {"cleaned 5 c", "cleaned 4 b", "released 2 provider 0 size 8 align 8",
                        "cleaned 2 a", "released 1 provider 0 size 8 align 8",
                        "released 0 provider 0 size 64 align 8"}))}});
    return all;
}

// The reserves that are refused, and two that take no more memory than a test can have.
[[nodiscard]] inline std::vector<Program> reserve_programs() {
    constexpr std::uint64_t kLimit = 0x7FFF'FFFF'FFFF'FFFF;
    constexpr std::uint64_t kMax = 0xFFFF'FFFF'FFFF'FFFF;

    struct Row {
        std::string_view element;
        std::uint64_t more;
        std::string_view room;  // of the event of the block; none for no memory
        bool reserved;
    };

    constexpr std::array kReserves{
        Row{.element = "u64", .more = kMax, .room = {}, .reserved = false},
        Row{.element = "u8", .more = kLimit + 1, .room = {}, .reserved = false},
        Row{.element = "u64", .more = (kLimit / 8) + 1, .room = {}, .reserved = false},
        Row{.element = "Wide", .more = (kLimit / 32) + 1, .room = {}, .reserved = false},
        Row{.element = "Gap", .more = kMax, .room = {}, .reserved = true},
        Row{.element = "Wide",
            .more = 3,
            .room = "allocated 0 provider 0 size 96 align 8",
            .reserved = true}};
    std::vector<Program> all;
    for (const Row& row : kReserves) {
        const std::uint64_t more = row.more;
        const Arguments arguments = [more] {
            return std::vector{lent(ir::eval::vec(0)), number(more)};
        };
        std::vector<std::string_view> events;
        if (!row.room.empty()) {
            events.push_back(row.room);
        }
        const std::uint64_t capacity = row.reserved ? more : 0;
        all.push_back(
            {.test = "LowerBuiltins.AReserveBeyondAddressableCapacityFails",
             .source = std::format("struct Wide {{ a: u64, b: [u32; 6] }}\n"
                                   "struct Gap {{ gap: void }}\n"
                                   "fn f(edit b: Vec<{}>, n: usize)"
                                   " throws(AllocError) {{\n    b.reserve(n)?\n}}\n",
                                   row.element),
             .runs = {on("main.f", arguments, std::string{row.reserved ? cases::kDone : kNoMemory},
                         events, {std::format("vec [] capacity {} provider 0", capacity)})}});
    }
    return all;
}

// ----- Of lower_corpus_test.cpp, the cases that push -----

[[nodiscard]] inline std::vector<Program> push_corpus_programs() {
    const Arguments encoded = [] { return std::vector{lent(ir::eval::vec(0)), ir::eval::vec(1)}; };
    constexpr std::string_view kOne{"allocated 0 provider 0 size 1 align 1"};
    constexpr std::string_view kTwo{"allocated 1 provider 0 size 2 align 1"};
    constexpr std::string_view kFirstGone{"released 0 provider 0 size 1 align 1"};
    const Arguments stored = [] {
        return std::vector{lent(ir::eval::vec(0)), file(1, "a"), file(2, "b")};
    };
    constexpr std::string_view kGrown{"allocated 0 provider 0 size 8 align 8"};
    return {
        {.test = "LowerCorpus.EncodeWithEachPushFailingInTurn",
         .source = "fn encode(edit out: Vec<u8>, take spare: Vec<u8>) throws(AllocError) {\n"
                   "    out.push(1)?\n"
                   "    out.push(2)?\n"
                   "    out.push(3)?\n"
                   "}\n",
         .runs = {on("main.encode", encoded, std::string{cases::kDone},
                     {kOne, kTwo, kFirstGone, "allocated 2 provider 0 size 4 align 1",
                      "released 1 provider 0 size 2 align 1"},
                     {"vec [1, 2, 3] capacity 4 provider 0"}),
                  failing_allocation(0, on("main.encode", encoded, std::string{kNoMemory}, {},
                                           {"vec [] capacity 0 provider 0"})),
                  failing_allocation(1, on("main.encode", encoded, std::string{kNoMemory}, {kOne},
                                           {"vec [1] capacity 1 provider 0"})),
                  failing_allocation(2, on("main.encode", encoded, std::string{kNoMemory},
                                           {kOne, kTwo, kFirstGone},
                                           {"vec [1, 2] capacity 2 provider 0"}))}},
        {.test = "LowerCorpus.StoreWithEachPushFailingInTurn",
         .source = "import std.fs.{File}\n"
                   "fn store(edit files: Vec<File>, take file: File) throws(AllocError) {\n"
                   "    files.push(take file)?\n"
                   "}\n"
                   "fn store_two(edit files: Vec<File>, take first: File, take second: File)"
                   " throws(AllocError) {\n"
                   "    files.push(take first)?\n"
                   "    files.push(take second)?\n"
                   "}\n",
         .runs = {
             on("main.store", [] { return std::vector{lent(ir::eval::vec(0)), file(1, "a")}; },
                std::string{cases::kDone}, {kGrown}, {"vec [file 1 a] capacity 1 provider 0"}),
             failing_allocation(
                 0,
                 on("main.store", [] { return std::vector{lent(ir::eval::vec(0)), file(1, "a")}; },
                    std::string{kNoMemory}, {"cleaned 1 a"}, {"vec [] capacity 0 provider 0"})),
             on("main.store_two", stored, std::string{cases::kDone},
                {kGrown, "allocated 1 provider 0 size 16 align 8",
                 "released 0 provider 0 size 8 align 8"},
                {"vec [file 1 a, file 2 b] capacity 2 provider 0"}),
             failing_allocation(0, on("main.store_two", stored, std::string{kNoMemory},
                                      {"cleaned 1 a", "cleaned 2 b"},
                                      {"vec [] capacity 0 provider 0"})),
             failing_allocation(1, on("main.store_two", stored, std::string{kNoMemory},
                                      {kGrown, "cleaned 2 b"},
                                      {"vec [file 1 a] capacity 1 provider 0"}))}}};
}

// ----- Two modules -----

inline constexpr std::string_view kMath{"pub fn factorial(n: u64) -> u64 {\n"
                                        "    if n == 0 { return 1 }\n"
                                        "    return n * factorial(n - 1)\n"
                                        "}\n"};

// The other module is "math", with kMath.
[[nodiscard]] inline std::vector<Case> module_cases() {
    const std::string_view source{"import math\n"
                                  "fn f(n: u64) -> u64 { return math.factorial(n) }"};
    Events events{"called main.f"};
    events.insert(events.end(), 6, "called math.factorial");
    return {cases::scalar_case("LowerScalars.CallsAcrossModulesAndToItself", source, "main.f",
                               {number(5)}, "120", std::move(events))};
}

// ----- The list -----

struct Listed {
    std::string test;
    // Of a group of cases, all as "view_cases", or one as "view_cases: past the end". A copied
    // program is a case with the name of its test. None: no run of the test is native.
    Strings native;
    // Why some or all of its runs are not, or why there is none.
    std::string_view why_not;
};

inline constexpr std::string_view kTooLarge{"a value that has no room in the native layout"};
inline constexpr std::string_view kTestBlock{"a test block, which nex build leaves out"};
inline constexpr std::string_view kNoIr{"a function that has no IR yet (NX1001)"};
inline constexpr std::string_view kNoRun{"the test runs no program"};
inline constexpr std::string_view kTwoModules{"a case here has one module"};
inline constexpr std::string_view kByHand{
    "a graph that the test writes by hand, which has no source"};

// The names of the runs of one group, for a test of LowerCleanup.
[[nodiscard]] inline Listed cleanup(std::string_view test, std::string_view group,
                                    const std::vector<std::string_view>& names,
                                    std::string_view why_not = {}) {
    Strings native;
    native.reserve(names.size());
    for (const std::string_view name : names) {
        native.push_back(std::format("{}: {}", group, name));
    }
    return {.test = std::format("LowerCleanup.{}", test),
            .native = std::move(native),
            .why_not = why_not};
}

// The same test in a group of copied programs.
[[nodiscard]] inline Listed copied(std::string_view test, std::string_view group,
                                   std::string_view why_not = {}) {
    return {.test = std::string{test},
            .native = {std::format("{}: {}", group, test)},
            .why_not = why_not};
}

[[nodiscard]] inline std::vector<Listed> left_out(std::string_view suite, std::string_view why_not,
                                                  const std::vector<std::string_view>& tests) {
    std::vector<Listed> all;
    all.reserve(tests.size());
    for (const std::string_view test : tests) {
        all.push_back(
            {.test = std::format("{}.{}", suite, test), .native = {}, .why_not = why_not});
    }
    return all;
}

[[nodiscard]] inline std::vector<Listed> scalar_tests() {
    std::vector<Listed> all{
        copied("LowerScalars.Literals", "scalar_programs"),
        copied("LowerScalars.EachArithmeticOperator", "scalar_programs"),
        copied("LowerScalars.EachComparison", "scalar_programs"),
        copied("LowerScalars.ConversionsKeepTheValue", "scalar_programs"),
        copied("LowerScalars.AConversionOfALiteralAndOfAnUntypedConstant", "scalar_programs"),
        copied("LowerScalars.OverflowTrapsAtTheOperation", "scalar_programs"),
        // Of each signed type.
        {.test = "LowerScalars.TheMinimumByMinusOne",
         .native = {"signed_cases: least / -1", "signed_cases: least % -1",
                    "signed_cases: least / 0", "signed_cases: least % 0"},
         .why_not = {}},
        copied("LowerScalars.AssertTrapsWhenItIsFalse", "scalar_programs"),
        copied("LowerScalars.TheRightOperandRunsOnlyWhereItDecides", "control_programs"),
        copied("LowerScalars.WhatIsOnNoPathIsUnreachable", "control_programs"),
        copied("LowerScalars.WhatFollowsAReturnMovesNothing", "control_programs"),
        copied("LowerScalars.ElseIfTakesOneBranch", "control_programs"),
        copied("LowerScalars.NestedLoops", "control_programs"),
        copied("LowerScalars.ArgumentsRunFromTheLeftAndTheBoundsOnce", "control_programs"),
        copied("LowerScalars.CallsAcrossModulesAndToItself", "module_cases"),
        copied("LowerScalars.AnEditParameterChangesTheVariableOfTheCaller", "control_programs"),
        copied("LowerScalars.MethodsAndFieldDefaultsAreFunctions", "control_programs"),
        copied("LowerScalars.AReceiverOfVoidIsLeftOut", "control_programs"),
        copied("LowerScalars.ArgumentsOfVoidAreLeftOut", "control_programs"),
        copied("LowerScalars.AnIndexIsCheckedAgainstTheLength", "index_programs"),
        copied("LowerScalars.BoundsFromTheEnd", "index_programs"),
        copied("LowerScalars.ASubtractionFromALengthOverflows", "index_programs"),
        copied("LowerScalars.RangesOutsideTheLengthTrap", "index_programs"),
        copied("LowerScalars.AViewPointsIntoTheStorageOfTheCaller", "index_programs"),
        copied("LowerScalars.AWriteThroughAnExclusiveViewIsSeenByTheCaller", "index_programs"),
        copied("LowerScalars.IndexesOfIndexesRunFromTheLeft", "index_programs"),
        copied("LowerScalars.AnIndexedWriteChecksBeforeItsRightSide", "index_programs"),
        copied("LowerScalars.ARangeOfAStr", "str_programs"),
        copied("LowerScalars.ARangeOfAStrThatCutsACharacterTraps", "str_programs"),
        {.test = "LowerScalars.ARangeOfAStrWithTwoBoundsChecksBoth",
         .native = {"cut_cases", "str_programs: LowerScalars.ARangeOfAStrWithTwoBoundsChecksBoth"},
         .why_not = {}},
        copied("LowerScalars.ARangeOfAnyStrIsCheckedForCharacters", "str_programs"),
        copied("LowerScalars.OnlyARangeOfAStrIsCheckedForCharacters", "index_programs"),
        copied("LowerScalars.ScalarConstants", "constant_programs"),
        copied("LowerScalars.AStrConstantIsStoredOnce", "constant_programs"),
        copied("LowerScalars.AnArrayConstantIsOneGlobal", "constant_programs"),
        copied("LowerScalars.AViewOfStaticDataOutlivesItsStatement", "constant_programs"),
        copied("LowerScalars.AnUntypedArrayConstantAtTwoTypes", "constant_programs"),
        copied("LowerScalars.WhatHasNoIrYetIsReportedOnceForEachFunction", "control_programs",
               kNoIr),
        copied("LowerScalars.ADeepType", "deep_programs")};
    all.append_range(left_out("LowerScalars", kTestBlock,
                              {"ATestBlockIsAFunction", "TestsOfOneDescriptionAreToldApart"}));
    all.append_range(left_out("LowerScalars", kNoRun,
                              {"AConstantWithNoValueIsAFaultOfTheCompiler",
                               "AGenericFunctionIsReportedAtItsNameAndAtItsCalls",
                               "TheLimitKeepsTheFirstReportsAndAddsANote",
                               "TheCodeHasARowThatSaysItIsALimitOfTheCompiler",
                               "FunctionsAreInModuleThenSourceOrder"}));
    return all;
}

[[nodiscard]] inline std::vector<Listed> aggregate_tests() {
    std::vector<Listed> all{
        {.test = "LowerAggregates.TheFourRowsOfTheDecoder",
         .native = {"decoder_cases"},
         .why_not = {}},
        {.test = "LowerAggregates.TheDecoderOnEveryFirstByte",
         .native = {"first_byte_cases", "lone_byte_cases"},
         .why_not = {}},
        copied("LowerAggregates.AStructAndItsMethods", "aggregate_programs"),
        copied("LowerAggregates.NestedPartsAreReadAndWritten", "aggregate_programs"),
        copied("LowerAggregates.FieldsAndThenDefaults", "aggregate_programs"),
        copied("LowerAggregates.TheOrderOfAnAssignment", "aggregate_programs"),
        copied("LowerAggregates.AWriteToAPartOfATemporaryRunsItsRightSideFirst",
               "temporary_write_program"),
        copied("LowerAggregates.AnArrayLiteralAndItsSpreads", "aggregate_programs"),
        copied("LowerAggregates.AMatchTakesTheFirstArmThatFits", "aggregate_programs"),
        copied("LowerAggregates.AMatchOnATemporary", "aggregate_programs"),
        copied("LowerAggregates.AnOptionInsideAResult", "aggregate_programs"),
        copied("LowerAggregates.ACopyEnumIsLentToAReadParameter", "aggregate_programs"),
        copied("LowerAggregates.AnErrorLeavesAtOnce", "result_programs"),
        copied("LowerAggregates.CatchGivesTheFallbackOnlyOnAnError", "result_programs"),
        copied("LowerAggregates.AnErrorOfTheLibrary", "result_programs"),
        copied("LowerAggregates.AResultIsTheSameWhereverItIsBuilt", "result_programs"),
        copied("LowerAggregates.AWrappedErrorIsLoweredAsACatchThatThrowsTheCase",
               "result_programs"),
        copied("LowerAggregates.StructAndCaseConstantsAreGlobals", "struct_constant_programs"),
        copied("LowerAggregates.AConstantTakesOmittedFieldsFromTheirDefaults", "default_programs"),
        copied("LowerAggregates.APartOfAConstantIsCopied", "struct_constant_programs"),
        copied("LowerAggregates.ConstantsOfTheOtherCases", "struct_constant_programs"),
        copied("LowerAggregates.AReadOfAConstantMakesOnlyThePartThatIsRead", "default_programs"),
        copied("LowerAggregates.ADefaultOfVoidInAConstantRuns", "void_default_programs"),
        copied("LowerAggregates.ADefaultOfVoidRunsInTheOrderOfTheFields", "void_default_programs"),
        copied("LowerAggregates.AReadOfAVoidFieldRunsItsDefaultAlone", "void_default_programs"),
        copied("LowerAggregates.ThePartsOfAConstantThatTakeNoDefaultAreStoredOnce",
               "default_programs"),
        copied("LowerAggregates.APartThatAConstantHoldsTwiceIsMadeOnce", "default_programs"),
        copied("LowerAggregates.AMatchOnAPartOfAConstant", "default_programs"),
        copied("LowerAggregates.ADefaultThatNeedsItselfThroughAConstantIsNotLowered",
               "default_programs", kNoIr),
        copied("LowerAggregates.ARecursiveFunctionMayUseAnOmittedDefault", "default_programs"),
        copied("LowerAggregates.TheDefaultsOfAConstantRunFromTheLeft", "default_programs"),
        copied("LowerAggregates.AConstantArgumentIsMadeInItsPlace", "default_programs"),
        copied("LowerAggregates.AViewOfAConstantWithAnOmittedDefaultIsNotLowered",
               "default_programs", kNoIr),
        copied("LowerAggregates.AViewOfAPayloadOfAnOmittedDefaultIsNotLowered", "default_programs",
               kNoIr),
        copied("LowerAggregates.AConstantWithAnOmittedDefaultAndAMatchEdit", "default_programs",
               kNoIr),
        copied("LowerAggregates.TypesThatHoldThemselves", "aggregate_programs"),
        copied("LowerAggregates.PartsOfVoid", "aggregate_programs", kNoIr)};
    all.append_range(left_out("LowerAggregates", kTestBlock,
                              {"AnErrorInATestIsAFailure", "AnErrorOfVoidInATestIsAFailure"}));
    all.append_range(
        left_out("LowerAggregates", kNoRun,
                 {"AFreshValueIsBuiltInTheResult", "TheTypesAreInSourceOrder",
                  "LongTypesHaveNamesOfTheirOwn", "ADeepStruct", "AGenericStructIsNotLowered",
                  "ACallThatMayStoreAViewOfAnOmittedDefaultIsNotLowered",
                  "ACallThatStoresNoViewOfAnOmittedDefaultIsLowered"}));
    return all;
}

[[nodiscard]] inline std::vector<Listed> builtin_tests() {
    std::vector<Listed> all{
        copied("LowerBuiltins.AGetReadsAnElementOrNone", "builtin_programs"),
        copied("LowerBuiltins.AVecIsMadeWithItsAllocator", "builtin_programs"),
        copied("LowerBuiltins.AGetOfWhatIsNoParameter", "builtin_programs"),
        copied("LowerBuiltins.AReturnedBuiltinIsBuiltInTheResult", "builtin_programs"),
        copied("LowerBuiltins.APushTakesItsValueAlsoWhereItFails", "push_programs"),
        copied("LowerBuiltins.TheResultOfAPushIsHandledInEveryWay", "push_programs"),
        copied("LowerBuiltins.ACopyValueStaysUsableAfterAPush", "push_programs"),
        copied("LowerBuiltins.APushOfAFreshValue", "push_programs"),
        copied("LowerBuiltins.AReserveMakesRoomForPushesThatCannotFail", "push_programs"),
        copied("LowerBuiltins.APushReservedWithoutCapacityTraps", "push_programs"),
        copied("LowerBuiltins.AClearCleansTheElementsFromTheLastAndKeepsTheRoom", "push_programs"),
        copied("LowerBuiltins.AVecThatIsAPartIsClearedWhereItIs", "push_programs"),
        copied("LowerBuiltins.AVecIsCleanedAfterItsElementsFromTheLast", "push_programs"),
        copied("LowerBuiltins.ACloneCopiesThroughTheAllocatorThatItIsGiven", "change_programs"),
        copied("LowerBuiltins.InsertRemoveAndPopMoveTheElements", "change_programs"),
        copied("LowerBuiltins.AnInsertTakesItsValueAlsoWhereItFails", "change_programs"),
        copied("LowerBuiltins.AnExtendCopiesAVecAnArrayASliceOrAView", "change_programs"),
        copied("LowerBuiltins.AReserveBeyondAddressableCapacityFails", "reserve_programs",
               "the reserves that succeed near the limit would take that much memory")};
    all.append_range(left_out("LowerBuiltins", kTooLarge, {"APushBeyondAddressableCapacityFails"}));
    all.append_range(
        left_out("LowerBuiltins", kTestBlock,
                 {"TheTestsOfThePayloadDecoderPass", "AFailedExpectationIsRecordedAndTheTestGoesOn",
                  "AFailureRecordsItsSiteAndValues", "AnErrorIsRecordedAfterTheCleanup",
                  "AnExpectedErrorMayBeOfAnyType", "WhatAnExpectationReadIsCleanedOnce"}));
    all.append_range(left_out("LowerBuiltins", kNoRun, {"EveryOtherBuiltinIsNotLowered"}));
    return all;
}

[[nodiscard]] inline std::vector<Listed> cleanup_tests() {
    std::vector<Listed> all{
        cleanup("BindingsThenParametersAreCleanedInReverse", "binding_programs",
                {"bindings, then parameters", "the second open fails", "the first open fails"}),
        cleanup("WhatIsKnownToBeHeldIsDroppedWithoutATest", "binding_programs",
                {"a parameter that moved to a binding"}),
        cleanup("ReturnAndThrowCleanTheInnerScopesFirst", "binding_programs",
                {"a return from an inner scope", "a throw from an inner scope",
                 "the end of the function"}),
        cleanup("ABlockCleansWhatItDeclared", "binding_programs",
                {"a block in a loop", "the second pass fails"}),
        cleanup("TheReceiverFollowsItsMode", "binding_programs", {"a receiver of each mode"}),
        cleanup("WhatIsReturnedIsNotCleaned", "binding_programs",
                {"the first is returned", "the second is returned"}),
        cleanup("AValueMovedOnOneBranchIsCleanedWhereItIsHeld", "move_programs",
                {"moved on this branch", "moved on the other"}),
        cleanup("AFlagStartsAnewInEachPass", "move_programs",
                {"a flag starts anew in each pass", "an exit where x is moved",
                 "an exit where x is held"}),
        cleanup("AMoveInOnePassIsSeenInTheNext", "move_programs",
                {"left in the first pass", "left in the second pass", "left where x is moved",
                 "a store to a moved x"}),
        cleanup("QuestionCatchAndDiscardMoveTheirOperand", "move_programs",
                {"? moves its operand", "a discard moves its operand", "? passes an error on",
                 "catch moves its operand", "catch moves its handler"}),
        cleanup("ACloseConsumesAlsoWhereItFails", "move_programs",
                {"a close", "a close that fails consumes too", "a failed close on this branch",
                 "a close on the other branch"}),
        cleanup("TemporariesAreCleanedInReverseAtTheEndOfTheirStatement", "temporary_programs",
                {"temporaries at the end of their statement", "the second argument fails",
                 "the same in the next statement"}),
        cleanup("OnlyThePartsThatAreBuiltAreCleaned", "temporary_programs",
                {"all parts are built", "one part is built", "no part is built"}),
        cleanup("AJoinedValueIsCleanedByWhenItIsMade", "temporary_programs",
                {"a joined value of the handler", "a joined value of the operand"}),
        cleanup("NestedJoinsAreCleanedByWhenTheyAreMade", "temporary_programs",
                {"no join runs", "the outer join runs", "both joins run", "the inner join fails"}),
        cleanup("AnExitCleansTheBindingOfAHandlerInItsPlace", "handler_programs",
                {"the error ends with its handler", "an exit cleans it in its place",
                 "an exit with the error alone"}),
        cleanup("WhatAnExitDroppedEarlyIsNotDroppedAgain", "handler_programs",
                {"an argument after the handler", "an exit from the handler",
                 "an exit after the handler", "the one exit from the handler",
                 "the exit after it"}),
        cleanup(
            "AScrutineeIsCleanedAfterItsArms", "temporary_programs",
            {"a scrutinee after its arm", "a scrutinee that is an error", "an exit from an arm"}),
        cleanup("AnOperandThatDidNotRunHasNothingToClean", "temporary_programs",
                {"an operand of every second pass", "an operand that fails"}),
        cleanup("AStoreMakesTheNewValueAndThenCleansTheOld", "store_programs",
                {"the new value, then the old", "no new value", "stores to parameters",
                 "an edit parameter that is kept"}),
        cleanup("AStoreToAPartCleansWhatWasThere", "part_store_programs", {"two fields"}),
        cleanup("AStoreToAnElementCleansWhatWasThere", "part_store_programs",
                {"an element", "no element"}),
        cleanup("AStoreToAPartOfALocalAndOfTheReceiver", "store_programs",
                {"a part of a local and of the receiver"}),
        cleanup("AStoreToAPartWhoseRightSideFailsKeepsTheOldValue", "part_store_programs",
                {"a field without a new value", "an element without a new value"}),
        cleanup("AStoreToAFieldOfAnElement", "part_store_programs",
                {"a field of an element", "a field of no element"}),
        cleanup("AStoreToAFieldOfATemporary", "temporary_store_program",
                {"a field of a temporary", "no new value", "no temporary", "half a temporary"}),
        cleanup("AStoreToAMovedVarCleansNothing", "store_programs",
                {"a store to what its value was made of", "a store to a moved var",
                 "a store to a held var"}),
        cleanup("AHandlerThatConvertsTheErrorTransfersTheFileOnce", "error_programs",
                {"a handler that converts the error", "the converted error"}),
        cleanup("AnErrorThatOwnsAFileIsPassedOnOrCleaned", "error_programs",
                {"an error that owns a File is passed on", "it is cleaned with its binding",
                 "it is cleaned without a name"}),
        cleanup("AnErrorThatOwnsAFileIsWrappedInAnother", "error_programs",
                {"it is wrapped in another"}),
        cleanup("ThePartsOfAValueAreCleanedInReverse", "part_programs",
                {"fields", "elements", "parts of parts"}),
        cleanup("TheActiveCaseIsCleaned", "part_programs",
                {"a case of nothing", "payloads", "the fields of a payload", "some", "none", "ok",
                 "err"}),
        cleanup("AFreshResultIsBuiltInPlaceAndANamedOneIsMoved", "error_programs",
                {"results that are built in place or moved", "a discarded error"}),
        cleanup("ADefaultMakesAValueThatIsCleaned", "error_programs", {"the default of a field"}),
        cleanup("AConstantWithCleanupIsNotLowered", "error_programs", {"a File that is not there"},
                kNoIr)};
    all.push_back(cleanup("AMovedFieldIsSkippedAndTheRestAreCleanedInReverse", "field_programs",
                          {"one field moved", "two fields moved", "every field moved"}));
    all.push_back(cleanup("AStoreFillsAFieldAgain", "field_programs",
                          {"a moved field filled", "a held field replaced"}));
    all.push_back(cleanup("AStoreToTheWholeDropsWhatIsStillHeld", "field_programs",
                          {"a store to the whole"}));
    all.push_back(
        cleanup("AFieldMovedOnOneBranchHasAFlag", "field_programs",
                {"no way taken", "b moved on a way", "c moved on a way", "b replaced on a way"}));
    all.push_back(cleanup("AStoreAfterAMoveOnOneBranchDropsOnlyWhatIsHeld", "field_programs",
                          {"a field that is held", "a field that was moved", "a whole that is held",
                           "a whole with a field moved", "a whole that was moved"}));
    all.push_back(cleanup("TheWholeIsTestedBeforeItsFields", "field_programs",
                          {"neither", "a field on one way", "the whole on one way"}));
    all.push_back(
        cleanup("AQuestionMarkAfterAMoveDropsWhatIsHeld", "field_programs", {"a ? after a move"}));
    all.push_back(cleanup("ALoopCarriesTheStateOfItsFields", "field_programs",
                          {"a loop that refills", "a binding of a loop body"}));
    all.push_back(cleanup("ATakeParameterAndSelfAreCleanedFieldByField", "field_programs",
                          {"a take parameter and self"}));
    all.push_back(cleanup("AMovedFieldWithNothingToCleanIsNotDroppedWithItsValue", "field_programs",
                          {"nothing done", "moved", "replaced"}));
    all.push_back(cleanup("EveryExitBetweenAMoveAndItsRefillDropsWhatIsHeld", "field_exit_programs",
                          {"the end", "return", "throw", "a return from a catch", "a leaving arm",
                           "a throw from a catch", "a trap cleans nothing"}));
    all.push_back(copied("LowerCleanup.WhatAVecGivesOrHoldsIsCleanedOnce", "vec_programs"));
    all.push_back(copied("LowerCleanup.AVecIsCleanedAfterItsElements", "vec_programs"));
    all.push_back(copied("LowerCleanup.AnErrorThatOwnsAFileIsWrappedByQuestionAndCleanedOnce",
                         "result_programs"));
    all.append_range(left_out("LowerCleanup", kTestBlock, {"AFailedTestCleansItsErrorOnce"}));
    all.push_back(cleanup("ReplaceCleansNothingInTheCall", "replace_programs",
                          {"a local", "an edit parameter", "a field", "an element", "an Option"}));
    all.push_back(cleanup("TheResultOfReplaceIsATemporaryOfItsOwn", "replace_programs",
                          {"a discarded result", "a result stored to its place"}));
    all.push_back(cleanup("AFailingSecondArgumentOfReplaceLeavesThePlaceAsItWas",
                          "replace_programs", {"a second argument that fails"}));
    all.push_back(cleanup("ReplaceChecksItsIndexBeforeTheSecondArgument", "replace_programs",
                          {"an index out of range"}));
    all.push_back(cleanup("ReplaceTakesSelfAndAFieldOfSelf", "replace_programs", {"self"}));
    all.push_back(cleanup("ReplaceBesideAMovedField", "replace_programs",
                          {"beside a held field", "beside a moved field",
                           "an old value that moves on", "a failure beside a moved field"}));
    all.push_back(cleanup("ReplaceOfACopyValue", "replace_cases", {"Copy values"}));
    all.push_back(cleanup("ReplaceNestedRepeatedAndOnABranch", "replace_programs",
                          {"a call in the second argument", "in a loop", "not on the branch",
                           "on the branch", "a place that moves later"}));
    all.push_back(cleanup("AnArmThatLeavesInTheSecondArgumentOfReplaceLeavesThePlace",
                          "replace_programs", {"an arm that leaves", "an arm that gives"}));
    all.push_back(cleanup("ReplaceReachesAnElementThroughAViewMut", "replace_programs",
                          {"an element of a ViewMut"}));
    all.push_back(cleanup("ReplaceReleasesNoBlock", "replace_cases", {"blocks of a Vec"}));
    all.push_back(cleanup("ReplaceOfVoidRunsItsSecondArgumentAndMovesNothing", "replace_cases",
                          {"void values"}));
    all.push_back(cleanup("AProgramsOwnReplaceIsAnOrdinaryCall", "replace_cases",
                          {"a replace of the program"}));
    all.append_range(left_out(
        "LowerCleanup", kNoRun,
        {"AMovedFieldOfAGenericStructIsNotLowered", "AStructWithOnlyADropBlockIsDropped",
         "AStructWithOnlyADropBlockHasAFlagWhereItMayBeMoved",
         "AStructNamesTheFunctionOfItsDropBlock", "TheAnalysisAndTheIrAgreeOnWhatADropBlockCleans",
         "AConstantWhoseTypeHoldsADropBlockIsNotLowered",
         "ADefaultThatNeedsItselfThroughADropBlockIsNotLowered"}));
    all.push_back(cleanup("ADropBlockRunsOnceForEachValue", "drop_block_programs",
                          {"a block for each value", "a block at the last owner"}));
    all.push_back(
        cleanup("ADropBlockRunsBeforeTheFields", "drop_block_programs",
                {"a block before the fields", "no block of a struct that was never built"}));
    all.push_back(cleanup("TheDropBlocksOfElementsAndPayloadsRunInReverse", "drop_block_programs",
                          {"blocks of elements and payloads"}));
    all.push_back(cleanup("AVecRunsTheDropBlocksOfWhatItCleans", "drop_block_programs",
                          {"blocks of the elements of a Vec", "a push that fails"}));
    all.push_back(cleanup("WhatADropBlockStoresIsCleanedAfterIt", "drop_block_programs",
                          {"a block that stores a field", "a block that returns early"}));
    all.push_back(
        cleanup("ATrapInADropBlockEndsTheRun", "drop_block_programs", {"a trap in a block"}));
    all.push_back(cleanup("ADropBlockMayMakeAValueOfItsOwnType", "drop_block_programs",
                          {"a block that makes its own type"}));
    std::vector<std::string> places;
    for (const drop_block_matrix::Run& run : drop_block_matrix::runs()) {
        places.push_back(run.name);
    }
    all.push_back(cleanup("ADropBlockRunsOnceInEachPlaceByEachExit", "drop_block_matrix_cases",
                          {places.begin(), places.end()}));
    all.push_back(cleanup("AnErrorWithADropBlockIsCleanedWhereItIsHandled",
                          "drop_block_error_programs",
                          {"an error that is passed on", "an error that a handler drops",
                           "an error that a handler binds", "an error that is discarded"}));
    all.append_range(
        left_out("LowerCleanup", kTestBlock, {"AFailedTestRunsTheDropBlockOfItsError"}));
    all.append_range(left_out("LowerCleanup", kTwoModules, {"ADropBlockOfAnotherModuleRuns"}));
    all.append_range(
        left_out("LowerCleanup", kByHand,
                 {"AnUnpackCleansWhatItDoesNotBindAndTheArmCleansTheRest",
                  "WhatNoBindingTakesIsCleanedLastFirst", "AnUnpackedPartOfVoidIsNotCleaned"}));
    std::vector<std::string> shaped;
    for (const std::string_view shape : {"all bound", "the first bound", "the last bound",
                                         "none bound", "the whole cleaned", "one moved on"}) {
        for (const std::string_view exit : {"the end of the arm", "return", "a failing ?"}) {
            shaped.push_back(std::format("{}, {}", shape, exit));
        }
    }
    for (const std::string_view shape : {"a nested part bound", "a nested part cleaned"}) {
        for (const std::string_view exit :
             {"the end of the arm", "return", "a throw", "a failing ?", "a trap"}) {
            shaped.push_back(std::format("{}, {}", shape, exit));
        }
    }
    all.push_back(cleanup("AMatchTakeCleansEachPayloadOnceByEveryExit", "match_take_programs",
                          {shaped.begin(), shaped.end()}));
    all.push_back(
        cleanup("AMatchOnATemporaryOwnsItsPayloads", "match_take_programs", {"a temporary"}));
    all.push_back(cleanup("AMatchTakeUnpacksNestedAndCopyPayloads", "match_take_programs",
                          {"a nested payload", "a nested case with none", "a Copy payload"}));
    all.push_back(
        cleanup("AMatchTakeInALoopKeepsNoStateBetweenPasses", "match_take_programs", {"a loop"}));
    all.push_back(cleanup("AMatchTakeMovesAFieldAndABindingGivesOne", "match_take_programs",
                          {"a field taken"}));
    all.push_back(cleanup("AFieldMovedOutOfAPatternBindingIsCleanedOnce", "match_take_programs",
                          {"a field of a binding", "a field of a binding, left early"}));
    all.push_back(cleanup("AMatchOnAPlaceLendsItsPayloads", "match_lend_programs",
                          {"the end of an arm that is lent", "a return under a lent payload",
                           "a throw under a lent payload", "a failing ? under a lent payload",
                           "a trap under a lent payload"}));
    all.push_back(cleanup("AMatchOnAPlaceKeepsNoLoanBetweenPasses", "match_lend_programs",
                          {"a lent payload in a loop"}));
    all.push_back(cleanup("WhatIsMatchedIsCleanedByItsOwnerAlone", "match_lend_programs",
                          {"a lent field and a part of a temporary"}));
    all.push_back(
        cleanup("AStoreThroughAMatchEditCleansTheOldPayloadOnce", "match_edit_programs",
                {"a store through a binding", "a return after a store", "a throw after a store",
                 "a failing ? after a store", "a trap after a store", "a right side that fails",
                 "the next right side that fails"}));
    all.push_back(cleanup("AMatchEditInALoopKeepsNoStateBetweenPasses", "match_edit_programs",
                          {"stores in a loop"}));
    all.push_back(cleanup("ReplaceOfAPayloadThatIsLentToEdit", "match_edit_programs",
                          {"replace of a payload"}));
    all.push_back(cleanup("AMatchEditReachesAFieldAnElementAndAParameter", "match_edit_programs",
                          {"a field, an element and a parameter"}));
    return all;
}

// Every test of the files, in no order.
[[nodiscard]] inline std::vector<Listed> tests() {
    std::vector<Listed> all = scalar_tests();
    all.append_range(aggregate_tests());
    all.append_range(builtin_tests());
    all.append_range(cleanup_tests());
    all.push_back(copied("LowerCorpus.EncodeWithEachPushFailingInTurn", "push_corpus_programs"));
    all.push_back(copied("LowerCorpus.StoreWithEachPushFailingInTurn", "push_corpus_programs"));
    all.append_range(left_out("LowerCorpus", kNoRun,
                              {"TheCasesThatRunAreThoseTestedHere", "EveryBodyIsLoweredOrReported",
                               "TheTextIsTheSameEveryTime", "ModuleOrderDoesNotChangeTheText"}));
    all.append_range(left_out("LowerExports", kNoRun,
                              {"APlainFunctionHasThePlainSignature",
                               "AFunctionThatThrowsGivesAStatus",
                               "AnErrorOfAnotherModule",
                               "AViewWithAWrittenMode",
                               "AParameterNameThatCannotBeUsedIsReplaced",
                               "EachExportIsRecordedInOrder",
                               "OnlyABuildLooksForExports",
                               "OnlyATopLevelFunctionIsExported",
                               "TheArgumentIsC",
                               "ARepeatIsRejected",
                               "TheFunctionIsPubAndNotGeneric",
                               "ATypeThatCDoesNotHave",
                               "AReservedName",
                               "TwoExportsOfOneName",
                               "ATypeThatIsNotBuiltYet",
                               "ATypeWithTheLayoutOfC",
                               "AnErrorThatIsNotBuiltYet",
                               "AViewNeedsThrows",
                               "AnExportBesideMain",
                               "AnExportThrowsNoEnumWithAFromCase",
                               "CheckReportsTheRulesThatTheBuildReports"}));
    all.append_range(
        left_out("LowerEntry", kNoRun,
                 {"ExportsAreReportedBeforeMain", "TheThreeSignatures", "AnAliasOfI32IsAStatus",
                  "MainMayBeInAnyModule", "APackageWithoutMainIsALibrary", "AWrittenVoidIsNoResult",
                  "AnErrorTypeWithNoIrLeavesNoEntry", "AMethodNamedMainIsNoMain",
                  "AnotherSignatureIsRejected", "AGenericMainIsRejected",
                  "ASecondMainIsRejectedAndNamesTheFirst", "MainBesideALibraryModuleIsRejected",
                  "TheLimitCountsEveryKindOfReport", "TestBlocksAreLeftOut",
                  "ThePayloadDecoderHasNoTestFunction", "OnlyABuildLooksForMain",
                  "TheVerifierChecksTheEntry"}));
    return all;
}

}  // namespace nex::native::slice9
