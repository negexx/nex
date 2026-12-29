// Required constants, compile-time assertions, array lengths and constant indexes (spec,
// Constants; R12, R15, D3, D4 and D9).
#include "analysis/analysis.hpp"
#include "analysis/needs.hpp"
#include "analysis/requirements.hpp"
#include "analysis_fixture.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_errors;
using names_fixture::Reported;

struct Row {
    std::string_view source;
    std::string_view code;  // empty: clean
    std::uint64_t line{1};
};

[[nodiscard]] std::vector<Reported> one_in_main(std::string code, std::uint64_t line) {
    return {{.code = std::move(code), .module = "main", .line = line}};
}

void expect_rows(const std::vector<Row>& rows) {
    for (const Row& row : rows) {
        SCOPED_TRACE(row.source);
        const std::vector<Reported> expected = row.code.empty()
                                                   ? std::vector<Reported>{}
                                                   : one_in_main(std::string{row.code}, row.line);
        EXPECT_EQ(type_errors(std::string{row.source}), expected);
    }
}

TEST(AnalysisConstants, TheBriefTable) {
    expect_rows({
        {.source = "const a: u8 = 200 + 100 - 100\n", .code = "NX0702"},
        {.source = "const a: u8 = 256\n", .code = "NX0403"},
        {.source = "const a: i32 = 1 / 0\n", .code = "NX0702"},
        {.source = "const a: i64 = -(-9223372036854775808)\n", .code = "NX0702"},
        {.source = "const a = 18446744073709551615 + 1 - 1\n"
                   "comptime assert(a == 18446744073709551615)\n",
         .code = ""},
        {.source = "const a = 18446744073709551615 + 1\n", .code = ""},
        {.source = "const a = 18446744073709551615 + 1\nconst b: u64 = a\n",
         .code = "NX0403",
         .line = 2},
        {.source = "comptime assert(-7 / 2 == -3)\ncomptime assert(-7 % 2 == -1)\n", .code = ""},
        {.source = "comptime assert(0xFF == 255)\n"
                   "comptime assert(0b1010_0101 == 165)\n"
                   "comptime assert(0xdead_BEEF == 3735928559)\n"
                   "comptime assert(1_000_000 == 1000000)\n"
                   "comptime assert(2.5e-3 == 0.0025)\n"
                   "comptime assert(1_000.5 == 1000.5)\n",
         .code = ""},
        {.source = "fn g() -> u8 { return 0 }\nconst a: u8 = g()\n", .code = "NX0701", .line = 2},
        {.source = "const a = b\nconst b = a\n", .code = "NX0701"},
        {.source = "comptime assert(1 < 2)\nconst n: usize = 4\ncomptime assert(n == 4)\n",
         .code = ""},
        {.source = "comptime assert(false)\n", .code = "NX0703"},
        {.source = "fn g() -> bool { return true }\ncomptime assert(g())\n",
         .code = "NX0701",
         .line = 2},
    });
}

TEST(AnalysisConstants, AConstantSetsAnArrayLength) {
    expect_rows({
        {.source = "const n: usize = 2 + 2\nfn f(a: [u8; n]) { let b: [u8; 4] = a }\n", .code = ""},
        {.source = "const n = 2 + 2\nfn f(a: [u8; n]) { let b: [u8; 3] = a }\n",
         .code = "NX0401",
         .line = 2},
        {.source = "fn f(a: [u8; 1 + 1]) { let b: [u8; 2] = a }\n", .code = ""},
        // An alias whose length is evaluated, after the aliases and structs that it needs.
        {.source = "type Tail = [u8; head.len]\n"
                   "type Head = [u8; 2]\n"
                   "const head: Head = [0, 0]\n"
                   "fn f(a: Tail) { let b: [u8; 3] = a }\n",
         .code = "NX0401",
         .line = 4},
        {.source = "type Block = [u8; size.n]\n"
                   "const size = Size { n: 3 }\n"
                   "struct Size { n: usize }\n"
                   "struct S { b: Block }\n"
                   "fn f(s: S) { let a: [u8; 2] = s.b }\n",
         .code = "NX0401",
         .line = 5},
        // Declarations before what their lengths name, through aliases and struct fields.
        {.source = "struct S { a: Block, b: [u8; size.n] }\n"
                   "type Block = [u8; four]\n"
                   "const four: usize = two.len + two.len\n"
                   "const two: [u8; 2] = [0, 0]\n"
                   "const size = Size { n: 3 }\n"
                   "struct Size { n: usize }\n"
                   "fn f(s: S) {\n"
                   "    let a: [u8; 4] = s.a\n"
                   "    let b: [u8; 3] = s.b\n"
                   "}\n",
         .code = ""},
        // In a body, a local constant and a match arm block.
        {.source = "fn f(c: bool) {\n"
                   "    const k = 2\n"
                   "    let a: [u8; k * 2] = [0, 0, 0, 0]\n"
                   "    let b: [[u8; k]; 2] = [[0, 0], [0, 0]]\n"
                   "}\n",
         .code = ""},
        {.source = "fn f() {\n    let a: [u8; 2 - 3] = []\n}\n", .code = "NX0702", .line = 2},
        {.source = "fn f(a: [u8; 0 - 1]) {}\n", .code = "NX0702"},
        {.source = "fn f(a: [u8; 1 / 0]) { let b: u8 = true }\n", .code = "NX0702"},
        {.source = "fn f(a: [u8; true]) {}\n", .code = "NX0401"},
        {.source = "const n: u8 = 4\nfn f(a: [u8; n]) {}\n", .code = "NX0401", .line = 2},
        {.source = "fn g() -> usize { return 1 }\nfn f(a: [u8; g()]) {}\n",
         .code = "NX0701",
         .line = 2},
        {.source = "fn f(x: usize) {\n    let a: [u8; x] = []\n}\n", .code = "NX0701", .line = 2},
    });
}

// A length that is not a literal is evaluated before the check of containment.
TEST(AnalysisConstants, AComputedLengthHoldsItsElements) {
    expect_rows({
        {.source = "const n: usize = 2\nstruct S { x: [S; n] }\n", .code = "NX0401", .line = 2},
        {.source = "struct S { x: [S; 1 + 1] }\n", .code = "NX0401"},
    });
}

TEST(AnalysisConstants, AConstantIndexOutOfRangeIsNX0406) {
    expect_rows({
        {.source = "const last: usize = 2\n"
                   "fn f(bytes: [u8; 2]) {\n"
                   "    _ = bytes[last]\n"
                   "}\n",
         .code = "NX0406",
         .line = 3},
        {.source = "fn f(bytes: [u8; 2]) {\n    const last = 2\n    _ = bytes[..last]\n}\n",
         .code = ""},
        {.source = "fn f(bytes: [u8; 2]) {\n    const last = 3\n    _ = bytes[..last]\n}\n",
         .code = "NX0406",
         .line = 3},
        {.source = "fn f(bytes: [u8; 2]) {\n    _ = bytes[1 + 1]\n}\n", .code = ""},
        {.source = "const t: [u8; 2] = [1, 2]\nconst x = t[1 + 1]\n", .code = "NX0406", .line = 2},
        {.source = "const t: [u8; 2] = [1, 2]\nconst i: usize = 5\nconst x = t[i]\n",
         .code = "NX0406",
         .line = 3},
        {.source = "const t: [u8; 2] = [1, 2]\ncomptime assert(t[^1] == 2)\n", .code = ""},
    });
}

TEST(AnalysisConstants, FieldsAndElementsOfConstantsAreConstant) {
    expect_rows({
        {.source = "struct P { x: u8, y: [u8; 2], z: u8 = 7 }\n"
                   "enum E { a, b(u8) }\n"
                   "const p = P { x: 1, y: [2, 3] }\n"
                   "const t: [P; 2] = [p, P { x: p.y[1], y: p.y, z: 9 }]\n"
                   "comptime assert(p.x == 1)\n"
                   "comptime assert(p.z == 7)\n"
                   "comptime assert(p.y[0] == 2)\n"
                   "comptime assert(t[1].x == 3)\n"
                   "comptime assert(t[1].z == 9)\n"
                   "comptime assert(t[0].y.len == 2)\n"
                   "comptime assert(t.len == 2)\n"
                   "comptime assert((P { x: 4, y: [0, 0] }).x == 4)\n"
                   "const c: E = .b(p.x)\n"
                   "const d = E.a\n"
                   "const o: Option<u8> = .some(p.x)\n",
         .code = ""},
        {.source = "const s: [u8; 2] = [1, 2]\n"
                   "const t: [u8; 5] = [0, ..s, ..s]\n"
                   "comptime assert(t.len == 5)\n"
                   "comptime assert(t[2] == 2)\n"
                   "comptime assert(t[3] == 1)\n",
         .code = ""},
        {.source = "struct P { x: u8 = g() }\n"
                   "fn g() -> u8 { return 0 }\n"
                   "const p = P { }\n"
                   "const q = p.x\n",
         .code = "NX0701",
         .line = 4},
        {.source = "struct P { x: u8 = 200 + 100 }\nconst a = P { }.x\n", .code = "NX0702"},
        {.source = "struct P { x: u8 = k }\nconst k: u8 = P { x: 1 }.x\n"
                   "comptime assert(P { }.x == 1)\n",
         .code = ""},
        {.source = "struct P { x: u8 = k }\nconst k: u8 = P { }.x\n", .code = "NX0701", .line = 2},
    });
}

