// The lowering of scalars, control flow, views and traps, and what it leaves out. Every expected
// value is worked out by hand from docs/language/reference.md.
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "lower/codes.hpp"
#include "lower/lower.hpp"
#include "lower_fixture.hpp"
#include "names_fixture.hpp"
#include "repo_root.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using lower_fixture::calls_of;
using lower_fixture::end_of;
using lower_fixture::Made;
using lower_fixture::made;
using lower_fixture::made_one;
using lower_fixture::reports;
using lower_fixture::result_of;
using lower_fixture::run;
using nex::ir::eval::number;
using nex::ir::eval::Outcome;
using nex::ir::eval::parts;
using nex::ir::eval::reference_to;
using nex::ir::eval::Storage;
using nex::ir::eval::store;
using nex::ir::eval::text;
using nex::ir::eval::Value;
using nex::ir::eval::view_of;
using nex::ir::eval::Window;
using Strings = std::vector<std::string>;

constexpr std::string_view kLimit{" is not lowered yet: a limit of this compiler, not a rule of "
                                  "the language"};

[[nodiscard]] std::string left_out(std::string_view source, std::string_view what) {
    return std::format("NX1001 '{}': {}{}", source, what, kLimit);
}

[[nodiscard]] Value boolean(bool value) { return {.data = value}; }

[[nodiscard]] std::shared_ptr<Storage> bytes(const std::vector<std::uint64_t>& of) {
    std::vector<Value> values;
    values.reserve(of.size());
    for (const std::uint64_t byte : of) {
        values.push_back(number(byte));
    }
    return store(parts(std::move(values)));
}

// ----- Scalars -----

TEST(LowerScalars, Literals) {
    EXPECT_EQ(result_of("fn f() -> i64 { return -9223372036854775808 }", "main.f"),
              "-9223372036854775808");
    EXPECT_EQ(result_of("fn f() -> u64 { return 0xFFFF_FFFF_FFFF_FFFF }", "main.f"),
              "18446744073709551615");
    EXPECT_EQ(result_of("fn f() -> i8 { return -(128) }", "main.f"), "-128");
    EXPECT_EQ(result_of("fn f() -> bool { return (false) }", "main.f"), "false");
    EXPECT_EQ(result_of(R"(fn f() -> str { return "a\"\n" })", "main.f"), "\"a\"\n\"");
}

// / goes toward zero, and % has the sign of the dividend: -14 - (-3) + (-1).
TEST(LowerScalars, EachArithmeticOperator) {
    EXPECT_EQ(result_of("fn f(a: i32, b: i32) -> i32 { return a * b - a / b + a % b }", "main.f",
                        {number(7, true), number(2)}),
              "-12");
    EXPECT_EQ(result_of("fn f(a: i32) -> i32 { return -a }", "main.f", {number(7)}), "-7");
}

// One bit for each operator that holds.
TEST(LowerScalars, EachComparison) {
    const Made made = made_one("fn f(a: i8, b: i8) -> u8 {\n"
                               "    var bits: u8 = 0\n"
                               "    if a == b { bits += 1 }\n"
                               "    if a != b { bits += 2 }\n"
                               "    if a < b { bits += 4 }\n"
                               "    if a <= b { bits += 8 }\n"
                               "    if a > b { bits += 16 }\n"
                               "    if a >= b { bits += 32 }\n"
                               "    return bits\n"
                               "}\n"
                               "fn same(a: bool, b: bool) -> bool { return a == b }\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(1, true), number(1)})), "14");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(1), number(1)})), "41");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(1), number(1, true)})), "50");
    EXPECT_EQ(end_of(made, run(made, "main.same", {boolean(true), boolean(false)})), "false");
}

TEST(LowerScalars, ConversionsKeepTheValue) {
    EXPECT_EQ(result_of("fn f(a: i8, b: u8) -> i64 { return i64(a) + i64(i16(b)) }", "main.f",
                        {number(128, true), number(255)}),
              "127");
    EXPECT_EQ(result_of("fn f(a: u8) -> u8 { return u8(a) }", "main.f", {number(9)}), "9");
}

// A literal and an untyped constant have the type that is asked for.
TEST(LowerScalars, AConversionOfALiteralAndOfAnUntypedConstant) {
    EXPECT_EQ(result_of("const step = 300\n"
                        "fn f() -> u64 { return u64(5) + u64(u16(step)) + u64(step) }",
                        "main.f"),
              "605");
}

TEST(LowerScalars, OverflowTrapsAtTheOperation) {
    EXPECT_EQ(result_of("fn f() {\n    let x: u8 = 200 + 100\n}", "main.f"),
              "trap overflow at '200 + 100'");
    EXPECT_EQ(result_of("fn f(a: u8) -> u8 { return 1 + (a - 1) }", "main.f", {number(0)}),
              "trap overflow at 'a - 1'");
    EXPECT_EQ(result_of("fn f(a: i16) -> i16 { return a * 2 }", "main.f", {number(16'385)}),
              "trap overflow at 'a * 2'");
    EXPECT_EQ(result_of("fn f(a: i8) -> i8 { return -a }", "main.f", {number(128, true)}),
              "trap overflow at '-a'");
    EXPECT_EQ(result_of("fn f(a: u8) {\n    var x = a\n    x += 1\n}", "main.f", {number(255)}),
              "trap overflow at 'x += 1'");
}

// Owner's decision 6.
TEST(LowerScalars, TheMinimumByMinusOne) {
    const std::vector<std::pair<std::string_view, std::uint64_t>> widths{
        {"i8", 128},
        {"i16", 32'768},
        {"i32", 2'147'483'648},
        {"i64", 9'223'372'036'854'775'808U},
        {"isize", 9'223'372'036'854'775'808U}};
    for (const auto& [type, least] : widths) {
        const Made made = made_one(std::format("fn divide(a: {0}, b: {0}) -> {0} {{ return a / b "
                                               "}}\nfn rest(a: {0}, b: {0}) -> {0} {{ return a % "
                                               "b }}\n",
                                               type));
        const std::vector<Value> pair{number(least, true), number(1, true)};
        EXPECT_EQ(end_of(made, run(made, "main.divide", pair)), "trap overflow at 'a / b'") << type;
        EXPECT_EQ(end_of(made, run(made, "main.rest", pair)), "0") << type;
        const std::vector<Value> zero{number(least, true), number(0)};
        EXPECT_EQ(end_of(made, run(made, "main.divide", zero)), "trap zero divisor at 'a / b'");
        EXPECT_EQ(end_of(made, run(made, "main.rest", zero)), "trap zero divisor at 'a % b'");
    }
}

TEST(LowerScalars, AssertTrapsWhenItIsFalse) {
    const Made made = made_one("fn f(a: u8) -> u8 {\n    assert(a > 1)\n    return a\n}");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(2)})), "2");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(1)})), "trap assertion at 'assert(a > 1)'");
}