TEST(AnalysisConstants, ArithmeticInABodyIsNotFolded) {
    expect_rows({
        {.source = "fn f() {\n    let a: u8 = 200 + 100\n}\n", .code = ""},
        {.source = "fn f() {\n    const a: u8 = 200 + 100\n}\n", .code = "NX0702", .line = 2},
    });
}

TEST(AnalysisConstants, ConstantsAreComputedExactly) {
    expect_rows({
        {.source = "const a: u8 = u8(200)\nconst b: u64 = u64(a) * 2\ncomptime assert(b == 400)\n",
         .code = ""},
        {.source = "const x: f32 = 16777216.0 + 1.0\ncomptime assert(x == 16777216.0)\n",
         .code = ""},
        {.source = "const x: f64 = 1.0 / 0.0\ncomptime assert(x > 1e308)\n", .code = ""},
        {.source = "const h = 0.5\nconst x: f32 = h * 2.0\ncomptime assert(x == 1.0)\n",
         .code = ""},
        {.source = "comptime assert(!(1 == 2) && (true || false) && true != false)\n", .code = ""},
        {.source = "comptime assert(9223372036854775807 + 1 > 0)\n", .code = "NX0702"},
        {.source = "comptime assert(1)\n", .code = "NX0404"},
    });
}

// R15.
TEST(AnalysisConstants, DivisionTruncatesTowardZero) {
    expect_rows({{.source = "comptime assert(7 / -2 == -3)\n"
                            "comptime assert(7 % -2 == 1)\n"
                            "comptime assert(-7.5 % 2.0 == -1.5)\n",
                  .code = ""}});
}

// An untyped integer over i64 is u64 where nothing is asked of it (R1), and a use of a constant is
// as wide as its value.
TEST(AnalysisConstants, AConstantIsAsWideAsItsValue) {
    expect_rows({
        {.source = "const c = 9223372036854775807 + 1\nfn f() {\n    _ = c + 0\n}\n", .code = ""},
        {.source = "const h = 18446744073709551615 / 2\nfn f() {\n    _ = h == -1\n}\n",
         .code = ""},
        {.source = "const w = 18446744073709551615\nfn f() {\n    _ = w == 1\n    _ = w\n}\n",
         .code = ""},
        {.source = "const c = 18446744073709551615 + 1\nfn f() {\n    _ = c\n}\n",
         .code = "NX0403",
         .line = 3},
        {.source = "const c = 300\nfn f() {\n    let x: u8 = c\n}\n", .code = "NX0403", .line = 3},
        {.source = "const c = 1e300\nfn f() {\n    let x: f32 = c\n}\n",
         .code = "NX0403",
         .line = 3},
    });
}

// R2: a constant made of literals takes the type of each use, arrays and Option.some included.
TEST(AnalysisConstants, AConstantOfLiteralsInsideAValueTakesEachUse) {
    expect_rows({
        {.source = "const c = Option.some(1)\n"
                   "fn f() {\n"
                   "    let a: Option<u8> = c\n"
                   "    let b: Option<i64> = c\n"
                   "}\n",
         .code = ""},
        {.source = "const c = Option.some(300)\nfn f() {\n    let a: Option<u8> = c\n}\n",
         .code = "NX0403",
         .line = 3},
        {.source = "const c = Option.some(1)\nfn f() {\n    let a: u8 = c\n}\n",
         .code = "NX0401",
         .line = 3},
        {.source = "const t = [1, 2]\n"
                   "const u = [..t, 3]\n"
                   "const v = [[1], [2]]\n"
                   "comptime assert(t[1] == 2)\n"
                   "comptime assert(u.len == 3)\n"
                   "comptime assert(v[1][0] == 2)\n"
                   "fn f(x: u8) {\n"
                   "    let a: [u8; 2] = t\n"
                   "    let b: [i32; 3] = u\n"
                   "    let d: [[u8; 1]; 2] = v\n"
                   "    let e: View<u8> = t\n"
                   "    _ = t[0] == x\n"
                   "    _ = Option.some(t[0])\n"
                   "}\n",
         .code = ""},
        {.source = "const t = [1, 2]\nfn f() {\n    let a: [u8; 3] = t\n}\n",
         .code = "NX0401",
         .line = 3},
        {.source = "const t = [1, 300]\nfn f() {\n    let a: [u8; 2] = t\n}\n",
         .code = "NX0403",
         .line = 3},
        {.source = "const t = [1.5]\nfn f() {\n    let a: [u8; 1] = t\n}\n",
         .code = "NX0401",
         .line = 3},
        {.source = "const t = [1, 2.0]\n", .code = "NX0401"},
        {.source = "fn f() {\n    const t = [1, 2]\n    let a: [u8; 2] = t\n}\n", .code = ""},
    });
}

// R12: one diagnostic for each cycle, whatever it goes through.
TEST(AnalysisConstants, ACycleOfConstantsIsNX0701Once) {
    expect_rows({
        {.source = "const a = a + 1\n", .code = "NX0701"},
        {.source = "const a = match a { _ => 1 }\n", .code = "NX0701"},
        {.source = "const a: u8 = b\nconst b: u8 = a\n"
                   "fn f() {\n    let x: u8 = a + b\n}\ncomptime assert(a == 0)\n",
         .code = "NX0701"},
        {.source = "struct W {\n"
                   "    x: bool\n"
                   "    fn one<U>(take a: U) -> U { return a }\n"
                   "}\n"
                   "fn wrap<T>(a: T, take w: W) -> W { return w }\n"
                   "const a = wrap(a, W { x: true }).one(1)\n"
                   "fn f() {\n    _ = a\n}\n",
         .code = "NX0701",
         .line = 6},
        {.source = "const n: usize = a.len\nconst a: [u8; n] = [0]\n", .code = "NX0701"},
        {.source = "const a: [u8; n] = [0]\nconst n: usize = a.len\n", .code = "NX0701"},
        {.source = "struct S { x: u8 = k }\nconst k: u8 = S { }.x\n", .code = "NX0701", .line = 2},
    });
}

// NX0701 covers a constant of a block too.
TEST(AnalysisConstants, ALocalConstantIsConstant) {
    expect_rows({
        {.source = "enum E { a, b }\n"
                   "fn f(c: E) {\n"
                   "    const k = match c {\n"
                   "        .a => {\n            return\n        }\n"
                   "        .b => {\n            return\n        }\n"
                   "    }\n"
                   "}\n",
         .code = "NX0701",
         .line = 3},
        {.source = "fn f(x: u8) {\n    const k: u8 = x\n}\n", .code = "NX0701", .line = 2},
        {.source = "fn f() {\n    let x: u8 = 1\n    const k = x + 1\n}\n",
         .code = "NX0701",
         .line = 3},
        {.source = "fn g() -> u8 { return 0 }\nfn f() {\n    const k: u8 = g()\n}\n",
         .code = "NX0701",
         .line = 3},
        {.source = "const n: usize = 2\n"
                   "fn f() {\n"
                   "    const a = n + 1\n"
                   "    const b: usize = a * 2\n"
                   "    comptime assert(b == 6)\n"
                   "    comptime assert(a == 4)\n"
                   "}\n",
         .code = "NX0703",
         .line = 6},
    });
}

// R11: a member of a result is reported in a length and in a comptime assert too.
TEST(AnalysisConstants, AMemberOfAResultIsReportedInLengthsAndAssertions) {
    expect_rows({
        {.source = "enum E { bad }\n"
                   "const R: Result<usize, E> = .ok(1)\n"
                   "fn f(a: [u8; R.value]) {}\n",
         .code = "NX0501",
         .line = 3},
        {.source = "enum E { bad }\n"
                   "const R: Result<usize, E> = .ok(1)\n"
                   "fn f() {\n    let a: [u8; R.value] = []\n}\n",
         .code = "NX0501",
         .line = 4},
        {.source = "enum E { bad }\n"
                   "fn g() -> u8 throws(E) { return 0 }\n"
                   "comptime assert(g().value == 1)\n",
         .code = "NX0501",
         .line = 3},
        {.source = "enum E { bad }\n"
                   "fn g() -> u8 throws(E) { return 0 }\n"
                   "fn f() {\n    comptime assert(g().value == 1)\n}\n",
         .code = "NX0501",
         .line = 4},
    });
}

TEST(AnalysisConstants, ABadConstantIsReportedOnce) {
    std::string text{"const a: u8 = 1 / 0\nfn f() {\n"};
    for (std::size_t at = 0; at < 1'000; ++at) {
        std::format_to(std::back_inserter(text), "    let x{}: u8 = a\n", at);
    }
    text += "}\n";
    EXPECT_EQ(type_errors(text), one_in_main("NX0702", 1));
}

TEST(AnalysisConstants, RepeatedSquaringStopsAtTheLimit) {
    std::string text{"const a0 = 18446744073709551615\n"};
    for (std::size_t at = 1; at <= 7; ++at) {
        std::format_to(std::back_inserter(text), "const a{} = a{} * a{}\n", at, at - 1, at - 1);
    }
    EXPECT_EQ(type_errors(text), one_in_main("NX0702", 8));
}