// ----- Control flow -----

TEST(LowerScalars, TheRightOperandRunsOnlyWhereItDecides) {
    const Made made = made_one("fn both(a: u8) -> bool { return a != 0 && 10 / a > 1 }\n"
                               "fn either(a: u8) -> bool { return a == 0 || 10 / a > 1 }\n"
                               "fn branch(a: u8) -> u8 {\n"
                               "    if !(a == 0 || 10 / a > 1) { return 1 } else { return 2 }\n"
                               "}\n");
    EXPECT_EQ(end_of(made, run(made, "main.both", {number(0)})), "false");
    EXPECT_EQ(end_of(made, run(made, "main.both", {number(5)})), "true");
    EXPECT_EQ(end_of(made, run(made, "main.both", {number(10)})), "false");
    EXPECT_EQ(end_of(made, run(made, "main.either", {number(0)})), "true");
    EXPECT_EQ(end_of(made, run(made, "main.either", {number(10)})), "false");
    EXPECT_EQ(end_of(made, run(made, "main.branch", {number(0)})), "2");
    EXPECT_EQ(end_of(made, run(made, "main.branch", {number(10)})), "1");
}

// The checker accepts a write there that a path would not allow, so it has no IR to run.
TEST(LowerScalars, WhatIsOnNoPathIsUnreachable) {
    const Made made = made_one("fn arm(a: View<u8>, x: Option<u8>) -> u8 {\n"
                               "    match x {\n"
                               "        _ => {},\n"
                               "        .none => { a[0] = 3 }\n"
                               "    }\n"
                               "    return a[0]\n"
                               "}\n"
                               "fn thrown(a: View<u8>) throws(bool) {\n"
                               "    throw true\n"
                               "    a[0] = 3\n"
                               "}\n");
    EXPECT_EQ(reports(made), Strings{});
    const Value window = view_of(bytes({8}));
    const Value none = nex::ir::eval::chosen(nex::ir::kOptionNone);
    EXPECT_EQ(end_of(made, run(made, "main.arm", {window, reference_to(store(none))})), "8");
    EXPECT_EQ(end_of(made, run(made, "main.thrown", {window})), "a value");
}

// Moves and stores after a return change no drop before it.
TEST(LowerScalars, WhatFollowsAReturnMovesNothing) {
    const Made made = made_one("import std.fs.{File}\n"
                               "fn f(a: View<u8>, take one: File, flag: bool) {\n"
                               "    var held = one\n"
                               "    if flag { return }\n"
                               "    return\n"
                               "    a[0] = 3\n"
                               "    let moved = held\n"
                               "    held = moved\n"
                               "}\n");
    EXPECT_EQ(reports(made), Strings{});
    for (const bool flag : {false, true}) {
        const Outcome outcome =
            run(made, "main.f", {view_of(bytes({8})), nex::ir::eval::file(1, "a"), boolean(flag)});
        EXPECT_EQ(end_of(made, outcome), "nothing");
        ASSERT_EQ(outcome.events.size(), 2U);
        EXPECT_EQ(to_string(outcome.events.back()), "cleaned 1 a");
    }
}