TEST(AnalysisConstants, DoublingSpreadsOverflowWithoutExpanding) {
    std::string text{"const a0: [u8; 1] = [0]\n"};
    for (std::size_t at = 1; at <= 70; ++at) {
        std::format_to(std::back_inserter(text), "const a{} = [..a{}, ..a{}]\n", at, at - 1,
                       at - 1);
    }
    text += "comptime assert(a63[0] == 0)\n";
    EXPECT_EQ(type_errors(text), one_in_main("NX0702", 65));
}

// A constant that is used often is checked against each type once.
TEST(AnalysisConstants, ALargeConstantUsedOftenIsChecked) {
    constexpr std::size_t kLength = 20'000;
    std::string text{"const t = [0"};
    for (std::size_t at = 1; at < kLength; ++at) {
        text += ", 0";
    }
    text += "]\nfn f() {\n";
    for (std::size_t at = 0; at < kLength; ++at) {
        text += "    _ = t\n";
    }
    text += "}\n";
    EXPECT_EQ(type_errors(text), std::vector<Reported>{});
}

// Each part that constants share is checked against a type once.
TEST(AnalysisConstants, AChainOfSpreadConstantsIsChecked) {
    constexpr std::size_t kLength = 10'000;
    std::string text{"const a0 = [0]\n"};
    std::string body{"fn f() {\n"};
    for (std::size_t at = 1; at < kLength; ++at) {
        std::format_to(std::back_inserter(text), "const a{} = [..a{}, 0]\n", at, at - 1);
        std::format_to(std::back_inserter(body), "    _ = a{}\n", at);
    }
    EXPECT_EQ(type_errors(text + body + "}\n"), std::vector<Reported>{});
}

// The arrays a0, a1 and so on, each of spreads of earlier ones and of new numbers in an order that
// a fixed sequence picks, and an assert for each of their elements, from either end.
TEST(AnalysisConstants, EveryElementThroughManySpreadsIsTheOneThatWasSpread) {
    std::vector<std::vector<std::uint32_t>> arrays{{}};
    std::string text{"const a0: [u64; 0] = []\n"};
    std::uint32_t state = 1;
    std::uint32_t number = 0;
    const auto pick = [&state](std::size_t below) {
        state = (state * 75U) % 65537U;
        return state % below;
    };
    for (std::size_t at = 1; at <= 40; ++at) {
        std::vector<std::uint32_t> made;
        std::string elements;
        for (std::size_t part = 0; part < 4; ++part) {
            if (part > 0) {
                elements += ", ";
            }
            // Mostly the array before, so that the chains are long, and it can come twice.
            const std::size_t kind = pick(4);
            if (kind == 0) {
                elements += std::to_string(number);
                made.push_back(number++);
                continue;
            }
            const std::size_t from = kind == 1 ? pick(at) : at - 1;
            const std::vector<std::uint32_t>& spread = arrays[from];
            if (made.size() + spread.size() > 60) {
                elements += "..a0";
                continue;
            }
            std::format_to(std::back_inserter(elements), "..a{}", from);
            made.insert(made.end(), spread.begin(), spread.end());
        }
        std::format_to(std::back_inserter(text), "const a{}: [u64; {}] = [{}]\n", at, made.size(),
                       elements);
        arrays.push_back(std::move(made));
    }
    for (std::size_t at = 1; at < arrays.size(); ++at) {
        const std::size_t size = arrays[at].size();
        for (std::size_t index = 0; index < size; ++index) {
            std::format_to(
                std::back_inserter(text),
                "comptime assert(a{0}[{1}] == {2})\ncomptime assert(a{0}[^{3}] == {2})\n", at,
                index, arrays[at][index], size - index);
        }
    }
    EXPECT_EQ(type_errors(text), std::vector<Reported>{});
}