TEST(LowerScalars, ElseIfTakesOneBranch) {
    const Made made = made_one("fn f(a: u8) -> u8 {\n"
                               "    var x: u8 = 0\n"
                               "    if a < 10 { x = 1 } else if a < 20 { x = 2 } else { x = 3 }\n"
                               "    return x\n"
                               "}\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(9)})), "1");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(10)})), "2");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(20)})), "3");
}

// The sum of i * j for i below n and j below i: for n = 4, 1*0 + 2*(0+1) + 3*(0+1+2) = 11.
TEST(LowerScalars, NestedLoops) {
    const Made made = made_one("fn f(n: u32) -> u32 {\n"
                               "    var sum: u32 = 0\n"
                               "    for i in 0..n {\n"
                               "        for j in 0..i { sum += i * j }\n"
                               "    }\n"
                               "    return sum\n"
                               "}\n"
                               "fn first(n: u8) -> u8 {\n"
                               "    for i in 3..n { if i * i > 20 { return i } }\n"
                               "    return 0\n"
                               "}\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(4)})), "11");
    EXPECT_EQ(end_of(made, run(made, "main.f", {number(0)})), "0");
    EXPECT_EQ(end_of(made, run(made, "main.first", {number(9)})), "5");
    EXPECT_EQ(end_of(made, run(made, "main.first", {number(2)})), "0");
}

// ----- Calls -----

TEST(LowerScalars, ArgumentsRunFromTheLeftAndTheBoundsOnce) {
    const Made made = made_one("fn one() -> u8 { return 1 }\n"
                               "fn two() -> u8 { return 2 }\n"
                               "fn minus(a: u8, b: u8) -> u8 { return a - b }\n"
                               "fn f() -> u8 {\n"
                               "    var x = minus(two(), one())\n"
                               "    for _ in one()..two() { x += 5 }\n"
                               "    return x\n"
                               "}\n");
    const Outcome outcome = run(made, "main.f", {});
    EXPECT_EQ(end_of(made, outcome), "6");
    EXPECT_EQ(calls_of(outcome),
              (Strings{"main.f", "main.two", "main.one", "main.minus", "main.one", "main.two"}));
}

TEST(LowerScalars, CallsAcrossModulesAndToItself) {
    const lower_fixture::Ran ran = run(
        {{.path = "main", .text = "import math\nfn f(n: u64) -> u64 { return math.factorial(n) }"},
         {.path = "math",
          .text = "pub fn factorial(n: u64) -> u64 {\n"
                  "    if n == 0 { return 1 }\n"
                  "    return n * factorial(n - 1)\n"
                  "}\n"}},
        "main.f", {number(5)});
    EXPECT_EQ(end_of(ran.made, ran.outcome), "120");
}

TEST(LowerScalars, AnEditParameterChangesTheVariableOfTheCaller) {
    EXPECT_EQ(result_of("fn bump(edit x: u32, by: u32) { x += by }\n"
                        "fn twice(edit x: u32) {\n    bump(x, 1)\n    bump(x, x)\n}\n"
                        "fn f() -> u32 {\n    var a: u32 = 4\n    twice(a)\n    return a\n}\n",
                        "main.f"),
              "10");
}

TEST(LowerScalars, ATestBlockIsAFunction) {
    const Made made = made_one("test \"sums\" {\n    assert(1 + 1 == 3)\n}\n");
    EXPECT_EQ(end_of(made, run(made, "\"sums\"", {})), "trap assertion at 'assert(1 + 1 == 3)'");
}

// Two tests may have one description. A name says neither, and each has an ID.
TEST(LowerScalars, TestsOfOneDescriptionAreToldApart) {
    const Made made = made_one("test \"twice\" { }\ntest \"twice\" {\n    assert(false)\n}\n");
    const std::vector<nex::ir::FunctionId> both = lower_fixture::functions_named(made, "\"twice\"");
    ASSERT_EQ(both.size(), 2U);
    EXPECT_EQ(end_of(made, run(made, both[0], {})), "nothing");
    EXPECT_EQ(end_of(made, run(made, both[1], {})), "trap assertion at 'assert(false)'");
    EXPECT_NONFATAL_FAILURE(static_cast<void>(run(made, "\"twice\"", {})), "2 functions are named");
}

TEST(LowerScalars, MethodsAndFieldDefaultsAreFunctions) {
    const Made made =
        made_one("interface Sized { fn size() -> usize }\n"
                 "impl Sized for str { fn size() -> usize { return self.len } }\n"
                 "struct Cell {\n"
                 "    item: u8 = 40 + 2\n"
                 "    static fn twice(n: u8) -> u8 { return n * 2 }\n"
                 "}\n"
                 "fn f(s: str) -> usize { return s.size() + usize(Cell.twice(3)) }\n");
    EXPECT_EQ(end_of(made, run(made, "main.f", {text("nex")})), "9");
    EXPECT_EQ(end_of(made, run(made, "main.Cell.item", {})), "42");
}

// So is a receiver of void, whose expression still runs first.
TEST(LowerScalars, AReceiverOfVoidIsLeftOut) {
    const Made made =
        made_one("interface I { fn v(x: u8) -> u8 }\n"
                 "impl I for void { fn v(x: u8) -> u8 { return x } }\n"
                 "fn nothing() { }\n"
                 "fn next() -> u8 { return 6 }\n"
                 "fn f() -> u8 { return nothing().v(next()) }\n"
                 "fn g() -> u8 { return assert(false).v(next()) }\n"
                 "fn h() -> u8 {\n    let n = nothing()\n    return n.v(next())\n}\n");
    EXPECT_EQ(reports(made), Strings{});
    const Outcome direct = run(made, "main.f", {});
    EXPECT_EQ(end_of(made, direct), "6");
    EXPECT_EQ(calls_of(direct), (Strings{"main.f", "main.nothing", "main.next", "main.void.v"}));
    EXPECT_EQ(end_of(made, run(made, "main.g", {})), "trap assertion at 'assert(false)'");
    EXPECT_EQ(end_of(made, run(made, "main.h", {})), "6");
}

// A value of void is no operand and no parameter, so the others keep their places.
TEST(LowerScalars, ArgumentsOfVoidAreLeftOut) {
    EXPECT_EQ(result_of("fn nothing() { }\n"
                        "fn second(x: void, take y: u8) -> u8 { return y }\n"
                        "fn swap(z: u8, w: void) -> u8 {\n"
                        "    return second(w, z) + second(nothing(), 1)\n"
                        "}\n"
                        "fn f() -> u8 {\n    let q = nothing()\n    return swap(4, q)\n}\n",
                        "main.f"),
              "5");
}

// ----- Indexes, ranges and views -----

TEST(LowerScalars, AnIndexIsCheckedAgainstTheLength) {
    const Made made = made_one("fn f(v: View<u8>, i: usize) -> u8 { return v[i] }");
    const Value view = view_of(bytes({5, 6, 7}));
    EXPECT_EQ(end_of(made, run(made, "main.f", {view, number(2)})), "7");
    EXPECT_EQ(end_of(made, run(made, "main.f", {view, number(3)})), "trap index at 'v[i]'");
}

// A bound from the end that is past the length is a bad index or range, and no overflow.
TEST(LowerScalars, BoundsFromTheEnd) {
    const Made made = made_one("fn at(v: View<u8>, n: usize) -> u8 { return v[^n] }\n"
                               "fn head(v: View<u8>, n: usize) -> usize { return v[..^n].len }\n"
                               "fn tail(v: View<u8>, n: usize) -> usize { return v[^n..].len }\n"
                               "fn mid(v: View<u8>, a: usize, b: usize) -> usize {\n"
                               "    return v[^a..^b].len\n"
                               "}\n");
    const Value view = view_of(bytes({5, 6}));
    EXPECT_EQ(end_of(made, run(made, "main.at", {view, number(2)})), "5");
    EXPECT_EQ(end_of(made, run(made, "main.at", {view, number(9)})), "trap index at 'v[^n]'");
    EXPECT_EQ(end_of(made, run(made, "main.at", {view, number(0)})), "trap index at 'v[^n]'");
    EXPECT_EQ(end_of(made, run(made, "main.head", {view, number(2)})), "0");
    EXPECT_EQ(end_of(made, run(made, "main.head", {view, number(9)})), "trap range at 'v[..^n]'");
    EXPECT_EQ(end_of(made, run(made, "main.tail", {view, number(1)})), "1");
    EXPECT_EQ(end_of(made, run(made, "main.tail", {view, number(3)})), "trap range at 'v[^n..]'");
    EXPECT_EQ(end_of(made, run(made, "main.mid", {view, number(2), number(1)})), "1");
    EXPECT_EQ(end_of(made, run(made, "main.mid", {view, number(1), number(2)})),
              "trap range at 'v[^a..^b]'");
    EXPECT_EQ(end_of(made, run(made, "main.mid", {view, number(2), number(3)})),
              "trap range at 'v[^a..^b]'");
}

// A subtraction from a length that the program writes is an ordinary one.
TEST(LowerScalars, ASubtractionFromALengthOverflows) {
    EXPECT_EQ(result_of("fn f(v: View<u8>) -> u8 { return v[v.len - 9] }", "main.f",
                        {view_of(bytes({5, 6}))}),
              "trap overflow at 'v.len - 9'");
}

TEST(LowerScalars, RangesOutsideTheLengthTrap) {
    const Made made =
        made_one("fn f(v: View<u8>, a: usize, b: usize) -> usize { return v[a..b].len }");
    const Value view = view_of(bytes({5, 6, 7}));
    EXPECT_EQ(end_of(made, run(made, "main.f", {view, number(1), number(3)})), "2");
    EXPECT_EQ(end_of(made, run(made, "main.f", {view, number(3), number(3)})), "0");
    EXPECT_EQ(end_of(made, run(made, "main.f", {view, number(2), number(1)})),
              "trap range at 'v[a..b]'");
    EXPECT_EQ(end_of(made, run(made, "main.f", {view, number(1), number(4)})),
              "trap range at 'v[a..b]'");
}

TEST(LowerScalars, AViewPointsIntoTheStorageOfTheCaller) {
    const Made made = made_one("fn f(v: View<u8>) -> View<u8> {\n"
                               "    let rest = v[1..]\n"
                               "    return rest[..^1]\n"
                               "}\n"
                               "fn all(a: [u8; 4]) -> View<u8> { return a }\n");
    const std::shared_ptr<Storage> storage = bytes({5, 6, 7, 8});
    const Outcome outcome = run(made, "main.f", {view_of(storage)});
    EXPECT_EQ(std::get<Value>(outcome.end),
              (Value{Window{.base = {.storage = storage, .path = {}}, .offset = 1, .length = 2}}));
    EXPECT_EQ(std::get<Value>(run(made, "main.all", {reference_to(storage)}).end),
              view_of(storage));
}

TEST(LowerScalars, AWriteThroughAnExclusiveViewIsSeenByTheCaller) {
    const Made made = made_one("fn fill(edit w: ViewMut<u8>, by: u8) {\n"
                               "    for i in 0..w.len { w[i] += by }\n"
                               "}\n"
                               "fn f(edit a: [u8; 4]) {\n"
                               "    fill(a, 10)\n"
                               "    fill(a[2..], 1)\n"
                               "    a[0] = a[^1]\n"
                               "}\n");
    const std::shared_ptr<Storage> storage = bytes({1, 2, 3, 4});
    EXPECT_EQ(end_of(made, run(made, "main.f", {reference_to(storage)})), "nothing");
    EXPECT_EQ(storage->value, bytes({15, 12, 14, 15})->value);
}

constexpr std::string_view kGrid{"fn i(at: usize) -> usize { return at }\n"
                                 "fn j(at: usize) -> usize { return at }\n"
                                 "fn next() -> u8 { return 9 }\n"
                                 "fn get(a: [[u8; 2]; 2], x: usize, y: usize) -> u8 {\n"
                                 "    return a[i(x)][j(y)]\n"
                                 "}\n"
                                 "fn set(edit a: [[u8; 2]; 2], x: usize, y: usize) {\n"
                                 "    a[i(x)][j(y)] = next()\n"
                                 "}\n"};

[[nodiscard]] std::shared_ptr<Storage> grid() {
    return store(parts({parts({number(1), number(2)}), parts({number(3), number(4)})}));
}

TEST(LowerScalars, IndexesOfIndexesRunFromTheLeft) {
    const Made made = made_one(std::string{kGrid});
    const Outcome read = run(made, "main.get", {reference_to(grid()), number(1), number(0)});
    EXPECT_EQ(end_of(made, read), "3");
    EXPECT_EQ(calls_of(read), (Strings{"main.get", "main.i", "main.j"}));
    const Outcome first = run(made, "main.get", {reference_to(grid()), number(2), number(2)});
    EXPECT_EQ(end_of(made, first), "trap index at 'a[i(x)]'");
    EXPECT_EQ(calls_of(first), (Strings{"main.get", "main.i"}));
}

// A write that would trap does so before its right side runs.
TEST(LowerScalars, AnIndexedWriteChecksBeforeItsRightSide) {
    const Made made = made_one(std::string{kGrid});
    const std::shared_ptr<Storage> changed = grid();
    const Outcome written = run(made, "main.set", {reference_to(changed), number(0), number(1)});
    EXPECT_EQ(calls_of(written), (Strings{"main.set", "main.i", "main.j", "main.next"}));
    EXPECT_EQ(changed->value,
              parts({parts({number(1), number(9)}), parts({number(3), number(4)})}));
    const Outcome second = run(made, "main.set", {reference_to(grid()), number(0), number(2)});
    EXPECT_EQ(end_of(made, second), "trap index at 'a[i(x)][j(y)]'");
    EXPECT_EQ(calls_of(second), (Strings{"main.set", "main.i", "main.j"}));
}

TEST(LowerScalars, ARangeOfAStr) {
    EXPECT_EQ(result_of("fn f(s: str) -> str { return s[1..^1] }", "main.f", {text("nexus")}),
              "\"exu\"");
    EXPECT_EQ(result_of("fn f(s: str) -> usize { return s.len }", "main.f", {text("nexus")}), "5");
}

// Characters of 1, 2, 3, 4 and 1 bytes, which start at 0, 1, 3, 6 and 10 of the 11 bytes.
constexpr std::string_view kWide{"aé€𝄞b"};
constexpr std::array<std::size_t, 6> kWideBoundaries{0, 1, 3, 6, 10, 11};

// Calls a function of the module with kWide and the bounds, and says how the call ended.
[[nodiscard]] std::string end_of_wide(const Made& made, std::string_view function,
                                      std::vector<Value> bounds) {
    bounds.insert(bounds.begin(), text(std::string{kWide}));
    return end_of(made, run(made, function, std::move(bounds)));
}

[[nodiscard]] std::string cut_of_wide(std::size_t from, std::size_t to) {
    return std::format("\"{}\"", kWide.substr(from, to - from));
}

// Each form with one bound, cut at the offset `at` of kWide.
void expect_one_bound_cuts(const Made& made, std::size_t at) {
    const bool starts = std::ranges::contains(kWideBoundaries, at);
    const auto expect = [&](std::string_view function, std::size_t bound, std::size_t from,
                            std::size_t to, std::string_view trapped) {
        const std::string expected =
            starts ? cut_of_wide(from, to) : std::format("trap range at '{}'", trapped);
        EXPECT_EQ(end_of_wide(made, function, {number(bound)}), expected) << function << ' ' << at;
    };
    expect("main.tail", at, at, 11, "s[a..]");
    expect("main.to", at, 0, at, "s[..b]");
    expect("main.less", 11 - at, 0, at, "s[..^n]");
    expect("main.last", 11 - at, at, 11, "s[^n..]");
    // The offset counts from the start of the slice, not of the text that it was cut from.
    if (at >= 1) {
        expect("main.inner", at - 1, at, 11, "s[1..][n..]");
    }
}

// The empty slice at the offset `at` of kWide.
void expect_empty_cut(const Made& made, std::size_t at) {
    const bool starts = std::ranges::contains(kWideBoundaries, at);
    EXPECT_EQ(end_of_wide(made, "main.f", {number(at), number(at)}),
              starts ? "\"\"" : "trap range at 's[a..b]'")
        << at;
}

// The reference, Strings: a str slice starts and ends on character boundaries.
TEST(LowerScalars, ARangeOfAStrThatCutsACharacterTraps) {
    const Made made = made_one("fn f(s: str, a: usize, b: usize) -> str { return s[a..b] }\n"
                               "fn tail(s: str, a: usize) -> str { return s[a..] }\n"
                               "fn to(s: str, b: usize) -> str { return s[..b] }\n"
                               "fn less(s: str, n: usize) -> str { return s[..^n] }\n"
                               "fn last(s: str, n: usize) -> str { return s[^n..] }\n"
                               "fn inner(s: str, n: usize) -> str { return s[1..][n..] }\n");
    ASSERT_EQ(reports(made), Strings{});
    for (std::size_t at = 0; at <= 11; ++at) {
        expect_one_bound_cuts(made, at);
    }
}

TEST(LowerScalars, ARangeOfAStrWithTwoBoundsChecksBoth) {
    const Made made = made_one("fn f(s: str, a: usize, b: usize) -> str { return s[a..b] }\n");
    ASSERT_EQ(reports(made), Strings{});
    // An empty slice inside a character is off a boundary too.
    for (std::size_t at = 0; at <= 11; ++at) {
        expect_empty_cut(made, at);
    }

    struct Row {
        std::size_t from{};
        std::size_t to{};
        std::string_view expected;
    };

    // Past the length, the range check comes first, and nothing is read there.
    constexpr std::array<Row, 5> kRows{{
        {.from = 1, .to = 10, .expected = "\"é€𝄞\""},
        {.from = 2, .to = 3, .expected = "trap range at 's[a..b]'"},
        {.from = 3, .to = 5, .expected = "trap range at 's[a..b]'"},
        {.from = 0, .to = 12, .expected = "trap range at 's[a..b]'"},
        {.from = 12, .to = 12, .expected = "trap range at 's[a..b]'"},
    }};
    for (const Row& row : kRows) {
        EXPECT_EQ(end_of_wide(made, "main.f", {number(row.from), number(row.to)}), row.expected)
            << row.from << ".." << row.to;
    }
    EXPECT_EQ(end_of(made, run(made, "main.f", {text(""), number(0), number(0)})), "\"\"");
}

// A literal, a constant and a part of one reach the same check.
TEST(LowerScalars, ARangeOfAnyStrIsCheckedForCharacters) {
    const Made made = made_one("const word = \"né\"\n"
                               "const maybe: Option<str> = .some(\"né\")\n"
                               "fn literal(n: usize) -> str { return \"né\"[n..] }\n"
                               "fn constant(n: usize) -> str { return word[n..] }\n"
                               "fn part(n: usize) -> str {\n"
                               "    return match maybe { .some(s) => s[n..], .none => \"\" }\n"
                               "}\n"
                               "fn fixed() -> str { return word[..^1] }\n");
    ASSERT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.literal", {number(1)})), "\"é\"");
    EXPECT_EQ(end_of(made, run(made, "main.literal", {number(2)})), "trap range at '\"né\"[n..]'");
    EXPECT_EQ(end_of(made, run(made, "main.constant", {number(1)})), "\"é\"");
    EXPECT_EQ(end_of(made, run(made, "main.constant", {number(2)})), "trap range at 'word[n..]'");
    EXPECT_EQ(end_of(made, run(made, "main.part", {number(1)})), "\"é\"");
    EXPECT_EQ(end_of(made, run(made, "main.part", {number(2)})), "trap range at 's[n..]'");
    EXPECT_EQ(end_of(made, run(made, "main.fixed", {})), "trap range at 'word[..^1]'");
}

// The first word of each check and subview, in order. A view of bytes has no characters.
TEST(LowerScalars, OnlyARangeOfAStrIsCheckedForCharacters) {
    const auto checks = [](std::string source) {
        const Made made = made_one(std::move(source));
        Strings words;
        std::istringstream printed{nex::ir::print(made.lowered.module)};
        for (std::string line; std::getline(printed, line);) {
            for (const std::string_view word : {"check_range", "check_boundary", "subview"}) {
                if (line.contains(word)) {
                    words.emplace_back(word);
                }
            }
        }
        return words;
    };
    EXPECT_EQ(checks("fn f(s: str) -> str { return s[1..2] }"),
              (Strings{"check_range", "check_boundary", "check_boundary", "subview"}));
    EXPECT_EQ(checks("fn f(v: View<u8>) -> View<u8> { return v[1..2] }"),
              (Strings{"check_range", "subview"}));
    EXPECT_EQ(result_of("fn f(v: View<u8>) -> usize { return v[1..2].len }", "main.f",
                        {view_of(bytes({0xC3, 0xA9, 0x80}))}),
              "1");
}

// ----- Constants -----

TEST(LowerScalars, ScalarConstants) {
    EXPECT_EQ(result_of("const step = 2 + 1\n"
                        "const least: i8 = -128\n"
                        "const on = !false\n"
                        "const name = \"nex\"\n"
                        "fn small() -> u8 { return step }\n"
                        "fn f() -> i64 {\n"
                        "    const more = step * 10\n"
                        "    if on && name.len == 3 { return i64(least) + more + i64(small()) }\n"
                        "    return 0\n"
                        "}\n",
                        "main.f"),
              "-95");
}

// The text is there once, however often the constant is used and in however many functions.
TEST(LowerScalars, AStrConstantIsStoredOnce) {
    std::string source = "const word = \"abcdefgh\"\nconst again = word\n"
                         "const maybe: Option<str> = .some(word)\n"
                         "fn size(s: str) -> usize { return s.len }\n";
    for (int at = 0; at < 20; ++at) {
        source += std::format("fn f{}() -> usize {{ return size(word) + word.len + "
                              "size(word[1..3]) + again.len }}\n",
                              at);
    }
    source += "fn whole() -> str { return word }\n"
              "fn part() -> str { return word[2..^1] }\n"
              "fn held() -> str { return match maybe { .some(s) => s, .none => again } }\n";
    const Made made = made_one(std::move(source));
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.f19", {})), "26");
    EXPECT_EQ(end_of(made, run(made, "main.whole", {})), "\"abcdefgh\"");
    EXPECT_EQ(end_of(made, run(made, "main.part", {})), "\"cdefg\"");
    EXPECT_EQ(end_of(made, run(made, "main.held", {})), "\"abcdefgh\"");
    const std::string printed = nex::ir::print(made.lowered.module);
    EXPECT_EQ(printed.find("abcdefgh"), printed.rfind("abcdefgh")) << printed;
}

// k is [1, 2, 3, 2, 3], from a spread.
TEST(LowerScalars, AnArrayConstantIsOneGlobal) {
    const Made made = made_one("const part: [u8; 2] = [2, 3]\n"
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
                               "}\n");
    EXPECT_EQ(end_of(made, run(made, "main.at", {number(3)})), "2");
    EXPECT_EQ(end_of(made, run(made, "main.at", {number(5)})), "trap index at 'k[i]'");
    EXPECT_EQ(end_of(made, run(made, "main.size", {})), "5");
    EXPECT_EQ(end_of(made, run(made, "main.total", {})), "21");
    EXPECT_EQ(end_of(made, run(made, "main.copy", {})), "101");
    const std::string printed = nex::ir::print(made.lowered.module);
    EXPECT_TRUE(printed.contains("global @main.k: [u8; 5] = ")) << printed;
    EXPECT_EQ(made.lowered.module.globals.size(), 1U) << printed;
}

// Storage of a constant, and an array literal of literals, is static data.
TEST(LowerScalars, AViewOfStaticDataOutlivesItsStatement) {
    const Made made = made_one("const k: [u8; 3] = [4, 5, 6]\n"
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
                               "}\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(end_of(made, run(made, "main.f", {})), "65");
    EXPECT_EQ(end_of(made, run(made, "main.g", {})), "-8");
    EXPECT_EQ(end_of(made, run(made, "main.h", {})), "0");
    EXPECT_EQ(end_of(made, run(made, "main.rows", {})), "3");
    EXPECT_EQ(end_of(made, run(made, "main.flags", {})), "true");
    EXPECT_EQ(end_of(made, run(made, "main.words", {})), "\"b\t\"");
}

// An untyped constant has a value of each type that it is used at.
TEST(LowerScalars, AnUntypedArrayConstantAtTwoTypes) {
    EXPECT_EQ(result_of("const k = [1, 2]\n"
                        "fn small(v: [u8; 2]) -> u8 { return v[1] }\n"
                        "fn large(v: [u64; 2]) -> u64 { return v[0] }\n"
                        "fn f() -> u64 { return large(k) + u64(small(k)) }\n",
                        "main.f"),
              "3");
}

TEST(LowerScalars, AConstantWithNoValueIsAFaultOfTheCompiler) {
    const analysis_fixture::Typed typed = analysis_fixture::type_check(
        {{.path = "main", .text = "const k: u8 = 1\nfn f() -> u8 { return k }"}});
    const auto lowered = nex::lower::lower(typed.checked.map, typed.checked.package,
                                           typed.checked.resolution, typed.analysis);
    ASSERT_FALSE(lowered.has_value());
    EXPECT_TRUE(lowered.error().contains("constant k ")) << lowered.error();
}

// ----- What is not lowered -----

// Each function is reported once, at the first such construct, and the others are lowered.
TEST(LowerScalars, WhatHasNoIrYetIsReportedOnceForEachFunction) {
    const Made made = made_one("fn half(x: f64) -> f64 { return x * 0.5 }\n"
                               "fn loop(n: u8) -> u8 {\n"
                               "    for i in 0..n { if i > 1 { print(\"first\") } }\n"
                               "    print(\"second\")\n"
                               "    return n\n"
                               "}\n"
                               "fn text(s: str) -> usize { return s.bytes().len }\n"
                               "fn fine() -> u8 { return 3 }\n"
                               "fn calls() -> u8 { return fine() + loop(0) }\n"
                               "fn halved() { _ = half(1.0) }\n");
    EXPECT_EQ(reports(made), (Strings{left_out("x", "a value of type f64"),
                                      left_out("print(\"first\")", "a call of print"),
                                      left_out("s.bytes()", "a call of str.bytes"),
                                      left_out("half(1.0)", "a value of type f64")}));
    EXPECT_EQ(end_of(made, run(made, "main.fine", {})), "3");
    // A function that is not lowered is still declared, so that its callers are.
    EXPECT_TRUE(nex::ir::print(made.lowered.module).contains("fn main.loop(%0) -> u8 (no body)\n"));
    EXPECT_EQ(end_of(made, run(made, "main.calls", {})).substr(0, 5), "fault");
}

TEST(LowerScalars, AGenericFunctionIsReportedAtItsNameAndAtItsCalls) {
    const Made made = made_one("struct Box<T> {\n"
                               "    value: T\n"
                               "    fn size() -> usize { return 1 }\n"
                               "}\n"
                               "fn same<T: Copy>(x: T) -> T { return x }\n"
                               "fn f() -> u8 { return 1 + same(2) }\n");
    EXPECT_EQ(reports(made), (Strings{left_out("size", "a generic function"),
                                      left_out("same", "a generic function"),
                                      left_out("same(2)", "a call of a generic function")}));
}

TEST(LowerScalars, TheLimitKeepsTheFirstReportsAndAddsANote) {
    const std::string three = "fn a(x: f32) { }\nfn b(y: f32) { }\nfn c(z: f32) { }\n";
    EXPECT_EQ(reports(made_one(three, {.max_diagnostics = 1})),
              (Strings{left_out("x", "a value of type f32"),
                       "NX0105 'y': 2 further errors were not reported"}));
    EXPECT_EQ(reports(made_one(three, {.max_diagnostics = 2})).back(),
              "NX0105 'z': 1 further error was not reported");
    EXPECT_EQ(reports(made_one(three, {.max_diagnostics = 3})).size(), 3U);
    EXPECT_EQ(reports(made_one(three, {.max_diagnostics = nex::kNoDiagnosticLimit})).size(), 3U);
}

TEST(LowerScalars, TheCodeHasARowThatSaysItIsALimitOfTheCompiler) {
    EXPECT_EQ(nex::lower::kNotLowered.text(), "NX1001");
    const std::ifstream input{nex_test::repo_root() / "docs" / "contracts" / "diagnostic-codes.md"};
    std::ostringstream contents;
    contents << input.rdbuf();
    const std::string registry = contents.str();
    const std::size_t row = registry.find("\n| NX1001 |");
    ASSERT_NE(row, std::string::npos);
    const std::string line = registry.substr(row, registry.find('\n', row + 1) - row);
    EXPECT_TRUE(line.contains("not a rule of the language")) << line;
}

// ----- The module -----

TEST(LowerScalars, FunctionsAreInModuleThenSourceOrder) {
    const names_fixture::Module a{.path = "a",
                                  .text = "pub const k: [u8; 1] = [1]\n"
                                          "pub fn late(v: View<u8>) -> usize { return v.len }\n"
                                          "pub fn early() -> u8 { return k[0] }\n"};
    const names_fixture::Module b{.path = "b",
                                  .text = "import a\n"
                                          "fn f() -> usize { return a.late(a.k) }\n"
                                          "test \"t\" { assert(f() == 1) }\n"};
    const std::string printed = nex::ir::print(made({a, b}).lowered.module);
    EXPECT_EQ(nex::ir::print(made({b, a}).lowered.module), printed);
    std::vector<std::size_t> places;
    for (const std::string_view line :
         {"\nfn a.late(", "\nfn a.early(", "\nfn b.f(", "\ntest \"t\""}) {
        places.push_back(printed.find(line));
    }
    EXPECT_NE(places.back(), std::string::npos) << printed;
    EXPECT_TRUE(std::ranges::is_sorted(places)) << printed;
}

// Types that hold one another are lowered with no recursion.
TEST(LowerScalars, ADeepType) {
    constexpr int kDepth = 20'000;
    std::string source = "type A0 = u8\n";
    for (int at = 1; at <= kDepth; ++at) {
        source += std::format("type A{} = [A{}; 1]\n", at, at - 1);
    }
    source += std::format("fn f(v: View<A{}>) -> usize {{ return v.len }}\n", kDepth);
    EXPECT_EQ(result_of(std::move(source), "main.f", {view_of(store(parts({})))}), "0");
}

}  // namespace