// A declaration with a computed length comes after what the length needs, wherever that is
// written.
TEST(AnalysisConstants, ADeclarationIsTypedAfterWhatItsLengthsNeed) {
    expect_rows({
        {.source = "const two: usize = 2\n"
                   "struct C { z: [u8; b.y.len] }\n"
                   "struct B { y: [u8; two] }\n"
                   "const b = B { y: [0, 0] }\n"
                   "fn f(c: C) { let x: [u8; 3] = c.z }\n",
         .code = "NX0401",
         .line = 5},
        {.source = "struct C { z: [u8; o.inner.y.len] }\n"
                   "const o = Outer { inner: B { y: [0, 0, 0] } }\n"
                   "struct Outer { inner: B }\n"
                   "struct B { y: [u8; 1 + 1] }\n",
         .code = "NX0401",
         .line = 2},
        {.source = "struct C { z: [u8; k.len] }\n"
                   "const k: Pair = [0, 0, 0]\n"
                   "type Pair = [u8; 1 + 1]\n",
         .code = "NX0401",
         .line = 2},
        // Types that name each other need no more than the lengths of each.
        {.source = "struct A { x: [u8; 1 + 1], next: Option<Buffer<B>> }\n"
                   "struct B { y: [u8; a.x.len], prev: Option<Buffer<A>> }\n"
                   "const a = A { x: [0, 0], next: .none }\n"
                   "fn f(b: B) { let x: [u8; 2] = b.y }\n",
         .code = ""},
    });
    // Through modules, in the order of neither.
    const auto typed = analysis_fixture::type_check(
        {{.path = "main",
          .text =
              "import z.{b}\nstruct C { z: [u8; b.y.len] }\nfn f(c: C) { let x: [u8; 3] = c.z }\n"},
         {.path = "z",
          .text = "const two: usize = 2\npub struct B { pub y: [u8; two] }\n"
                  "pub const b = B { y: [0, 0] }\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              one_in_main("NX0401", 3));
}

// A use of a constant over i64 that nothing is asked of is a u64 (R1).
TEST(AnalysisConstants, AnUnaskedUseOfAWideConstantIsU64) {
    const auto typed = analysis_fixture::type_check(
        {{.path = "main", .text = "const c = 9223372036854775807 + 1\nfn f() {\n    _ = c\n}\n"}});
    std::vector<std::string> spelled;
    for (const auto& info : typed.analysis.modules.front().expressions) {
        if (info) {
            spelled.push_back(typed.analysis.types.spell(info->type, typed.checked.resolution));
        }
    }
    EXPECT_TRUE(std::ranges::contains(spelled, "u64"));
    EXPECT_FALSE(std::ranges::contains(spelled, "i64"));
}

// R12: a length that needs the declaration that holds it, through constants, is a cycle too.
TEST(AnalysisConstants, ACycleThroughALengthIsNX0701) {
    expect_rows({
        // At the first constant of the cycle (R12), and at the length where there is none.
        {.source = "struct S { b: [u8; k.b.len] }\nconst k = S { b: [] }\n",
         .code = "NX0701",
         .line = 2},
        {.source = "const k: usize = S { b: [] }.b.len\nstruct S { b: [u8; k] }\n",
         .code = "NX0701"},
        {.source = "type T = [u8; k.len]\nconst k: T = []\n", .code = "NX0701", .line = 2},
        {.source = "type A = [u8; k.len]\ntype B = A\nconst k: B = []\n",
         .code = "NX0701",
         .line = 3},
        {.source = "struct S { a: [u8; S { a: [] }.a.len] }\n", .code = "NX0701"},
        {.source = "const k: usize = f([])\nfn f(a: [u8; k]) -> usize { return 1 }\n",
         .code = "NX0701"},
        // No cycle: a type that a constant names need not hold the length that uses it.
        {.source = "struct S { a: [u8; n], next: Option<Buffer<S>> }\n"
                   "const n: usize = 2\n"
                   "const s = S { a: [0, 0], next: .none }\n",
         .code = ""},
    });
}

// A need that no other one shares a component with is a cycle where it reads itself as it is typed,
// and not where only its value may be read.
TEST(AnalysisConstants, ANeedThatStandsAloneIsACycleByItsHardArcsOnly) {
    expect_rows({
        // A constant that needs itself.
        {.source = "const a = a\n", .code = "NX0701"},
        {.source = "const a: usize = a\n", .code = "NX0701"},
        // A length alone in a cycle.
        {.source = "struct S { a: [u8; S { a: [] }.a.len] }\n", .code = "NX0701"},
        // A default that reaches itself through a soft arc only: no cycle until it is read.
        {.source = "struct S { n: usize = S { }.n }\n", .code = ""},
        {.source = "struct S { n: usize = S { }.n }\nconst k = S { }.n\n",
         .code = "NX0701",
         .line = 2},
        {.source = "const a: bool = true || a\ncomptime assert(a)\n", .code = ""},
    });
}

// Each declaration is one line. The program is the declarations in every order and then the tail,
// and expected says what is reported for an order.
void expect_in_every_order(
    const std::vector<std::string_view>& declarations, std::string_view tail,
    const std::function<std::vector<Reported>(std::span<const std::string_view>)>& expected) {
    std::vector<std::size_t> order(declarations.size());
    std::ranges::iota(order, std::size_t{0});
    for (bool more = true; more; more = std::ranges::next_permutation(order).found) {
        std::vector<std::string_view> lines;
        std::string text;
        lines.reserve(order.size());
        for (const std::size_t at : order) {
            lines.push_back(declarations[at]);
            text += declarations[at];
            text += '\n';
        }
        text += tail;
        SCOPED_TRACE(text);
        ASSERT_EQ(type_errors(text), expected(lines));
    }
}

// The line of the declaration that begins so, from 1.
[[nodiscard]] std::uint64_t line_of(std::span<const std::string_view> lines,
                                    std::string_view begins) {
    const auto found = std::ranges::find_if(
        lines, [begins](std::string_view line) { return line.starts_with(begins); });
    return static_cast<std::uint64_t>(found - lines.begin()) + 1;
}

// A length is typed after what it needs, whatever is written first, also where the types of the
// declarations name each other.
TEST(AnalysisConstants, LengthsDoNotDependOnTheOrderOfDeclarations) {
    expect_in_every_order(
        {"struct B { y: [u8; a.x.len], prev: Option<Buffer<A>> }",
         "struct A { x: [u8; c.n], next: Option<Buffer<B>> }",
         "const a = A { x: [0, 0], next: .none }", "const c = C { n: 2, b: .none }",
         "struct C { n: usize, b: Option<Buffer<B>> }"},
        "fn f(b: B) {\n    let z: [u8; 3] = b.y\n}\n",
        [](std::span<const std::string_view>) { return one_in_main("NX0401", 7); });
}

// A constant that reaches the type that needs it through a field of a field, or through a default,
// is a cycle in every order.
TEST(AnalysisConstants, ACycleThroughFieldsIsNX0701InEveryOrder) {
    const auto at_k = [](std::span<const std::string_view> lines) {
        return one_in_main("NX0701", line_of(lines, "const k"));
    };
    expect_in_every_order({"struct Outer { s: S = S { field: 2, b: [] } }", "const k = Outer { }",
                           "struct S { field: usize, b: [u8; k.s.field] }"},
                          "fn f(s: S) {\n    let x: u8 = s.b\n}\n", at_k);
    expect_in_every_order({"struct Outer { s: S }", "const k = Outer { s: S { field: 2, b: [] } }",
                           "struct S { field: usize, b: [u8; k.s.field] }"},
                          "fn f(s: S) {\n    let x: u8 = s.b\n}\n", at_k);
    expect_in_every_order({"struct Outer { s: S }", "const k: Outer = make()",
                           "struct S { field: usize, b: [u8; k.s.field] }"},
                          "fn make() -> Outer { return make() }\n", at_k);
    expect_in_every_order({"struct S { x: u8 = k }", "const k: u8 = S { }.x"}, "", at_k);
    // Through a case, an element and a default that a literal leaves to be.
    expect_in_every_order(
        {"enum E { one(S) }", "const k = [E.one(S { b: [] })]", "struct S { b: [u8; k.len] }"}, "",
        at_k);
    expect_in_every_order({"struct T { n: usize = S { b: [] }.b.len, m: u8 }",
                           "const k = T { m: 0 }", "struct S { b: [u8; k.n] }"},
                          "", at_k);
}

// Through aliases, elements and defaults, with a constant and with none.
TEST(AnalysisConstants, LengthsThroughAliasesElementsAndDefaults) {
    const auto clean = [](std::span<const std::string_view>) { return std::vector<Reported>{}; };
    expect_in_every_order({"type Pair = [u8; 1 + 1]", "struct B { v: Pair }",
                           "const k = [B { v: [0, 0] }]", "struct C { w: [u8; k[0].v.len] }"},
                          "fn f(c: C) {\n    let x: [u8; 2] = c.w\n}\n", clean);
    // A value of a generic field is read through the literal that made it.
    expect_in_every_order({"struct Box<T> { value: T }", "struct B { v: [u8; 1 + 1] }",
                           "const b = Box { value: B { v: [0, 0] } }",
                           "struct C { w: [u8; b.value.v.len] }"},
                          "fn f(c: C) {\n    let x: [u8; 2] = c.w\n}\n", clean);
    expect_in_every_order({"type A = [u8; k.v.len]", "struct B { v: A }", "const k = B { v: [] }"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", line_of(lines, "const k"));
                          });
    expect_in_every_order(
        {"struct T { n: usize = S { b: [] }.b.len }", "struct S { b: [u8; T { }.n] }"}, "",
        [](std::span<const std::string_view> lines) {
            return one_in_main("NX0701", line_of(lines, "struct S"));
        });
}

// Types that only mention each other make no cycle: a constant needs what typing it reads.
TEST(AnalysisConstants, ATypeThatIsOnlyMentionedIsNoCycle) {
    const auto clean = [](std::span<const std::string_view>) { return std::vector<Reported>{}; };
    expect_in_every_order(
        {"struct S { a: [u8; n.len] }", "const n: [Option<Buffer<S>>; 2] = [.none, .none]"},
        "fn f(s: S) {\n    let x: [u8; 2] = s.a\n}\n", clean);
    expect_in_every_order({"struct S { a: [u8; h.n], next: Option<Buffer<H>> }",
                           "struct H { n: usize, s: Option<Buffer<S>> }",
                           "const h = H { n: 2, s: .none }"},
                          "fn f(s: S) {\n    let x: [u8; 2] = s.a\n}\n", clean);
    // A field that is given needs no default, whatever the default names.
    expect_in_every_order({"struct P { x: u8 = k, y: u8 = 1 }", "const k: u8 = P { x: 1 }.y",
                           "struct S { b: [u8; usize(k)] }"},
                          "fn f(s: S) {\n    let x: [u8; 1] = s.b\n}\n", clean);
}

// && and || evaluate their right side only where the left one does not decide, and the right one
// is a constant form all the same.
TEST(AnalysisConstants, AndAndOrShortCircuit) {
    expect_rows({
        {.source = "const n = 0\ncomptime assert(n == 0 || 100 / n > 1)\n", .code = ""},
        {.source = "comptime assert(!(false && 1 / 0 == 0))\n", .code = ""},
        {.source = "const x: u8 = 200\ncomptime assert(true || x + x == 0)\n", .code = ""},
        // An index that is not a literal or a name is checked only where it is evaluated.
        {.source = "const t = [1]\ncomptime assert(true || t[2 + 3] == 0)\n", .code = ""},
        // Every constant form stays one where it is not evaluated.
        {.source =
             "struct S { n: i8 }\n"
             "const s = S { n: 1 }\n"
             "const a = [s.n]\n"
             "comptime assert(true || a.len == 1 && -(a[0]) == S { n: 2 }.n && i16([a[0], 2][1]) == 2)\n",
         .code = ""},
        {.source = "comptime assert(true || [Option.some(1), .none].len == 2)\n", .code = ""},
        {.source = "comptime assert(false && 1 / 0 == 0)\n", .code = "NX0703"},
        {.source = "fn g() -> bool { return true }\ncomptime assert(false && g())\n",
         .code = "NX0701",
         .line = 2},
        {.source = "fn f(b: bool) {\n    const c = true || b\n}\n", .code = "NX0701", .line = 2},
        {.source = "const n = 0\ncomptime assert(true && 100 / n > 1)\n",
         .code = "NX0702",
         .line = 2},
    });
}

// A default is a constant only where the evaluation reads its field: one that nothing reads closes
// no cycle, whatever it names.
TEST(AnalysisConstants, ADefaultThatIsNotReadIsNoCycle) {
    const auto clean = [](std::span<const std::string_view>) { return std::vector<Reported>{}; };
    expect_in_every_order({"struct S { x: usize = n, y: usize }", "const n: usize = S { y: 1 }.y"},
                          "comptime assert(n == 1)\n", clean);
    expect_in_every_order({"struct S { x: usize = n, y: usize }", "const n = S { y: 1 }.y"},
                          "comptime assert(n == 1)\n", clean);
    expect_in_every_order(
        {"struct S { x: usize = n, y: usize }", "const s = S { y: 2 }", "const n: usize = s.y"},
        "comptime assert(n == 2)\n", clean);
    expect_in_every_order({"struct S { x: usize = n, y: usize }", "const n: usize = S { y: 1 }.y",
                           "struct T { a: [u8; n] }"},
                          "fn f(t: T) {\n    let v: [u8; 1] = t.a\n}\n", clean);
    // The default that is not read needs the type that holds the length that reads the constant.
    expect_in_every_order({"const k: usize = S { y: 3 }.y",
                           "struct S { x: usize = z.len, y: usize }",
                           "const z: [u8; k] = [0, 0, 0]"},
                          "comptime assert(z.len == 3)\n", clean);
    // One that is read is in the cycle.
    expect_in_every_order({"struct S { x: usize = n, y: usize }", "const n: usize = S { y: 1 }.x"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", line_of(lines, "const n"));
                          });
    // Read by the evaluation of a length, through constants: at the constant whose value reads it.
    expect_in_every_order({"struct T { n: usize = S { b: [] }.b.len, m: u8 }",
                           "const k = T { m: 0 }", "const j: usize = k.n",
                           "struct S { b: [u8; j] }"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", line_of(lines, "const j"));
                          });
}

// The operand that && or || skips is typed and is a constant form, but it is not evaluated, so
// naming a constant there closes no cycle. A type that needs itself is one all the same.
TEST(AnalysisConstants, ASkippedOperandIsNoCycle) {
    const auto clean = [](std::span<const std::string_view>) { return std::vector<Reported>{}; };
    const auto first = [](std::span<const std::string_view>) { return one_in_main("NX0701", 1); };
    expect_in_every_order({"const n: bool = true || n"}, "comptime assert(n)\n", clean);
    expect_in_every_order({"const n: bool = false && n"}, "comptime assert(!n)\n", clean);
    expect_in_every_order({"const a: bool = true || b", "const b: bool = false && a"},
                          "comptime assert(a && !b)\n", clean);
    // What decides is a value, not a literal.
    expect_in_every_order({"const c: bool = true", "const n: bool = c || n"},
                          "comptime assert(n)\n", clean);
    // An operand that is evaluated is in the cycle.
    expect_in_every_order({"const n: bool = false || n"}, "comptime assert(n)\n", first);
    expect_in_every_order({"const n: bool = true && n"}, "", first);
    expect_in_every_order({"const a: bool = false || b", "const b: bool = true && a"}, "", first);
    // Two cycles through one constant are reported once.
    expect_in_every_order({"const a: usize = b + c", "const b: usize = a", "const c: usize = a"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", std::min(line_of(lines, "const a"),
                                                                    line_of(lines, "const b")));
                          });
    // The type of a constant with no annotation needs its initializer, skipped or not.
    expect_in_every_order({"const n = true || n"}, "", first);
}

// A length that reads a default which needs, through a constant that it does not evaluate, the
// type that holds the length: they are one cycle of needs, and the length reads the default before
// it is typed. Each time that is typed again, the reader comes after what it read.
TEST(AnalysisConstants, ADefaultThatALengthReadsInItsOwnCycleOfNeedsIsTypedFirst) {
    const auto clean = [](std::span<const std::string_view>) { return std::vector<Reported>{}; };
    expect_in_every_order({"struct T { f: [u8; A { }.v] }",
                           "const m: bool = T { f: [] }.f.len == 0",
                           "struct A { v: usize = B { flag: true || m, n: 0 }.n }",
                           "struct B { flag: bool, n: usize }"},
                          "comptime assert(m)\n", clean);
    expect_in_every_order({"struct T { f: [u8; A { }.v + C { }.v] }",
                           "const m: bool = T { f: [0, 0] }.f.len == 0",
                           "struct A { v: usize = B { flag: true || m, n: 1 }.n }",
                           "struct C { v: usize = B { flag: false && m, n: 1 }.n }",
                           "struct B { flag: bool, n: usize }"},
                          "comptime assert(!m)\n", clean);
    // A default that reads another one, which the length does not read itself.
    expect_in_every_order({"struct T { f: [u8; A { }.v] }",
                           "const m: bool = T { f: [0, 0] }.f.len == 2",
                           "struct A { v: usize = B { flag: true || m, n: C { }.v }.n }",
                           "struct C { v: usize = B { flag: false && m, n: 2 }.n }",
                           "struct B { flag: bool, n: usize }"},
                          "comptime assert(m)\n", clean);
    // A length of a payload, of an alias and of a signature.
    expect_in_every_order({"enum E { c([u8; A { }.v]) }", "type S = [u8; A { }.v]",
                           "const m: bool = W { e: E.c([]), s: [] }.n == 0",
                           "struct A { v: usize = B { flag: true || m, n: 0 }.n }",
                           "struct B { flag: bool, n: usize }"},
                          "struct W { e: E, s: S, n: u8 = 0 }\n"
                          "fn f(s: S, a: [u8; A { }.v]) {}\n"
                          "comptime assert(m)\n",
                          clean);
    // One that is evaluated closes the cycle.
    expect_in_every_order(
        {"struct T { f: [u8; A { }.v] }", "const m: bool = T { f: [] }.f.len == 0",
         "struct A { v: usize = B { flag: m, n: 0 }.n }", "struct B { flag: bool, n: usize }"},
        "", [](std::span<const std::string_view> lines) {
            return one_in_main("NX0701", line_of(lines, "const m"));
        });
}

// A length that is computed leaves a skipped operand as it is: the annotation is typed apart from
// the initializer. A length that needs the value or the type that holds it is a cycle all the same.
TEST(AnalysisConstants, ASkippedOperandUnderAComputedLengthIsNoCycle) {
    const auto clean = [](std::span<const std::string_view>) { return std::vector<Reported>{}; };
    const auto at_a = [](std::span<const std::string_view> lines) {
        return one_in_main("NX0701", line_of(lines, "const a"));
    };
    expect_in_every_order({"const k: usize = 1", "const a: [bool; k] = [true || a[0]]"},
                          "comptime assert(a[0])\n", clean);
    expect_in_every_order({"struct A { v: usize = B { flag: true || m, n: 0 }.n }",
                           "struct B { flag: bool, n: usize }", "const z: [u8; A { }.v] = []",
                           "const m: bool = z.len == 0"},
                          "comptime assert(m)\n", clean);
    expect_in_every_order({"const k: usize = 1", "const a: [bool; k] = [false || a[0]]"}, "", at_a);
    expect_in_every_order({"const a: [u8; a.len] = []"}, "", at_a);
    expect_in_every_order({"struct A { v: usize = a.len }", "const a: [u8; A { }.v] = []"}, "",
                          at_a);
    expect_in_every_order({"struct A { v: usize = a[0] }", "const a: [usize; A { }.v] = [1]"}, "",
                          at_a);
    expect_in_every_order(
        {"struct A { v: usize = b }", "const a: [u8; A { }.v] = []", "const b: usize = a.len"}, "",
        [](std::span<const std::string_view> lines) {
            return one_in_main("NX0701",
                               std::min(line_of(lines, "const a"), line_of(lines, "const b")));
        });
}

// One component of needs can hold two broken groups that would each say the same constant: it is
// said once (R12). Two cycles of two constants are two.
TEST(AnalysisConstants, AConstantOfTwoBrokenGroupsIsReportedOnce) {
    const auto at_a = [](std::span<const std::string_view> lines) {
        return one_in_main("NX0701", line_of(lines, "const a"));
    };
    expect_in_every_order({"struct A { v: usize = a.len }",
                           "const a: [usize; A { }.v] = [T { f: [] }.f.len]",
                           "struct T { f: [u8; a.len] }"},
                          "", at_a);
    expect_in_every_order({"struct A { v: usize = a.len }",
                           "const a: [usize; A { }.v] = [T { f: [] }.f.len]",
                           "struct T { f: [u8; a[0]] }"},
                          "", at_a);
    // A group of lengths and defaults alone borrows a constant that has its own group.
    expect_in_every_order({"const c = c + T { f: [] }.f.len",
                           "struct T { f: [u8; T { f: [] }.f.len + D { }.v] }",
                           "struct D { v: usize = c }"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", line_of(lines, "const c"));
                          });
    // Here the constant is said first, by a group with no length, and the group of lengths that
    // borrows it says nothing more. That one is in a signature, so no body is checked.
    expect_rows({
        {.source = "const c = c + b\n"
                   "const b: usize = S { f: [] }.f.len\n"
                   "struct S { f: [u8; S { f: [] }.f.len + c] }\n"
                   "fn f() {\n    let x: u8 = 256\n}\n",
         .code = "NX0701"},
    });
    expect_in_every_order({"const a: usize = a + b", "const b: usize = b"}, "",
                          [](std::span<const std::string_view>) {
                              return std::vector<Reported>{
                                  {.code = "NX0701", .module = "main", .line = 1},
                                  {.code = "NX0701", .module = "main", .line = 2}};
                          });
}

// A constant index is a literal or the name of a const: a field of the same name is none.
TEST(AnalysisConstants, AFieldIsNoConstantIndex) {
    expect_rows({
        {.source = "struct S {\n"
                   "    i: usize = 5\n"
                   "    fn get(a: [u8; 2]) -> u8 {\n"
                   "        return a[i]\n"
                   "    }\n"
                   "}\n"
                   "const k = S { }.i\n",
         .code = ""},
    });
}

// What syntax does not say is needed, typing does: a leading-dot case in an array whose type
// another element gives reaches the length of its payload.
TEST(AnalysisConstants, ALeadingDotCaseReachesItsLength) {
    struct Form {
        std::string_view element;  // the constant that is inferred from another element
        std::string_view wrong;    // the same with a payload of the wrong length
        std::string_view extra;    // a declaration that it names
        bool spreads{};            // elements of E, which has a payload case and is not Copy
    };

    const std::vector<Form> forms{
        {.element = "const k = [E.zero, .one([0, 0])]",
         .wrong = "const k = [E.zero, .one([0, 0, 0])]",
         .extra = {}},
        {.element = "const k = [.one([0, 0]), E.zero]",
         .wrong = "const k = [.one([0, 0, 0]), E.zero]",
         .extra = {}},
        {.element = "const k = [..z, .one([0, 0])]",
         .wrong = "const k = [..z, .one([0, 0, 0])]",
         .extra = "const z = [E.zero]",
         .spreads = true},
        {.element = "const k = [Option.some(E.zero), .some(.one([0, 0]))]",
         .wrong = "const k = [Option.some(E.zero), .some(.one([0, 0, 0]))]",
         .extra = {}},
    };
    for (const Form& form : forms) {
        std::vector<std::string_view> valid{"struct S { a: [u8; k.len] }",
                                            "enum E { zero, one([u8; n]) }", form.element,
                                            "const n: usize = 2"};
        std::vector<std::string_view> invalid{"enum E { zero, one([u8; n]) }", form.wrong,
                                              "const n: usize = 2", "const bad: u8 = 256"};
        if (!form.extra.empty()) {
            valid.push_back(form.extra);
            invalid.push_back(form.extra);
        }
        expect_in_every_order(valid, "fn f(s: S) {\n    let x: [u8; 2] = s.a\n}\n",
                              [&form](std::span<const std::string_view> lines) {
                                  return form.spreads
                                             ? one_in_main("NX0401", line_of(lines, "const k"))
                                             : std::vector<Reported>{};
                              });
        expect_in_every_order(invalid, "", [&form](std::span<const std::string_view> lines) {
            std::vector<Reported> expected{
                one_in_main("NX0401", line_of(lines, "const k")).front(),
                one_in_main("NX0403", line_of(lines, "const bad")).front()};
            if (form.spreads) {
                expected.push_back(expected.front());
            }
            std::ranges::sort(expected, {}, &Reported::line);
            return expected;
        });
    }
}

// A cycle that only typing sees is reported (R12).
TEST(AnalysisConstants, ACycleThroughALeadingDotCaseIsNX0701) {
    expect_in_every_order({"enum E { zero, one([u8; k.len]) }", "const k = [E.zero, .one([])]",
                           "const bad: u8 = 256"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", line_of(lines, "const k"));
                          });
    // A length that needs the case that holds it.
    expect_in_every_order({"enum E { zero, one([u8; [E.zero, .one([])].len]) }",
                           "enum F { zero, one([u8; [F.zero, .one([])].len]) }"},
                          "", [](std::span<const std::string_view>) {
                              return std::vector<Reported>{
                                  {.code = "NX0701", .module = "main", .line = 1},
                                  {.code = "NX0701", .module = "main", .line = 2}};
                          });
}

// A struct literal that is written through an alias needs the lengths of the alias.
TEST(AnalysisConstants, ALiteralThroughAnAliasReachesItsLength) {
    expect_in_every_order(
        {"struct S { a: [u8; k] }", "struct P<T> { v: usize }", "type A = P<[u8; n]>",
         "const k = A { v: 2 }.v", "const n: usize = 2"},
        "fn f(s: S) {\n    let x: [u8; 2] = s.a\n}\n",
        [](std::span<const std::string_view>) { return std::vector<Reported>{}; });
    expect_in_every_order({"struct P<T> { v: usize }", "type A = P<[u8; k]>",
                           "const k = A { v: 2 }.v", "const bad: u8 = 256"},
                          "", [](std::span<const std::string_view> lines) {
                              return one_in_main("NX0701", line_of(lines, "const k"));
                          });
}

// One missed need after another, each found once the one before it is typed.
TEST(AnalysisConstants, MissedNeedsFollowEachOther) {
    expect_in_every_order(
        {"enum A { z, one([u8; n]) }", "const p = [A.z, .one([0, 0])]",
         "enum B { z, one([u8; p.len]) }", "const q = [B.z, .one([0, 0])]",
         "struct S { a: [u8; q.len] }", "const n: usize = 2"},
        "fn f(s: S) {\n    let x: [u8; 2] = s.a\n}\n",
        [](std::span<const std::string_view>) { return std::vector<Reported>{}; });
}

// Calls, catch and match are no constants, and what is in them is checked the same in every order.
// A length needs the constant, so that it is typed where a length waits for it.
TEST(AnalysisConstants, WhatIsNoConstantIsCheckedTheSameInEveryOrder) {
    const auto expected = [](std::span<const std::string_view> lines) {
        return one_in_main("NX0401", line_of(lines, "const k"));
    };
    for (const std::string_view value :
         {"const k = [pick(E.zero, .one([0, 0, 0]))]",
          "const k = [fail() catch E.zero, .one([0, 0, 0])]",
          "const k = [match F.bad { .bad => E.zero, _ => .one([0, 0, 0]) }]"}) {
        expect_in_every_order(
            {"fn pick<T>(take a: T, take b: T) -> T { return a }", "enum E { zero, one([u8; n]) }",
             value, "const n: usize = 2", "struct S { a: [u8; k.len] }"},
            "enum F { bad }\nfn fail() -> E throws(F) { return E.zero }\n", expected);
    }
}

// The lines of a program whose lengths each show a need that only typing sees, once the one before
// it is typed: a constant reads its own enum's payload, and the next one a field that its length
// waits for. With wrong, the last payload has one element too many.
[[nodiscard]] std::vector<std::string> missed_chain(std::size_t links, bool wrong) {
    std::vector<std::string> lines;
    for (std::size_t at = 1; at < links; ++at) {
        lines.push_back(std::format("struct T{} {{ e: [E{}; d{}.len] }}", at, at + 1, at));
    }
    lines.push_back(std::format("struct Z {{ a: [u8; d{}.len] }}", links));
    lines.emplace_back("const d1 = [E1.z, .one([0, 0])]");
    for (std::size_t at = 1; at < links; ++at) {
        lines.push_back(
            std::format("const d{0} = [T{1} {{ e: [E{0}.z, E{0}.z] }}.e[0], .one([0, {2}0])]",
                        at + 1, at, wrong && at + 1 == links ? "0, " : ""));
    }
    for (std::size_t at = 1; at <= links; ++at) {
        lines.push_back(std::format("enum E{} {{ z, one([u8; two]) }}", at));
    }
    lines.emplace_back("const two: usize = 2");
    return lines;
}

[[nodiscard]] std::string joined(std::span<const std::string> lines) {
    std::string text;
    for (const std::string& line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

// A missed need costs what the item that missed it costs: a long chain of them is checked in time.
TEST(AnalysisConstants, ALongChainOfMissedNeedsIsChecked) {
    EXPECT_EQ(type_errors(joined(missed_chain(1'000, false))), std::vector<Reported>{});
    const std::vector<std::string> wrong = missed_chain(1'000, true);
    const auto last = std::ranges::find_if(
        wrong, [](const std::string& line) { return line.starts_with("const d1000 "); });
    EXPECT_EQ(type_errors(joined(wrong)),
              one_in_main("NX0401", static_cast<std::uint64_t>(last - wrong.begin()) + 1));
}

// The short chain, as written and from the last line to the first.
TEST(AnalysisConstants, MissedNeedsAreFoundInAnyOrder) {
    std::vector<std::string> lines = missed_chain(4, false);
    for (int turn = 0; turn < 2; ++turn) {
        for (std::size_t first = 0; first < lines.size(); ++first) {
            std::ranges::rotate(lines, lines.begin() + 1);
            SCOPED_TRACE(joined(lines));
            ASSERT_EQ(type_errors(joined(lines)), std::vector<Reported>{});
        }
        std::ranges::reverse(lines);
    }
}

// A literal costs what it writes, however many defaults it leaves to be.
TEST(AnalysisConstants, ManyDefaultsThatLiteralsLeaveAreCheap) {
    constexpr std::size_t kLength = 6'000;
    std::string text{"struct S {\n"};
    for (std::size_t at = 0; at < kLength; ++at) {
        std::format_to(std::back_inserter(text), "    f{}: u8 = 0\n", at);
    }
    text += "}\nconst all = [S { }";
    for (std::size_t at = 1; at < kLength; ++at) {
        text += ", S { }";
    }
    text += "]\n";
    for (std::size_t at = 0; at < kLength; ++at) {
        std::format_to(std::back_inserter(text), "const c{} = S {{ f{}: 1 }}\n", at, at);
    }
    text += "comptime assert(all[0].f1 == 0 && c0.f0 == 1 && c0.f1 == 0)\n";
    EXPECT_EQ(type_errors(text), std::vector<Reported>{});
}

// A length or a comptime assert that reads a value that nothing gives a type has no value,
// directly or through constants, lengths and fields: it is not evaluated and not reported again.
// The one report is NX0405 where the value is made.
TEST(AnalysisConstants, WhatReadsAnUnfixedValueIsNotEvaluatedAndReportsNothingMore) {
    const std::vector<std::string_view> sources{
        "fn f() { let a: [u8; b.value] = [1, 2] }",
        "fn f() { let a: [u8; b.value + 1] = [1, 2] }",
        "const c: usize = b.value\nfn f() { let a: [u8; c] = [1, 2] }",
        "const c = b.value\nfn f() { let a: [u8; c] = [1, 2] }",
        "fn f() {\n    const c: usize = b.value\n    let a: [u8; c] = [1, 2]\n}",
        "comptime assert(b.value == 4)",
        "fn f() { comptime assert(b.value == 4) }",
        "fn f(a: [u8; b.value]) {}",
        "const d: [u8; b.value] = [1, 2]\nconst e: usize = d.len\nfn f(a: [u8; e]) {}",
        "fn f() {\n    const a: [u8; b.value] = [1, 2]\n    let c: [u8; a.len] = [1]\n}",
        "struct S { n: usize }\nconst s: S = S { n: b.value }\ncomptime assert(s.n == 4)",
        "struct D { n: usize = b.value }\nconst t: D = D { }\nfn f(x: [u8; t.n], y: [u8; t.n]) {}",
        "const c: usize = b.value",
        "comptime assert(true || b.value == 4)",
    };
    for (const std::string_view source : sources) {
        SCOPED_TRACE(source);
        const analysis_fixture::Typed typed =
            analysis_fixture::type_check({{.path = "main",
                                           .text = std::format("enum Gap<T> {{ g, held(T) }}\n"
                                                               "const b = Gap.g.value\n{}\n",
                                                               source)}});
        EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
                  (std::vector<Reported>{{.code = "NX0405", .module = "main", .line = 2}}));
    }
    // T.size is no member that a constraint gives: NX0301, and the length has no value.
    EXPECT_EQ(type_errors("fn g<T>(x: T) { comptime assert(T.size > 0) }\n"),
              (std::vector<Reported>{{.code = "NX0301", .module = "main", .line = 1}}));
}

// An array whose length is read through a field of a generic struct is of that length, and is
// checked as any array is. Slice 5 left such a length open.
TEST(AnalysisConstants, AnArrayOfALengthThroughAGenericFieldIsCheckedAsAnyArrayIs) {
    constexpr std::string_view kHead{"struct Open<T> { n: T }\n"
                                     "const open: Open<usize> = Open { n: 2 }\n"
                                     "fn view(v: View<u8>) {}\n"
                                     "fn flags(v: View<bool>) {}\n"
                                     "fn same<T>(x: T, y: T) {}\n"
                                     "fn head<T>(take x: [T; 2]) -> T { return x[0] }\n"};
    const auto check = [kHead](std::string_view text, const std::vector<std::string>& codes) {
        SCOPED_TRACE(text);
        std::vector<std::string> found;
        for (const Reported& each : type_errors(std::format("{}{}\n", kHead, text))) {
            found.push_back(each.code);
        }
        EXPECT_EQ(found, codes);
    };

    // Containment.
    check("struct A { a: [A; open.n] }", {"NX0401"});
    check("struct A { a: [[A; 2]; open.n] }", {"NX0401"});
    check("struct A { a: Option<[A; open.n]> }", {"NX0401"});
    check("struct A { x: [B; open.n] }\nstruct B { y: A }", {"NX0401"});
    check("struct A { a: [u8; open.n] }", {});
    // The elements.
    check("const a: [u8; open.n] = [1, 300]", {"NX0403"});
    check("const a: [u8; open.n] = [1, true]", {"NX0401"});
    check("const a: [u8; open.n] = [1]", {"NX0401"});
    check("const a: [[u8; open.n]; 2] = [[1, 2], [3, 300]]", {"NX0403"});
    check("fn f() { let a: [u8; open.n] = [1, true] }", {"NX0401"});
    // Indexing, ranges, spreads and len.
    check("fn f(a: [u8; open.n]) { let x: bool = a[0] }", {"NX0401"});
    check("fn f(a: [[u8; open.n]; 2]) { let x: bool = a[1][0] }", {"NX0401"});
    check("fn f(a: [u8; open.n]) { let x: bool = a.len }", {"NX0401"});
    check("fn f(a: [u8; open.n]) { _ = a[true] }", {"NX0406"});
    check("fn f(a: [u8; open.n]) { let x: View<bool> = a[0..1] }", {"NX0401"});
    check("fn f(a: [u8; open.n]) { for i in 0..a.len { _ = a[i] } }", {});
    check("fn f(a: [u8; open.n]) { let y: [u8; 3] = [..a, true] }", {"NX0401"});
    check("fn f(a: [u8; open.n]) {\n let y: [u8; 3] = [..a, 1]\n let z: [u8; 4] = [..a, ..a]\n}",
          {});
    check("fn f(a: [u8; open.n]) { let y: [u8; 7] = [..a, 1] }", {"NX0401"});
    // Views.
    check("fn f(a: [u8; open.n]) { view(a)\n let v: View<u8> = a\n view(a[1..]) }", {});
    check("fn f(a: [u8; open.n]) { flags(a) }", {"NX0401"});
    // Two lengths that are the same, and two that are not.
    check("fn f(a: [u8; open.n], c: [u8; open.n + 1]) {\n var x = a\n x = [1, 2]\n"
          " let y: [u8; 2] = a\n let z: [u8; open.n] = y\n same(a, y)\n _ = [a, y]\n"
          " let n: u8 = head(a) }",
          {});
    check("fn f(a: [u8; open.n], c: [u8; open.n + 1]) { _ = [a, c] }", {"NX0401"});
    check("fn f(a: [u8; open.n]) { let y: [u8; 3] = a }", {"NX0401"});
    check("fn f(a: [u8; open.n]) { let y: [i8; 2] = a }", {"NX0401"});
    check("fn f(a: [u8; open.n], y: [i8; 2]) { same(a, y) }", {"NX0401"});
    check("fn f(a: [u8; open.n]) { let x: bool = head(a) }", {"NX0401"});
    check("fn head2<T>(x: [T; open.n], y: T) {}\nfn f(a: [u8; 2]) { head2(a, true) }", {"NX0401"});
    check("fn head2<T>(x: [T; open.n], y: T) {}\nfn f(a: [u8; 2]) { head2(a, 1) }", {});
    // In constants, len and what counts from the end are evaluated, and so is a bound.
    check(
        "const c: [u8; open.n] = [1, 2]\ncomptime assert(c.len == 2)\ncomptime assert(c[^1] == 2)",
        {});
    check("const c: [u8; open.n] = [1, 2]\ncomptime assert(c.len == 9)", {"NX0703"});
    check("const c: [u8; open.n] = [1, 2]\ncomptime assert(c[^1] == 9)", {"NX0703"});
    check("const c: [u8; open.n] = [1, 2]\ncomptime assert(c[1] == 9)", {"NX0703"});
    check("const c: [[u8; open.n]; 1] = [[1, 2]]\ncomptime assert(c[0].len == 9)", {"NX0703"});
    check("struct S { list: [u8; open.n] }\nconst s: S = S { list: [1, 2] }\n"
          "comptime assert(s.list.len == 9)",
          {"NX0703"});
}

// The initializers on the way to a value are each checked for their form, and what is wrong in a
// constant is said once, where it is first needed: what reads that constant says nothing more.
TEST(AnalysisConstants, AFormOnTheWayToAValueIsSaidOnceForEachConstant) {
    constexpr std::string_view kHead{"struct Box<T> { value: T }\n"
                                     "const b: Box<usize> = Box { value: 3 }\n"
                                     "fn helper() -> usize { return 1 }\n"
                                     "struct D2 { m: usize = b.value + helper() }\n"};
    EXPECT_EQ(type_errors(std::format("{}struct D1 {{ n: usize = D2 {{ }}.m + helper() }}\n"
                                      "const x = D1 {{ }}.n\n",
                                      kHead)),
              one_in_main("NX0701", 6));
    EXPECT_EQ(type_errors(std::format("{}struct D1 {{ n: usize = y + helper() }}\n"
                                      "const y: usize = D2 {{ }}.m + helper()\n"
                                      "const x = D1 {{ }}.n\n",
                                      kHead)),
              one_in_main("NX0701", 6));
    // This input once read `const b = Gap.g.value`, a value that has no type, which was not
    // evaluated, so D1 and y were each reported (lines 6 and 7). With a known b the
    // evaluation reaches y first, where it is said once; D1 reads that constant and says nothing
    // more. Two constants that are wrong on their own are one report each.
    EXPECT_EQ(type_errors(std::format("{}const y: usize = D2 {{ }}.m + helper()\n"
                                      "const x = y\n"
                                      "const z: usize = helper()\n",
                                      kHead)),
              (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = 5},
                                     {.code = "NX0701", .module = "main", .line = 7}}));
}

// What is no constant form is none whatever its type, and the type says nothing about it. The forms
// that are permitted give no diagnostic.
TEST(AnalysisConstants, AFormThatIsNoConstantIsOneWhateverItsType) {
    constexpr std::string_view kOpen{"struct Box<T> { value: T }\n"
                                     "const b: Box<usize> = Box { value: 3 }\n"
                                     "enum C<T> { one(T), none }\n"
                                     "struct S { n: usize }\n"
                                     "fn id<T>(take x: T) -> T { return x }\n"
                                     "fn helper() -> usize { return 1 }\n"};
    const auto check = [kOpen](std::string_view text, const std::vector<std::string>& codes) {
        SCOPED_TRACE(text);
        std::vector<std::string> found;
        for (const Reported& each : type_errors(std::format("{}{}\n", kOpen, text))) {
            found.push_back(each.code);
        }
        EXPECT_EQ(found, codes);
    };
    for (const std::string_view text : {
             "const n = id(b.value)",
             "const n: usize = id(b.value)",
             "const n = [id(b.value)]",
             "const n = S { n: id(b.value) }",
             "const n = Option.some(id(b.value))",
             "const n = C.one(id(b.value))",
             "const n = b.value + helper()",
             "const n = helper() + b.value",
             "const n: usize = usize(b.value) + helper()",
             "const o = b.value\nconst n = o + helper()",
             "const n = id(b.value)\nconst m = n + 1\nfn f(a: [u8; m]) {}",
             "const n: bool = true || id(b.value) == 1",
             "comptime assert(id(b.value) == 1)",
             "comptime assert(b.value == helper())",
             "fn f(a: [u8; id(b.value)]) {}",
             "fn f() { const n = id(b.value) }",
             "struct D { n: usize = id(b.value) }\nconst d: D = D { }\nconst m = d.n",
             "struct D { n: usize = b.value + helper() }\nconst d: D = D { }\nconst m = d.n",
         }) {
        check(text, {"NX0701"});
    }
    check("fn f<T>(x: T) { const n = T.new() }", {"NX0301"});
    for (const std::string_view text : {
             "const n = b.value",
             "const n = (b.value) + 1",
             "const n = usize(b.value)",
             "const n = !(b.value == 1)",
             "const n = [b.value, 1]",
             "const n = S { n: b.value }",
             "const n = Option.some(b.value)",
             "const n: Option<usize> = .some(b.value)",
             "const n = C.one(b.value)",
             "const n: C<usize> = .one(b.value)",
             "const n: C<Option<u8>> = .one(Option.some(1))",
             "const n = b.value\nconst m = n + 1\nfn f(a: [u8; m]) {}",
             "const a = [b.value]\nconst n = a[0] + a.len",
             "struct D { n: usize = id(b.value) }\nconst d: D = D { n: 1 }\nconst m = d.n",
         }) {
        check(text, {});
    }
    // A field of an instance has its type, so what is wrong with that type is said.
    check("const n = b.value.method()", {"NX0301"});
    check("const n = u8(b.value)", {"NX0403"});
}

// What typing finds wrong in a length is said once, by it: the length is not said again when it is
// evaluated.
TEST(AnalysisConstants, AMistakeInALengthIsSaidOnce) {
    constexpr std::string_view kArray{"const a: [usize; 1] = [1]\n"};
    for (const std::string_view length :
         {"a[1]", "(a[1])", "a.len + a[1]", "[a[1]].len", "(a[1] - 1) * 2"}) {
        for (const std::string_view use :
             {"fn f(x: [u8; {}]) {{}}", "struct S {{ x: [u8; {}] }}", "type T = [u8; {}]",
              "const c: [u8; {}] = [1]", "fn f() {{ let x: [u8; {}] = [1] }}",
              "fn f() {{ let x: Option<[u8; {}]> = .none }}",
              "fn f() {{ const x: [u8; {}] = [1] }}"}) {
            const std::string text =
                std::format("{}{}\n", kArray, std::vformat(use, std::make_format_args(length)));
            SCOPED_TRACE(text);
            EXPECT_EQ(type_errors(text), one_in_main("NX0406", 2));
        }
    }
    // Two indexes are two mistakes, and each is said once.
    EXPECT_EQ(type_errors(std::format("{}fn f(x: [u8; a[1] + a[2]]) {{}}\n", kArray)).size(), 2);
    EXPECT_EQ(
        type_errors(std::format("{}fn f() {{ let x: [u8; a[1] + a[2]] = [1] }}\n", kArray)).size(),
        2);
    expect_rows({
        {.source = "const a: [usize; 1] = [1]\nfn f(x: [u8; a[true]]) {}\n",
         .code = "NX0406",
         .line = 2},
        {.source = "fn f(x: [u8; .z]) {}\n", .code = "NX0405"},
        {.source = "fn f(x: [u8; 1 == 1]) {}\n", .code = "NX0401"},
        {.source = "fn f() { let x: [u8; .z] = [1] }\n", .code = "NX0405"},
        {.source = "fn f() { let x: [u8; 1 == 1] = [1] }\n", .code = "NX0401"},
        // A comptime assert that typing refuses is not evaluated.
        {.source = "const a: [usize; 1] = [1]\ncomptime assert(a[1] == 0)\n",
         .code = "NX0406",
         .line = 2},
    });
}

// Each constant is evaluated once, in the order of what it needs, without recursion.
TEST(AnalysisConstants, LongChainsOfConstantsAreEvaluated) {
    constexpr std::size_t kLength = 100'000;
    std::string text{std::format("comptime assert(c0 == {})\n", kLength)};
    for (std::size_t at = 0; at + 1 < kLength; ++at) {
        std::format_to(std::back_inserter(text), "const c{} = c{} + 1\n", at, at + 1);
    }
    std::format_to(std::back_inserter(text), "const c{} = 1\n", kLength - 1);
    EXPECT_EQ(type_errors(text), std::vector<Reported>{});
}

TEST(AnalysisConstants, ALongChainThroughLengthsIsEvaluated) {
    constexpr std::size_t kLength = 20'000;
    std::string text{std::format("fn f(a: [u8; c{}.len]) {{ let b: [u8; 1] = a }}\n", kLength - 1)};
    text += "const c0: [u8; 1] = [0]\n";
    for (std::size_t at = 1; at < kLength; ++at) {
        std::format_to(std::back_inserter(text), "const c{}: [u8; c{}.len] = c{}\n", at, at - 1,
                       at - 1);
    }
    EXPECT_EQ(type_errors(text), std::vector<Reported>{});
}

TEST(AnalysisConstants, ALongConstantExpressionIsEvaluated) {
    constexpr std::size_t kLength = 100'000;
    std::string text{"const a: u64 = 0"};
    for (std::size_t at = 0; at < kLength; ++at) {
        text += " + 1";
    }
    std::format_to(std::back_inserter(text), "\ncomptime assert(a == {})\n", kLength);
    EXPECT_EQ(type_errors(text), std::vector<Reported>{});
}

// D3: the limit on an integer holds for one that - negates, at the literal in either case.
TEST(AnalysisConstants, ANegatedIntegerPastTheLimitIsReported) {
    const std::string most = std::format("0x{}", std::string(1'024, 'F'));
    const std::string over = std::format("0x1{}", std::string(1'024, '0'));
    for (const std::string_view form :
         {"{0}", "-{0}", "-({0})", "-((({0})))", "(-({0}))", "-(-{0})", "1 - -{0} + 1"}) {
        SCOPED_TRACE(form);
        const auto source = [form](const std::string& literal) {
            const std::string value = std::vformat(form, std::make_format_args(literal));
            return std::format("const n = {}\n", value);
        };
        EXPECT_EQ(type_errors(source(over)), one_in_main("NX0702", 1));
        // Past the limit only by what the form adds.
        const std::vector<Reported> expected =
            form.starts_with('1') ? one_in_main("NX0702", 1) : std::vector<Reported>{};
        EXPECT_EQ(type_errors(source(most)), expected);
    }
    // In a length and in a condition, and where the type is written.
    EXPECT_EQ(type_errors(std::format("comptime assert(-{} < 0)\n", over)),
              one_in_main("NX0702", 1));
    EXPECT_EQ(type_errors(std::format("const n: i64 = -{}\n", over)).size(), 1U);
}

// Reference, Float literals: a value is rounded to the nearest of its type, ties to even, and a
// literal that rounds to infinity is NX0403.
TEST(AnalysisConstants, AFloatIsRoundedToItsType) {
    expect_rows({
        // No float type has these, so the literal is rejected where it has no type of its own.
        {.source = "const x = 1e999\n", .code = "NX0403"},
        {.source = "const x = -1e999\n", .code = "NX0403"},
        {.source = "const x = 2.0 * (1e999)\n", .code = "NX0403"},
        {.source = "const x = 1e999\nconst n: f64 = x\ncomptime assert(n == 0.0)\n",
         .code = "NX0403"},
        {.source = "const x = [1e309]\n", .code = "NX0403"},
        {.source = "const x = 1.7976931348623157e308\nconst y: f64 = x\n", .code = ""},
        {.source = "const x = 1e-999\nconst y: f64 = x\ncomptime assert(y == 0.0)\n", .code = ""},
        // What rounds to the greatest f32 is it, named or written.
        {.source = "const n = 3.4028235e38\nconst x: f32 = n\nconst y: f32 = 3.4028235e38\n"
                   "comptime assert(x == y)\n",
         .code = ""},
        {.source = "const n = -3.4028235e38\nconst x: f32 = n\nconst y: f32 = -3.4028235e38\n"
                   "comptime assert(x == y)\n",
         .code = ""},
        {.source = "const n = 3.4028235e38\nconst x: f32 = -n\n", .code = ""},
        {.source = "const x: f32 = 3.4028234663852886e38\n"
                   "comptime assert(x + 1.0e30 == x)\n",
         .code = ""},
        {.source = "const x: f32 = 3.4028234663852886e38\n"
                   "comptime assert(-x - 1.0e30 == -x)\n",
         .code = ""},
        // Past half of the next step it is infinite: in arithmetic, and in a named constant.
        {.source = "const x: f32 = 3.4028234663852886e38\n"
                   "comptime assert(x + 1.1e31 == x)\n",
         .code = "NX0703",
         .line = 2},
        {.source = "const n = 3.4028235677973366e38\nconst x: f32 = n\n",
         .code = "NX0403",
         .line = 2},
        {.source = "const x: f32 = 3.4028235677973367e38\n", .code = "NX0403"},
        {.source = "const x: f32 = 340282356779733661637539395458142568448.0\n", .code = "NX0403"},
        // A tie goes to the even value: 2^24 + 1 in f32.
        {.source = "const n = 16777217.0\nconst x: f32 = n\ncomptime assert(x == 16777216.0)\n",
         .code = ""},
    });
}

// The memos of the search over needs are hashed by this key. Two runs of the defaults of one struct
// differ in their place alone, and no report shows where they are taken for one.
TEST(AnalysisConstants, NodesThatDifferInOneFieldHaveKeysOfTheirOwn) {
    using nex::analysis::detail::need_key;
    using nex::analysis::detail::NeedKind;
    using nex::analysis::detail::NeedNode;
    const NeedNode node{.kind = NeedKind::default_range, .id = 7, .at = 1};
    EXPECT_EQ(need_key(node), need_key(node));
    EXPECT_NE(need_key(node), need_key({.kind = NeedKind::unit_group, .id = 7, .at = 1}));
    EXPECT_NE(need_key(node), need_key({.kind = NeedKind::default_range, .id = 8, .at = 1}));
    EXPECT_NE(need_key(node), need_key({.kind = NeedKind::default_range, .id = 7, .at = 2}));
}

}  // namespace
