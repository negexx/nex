// The `drop` block of a struct (ADR 0057): its names, its body typed as an `edit fn` with no
// parameters, no result and no throws, and what the lowering makes of it.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "lower_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;
using names_fixture::resolved;
using names_fixture::use_of;
using nex::names::SymbolKind;

// The codes of the type diagnostics of a block that holds the statement. One that is not at the
// statement is a failure.
[[nodiscard]] std::vector<std::string> codes_in_block(std::string_view statement) {
    std::vector<std::string> codes;
    for (const Reported& found :
         type_errors(std::format("enum E {{ bad }}\n"
                                 "fn fails() -> u8 throws(E) {{ return 1 }}\n"
                                 "struct S {{\n"
                                 "    count: u8,\n"
                                 "    drop {{\n"
                                 "        {}\n"
                                 "    }}\n"
                                 "}}\n",
                                 statement))) {
        EXPECT_EQ(found.line, 6U) << statement;
        codes.push_back(found.code);
    }
    return codes;
}

TEST(DeclarationDropBlock, ItsNamesAreThoseOfAnEditMethod) {
    const Checked checked = check_one("struct S {\n"
                                      "    count: u32\n"
                                      "    drop {\n"
                                      "        let old = count\n"
                                      "        self.reset(old)\n"
                                      "    }\n"
                                      "    edit fn reset(n: u32) { }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "count", 1)).kind, SymbolKind::field);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "self")).kind, SymbolKind::self_value);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "reset")).kind, SymbolKind::method);
}

TEST(DeclarationDropBlock, AnUnknownNameInItIsReported) {
    EXPECT_EQ(reported(check_one("struct S {\n    drop {\n        gone()\n    }\n}\n")),
              (std::vector<Reported>{{.code = "NX0301", .module = "main", .line = 3}}));
}

TEST(DeclarationDropBlock, ASecondOneIsADuplicateWithANoteAtTheFirst) {
    const Checked checked = check_one("struct S {\n"
                                      "    drop { }\n"
                                      "    drop { }\n"
                                      "    drop { }\n"
                                      "}\n"
                                      "struct Other { drop { } }\n");
    EXPECT_EQ(reported(checked),
              (std::vector<Reported>{{.code = "NX0303", .module = "main", .line = 3},
                                     {.code = "NX0303", .module = "main", .line = 4}}));
    for (const nex::Diagnostic& found : checked.resolution.diagnostics) {
        ASSERT_EQ(found.related.size(), 1U);
        const nex::Span first = found.related.front().span;
        EXPECT_EQ(checked.map.locate(first.file, first.begin).value_or(nex::LineColumn{}).line, 2U);
        EXPECT_EQ(first.end - first.begin, 4U);  // the word
    }
}

// The block declares no name: there is nothing to call, and a field or a method may be `drop`.
TEST(DeclarationDropBlock, ItHasNoName) {
    EXPECT_EQ(reported(check_one("struct S { drop: bool, drop { drop = false } }\n")),
              std::vector<Reported>{});
    EXPECT_EQ(reported(check_one("struct S { fn drop() { }, drop { self.drop() } }\n")),
              std::vector<Reported>{});
    EXPECT_EQ(reported(check_one("struct S { drop { } }\nfn f(edit s: S) { s.drop() }\n")),
              (std::vector<Reported>{{.code = "NX0301", .module = "main", .line = 2}}));
}

TEST(DeclarationDropBlock, WhatAnEditMethodMayDoIsTyped) {
    EXPECT_EQ(type_errors("struct Guard {\n"
                          "    log: Vec<u8>\n"
                          "    active: bool\n"
                          "    fn is_active() -> bool { return active }\n"
                          "    drop {\n"
                          "        if self.is_active() {\n"
                          "            log.push(1) catch { }\n"
                          "            active = false\n"
                          "            return\n"
                          "        }\n"
                          "        let was: bool = self.active\n"
                          "        _ = replace(edit active, was)\n"
                          "    }\n"
                          "}\n"),
              std::vector<Reported>{});
}

// Rows 7 and 8 of ADR 0057, and two rules that hold in every body.
TEST(DeclarationDropBlock, ItsExitsAreThoseOfAFunctionWithNoResultAndNoThrows) {
    struct Row {
        std::string_view statement;
        std::vector<std::string> codes;
    };

    for (const Row& row : {
             Row{.statement = "return", .codes = {}},
             Row{.statement = "return 1", .codes = {"NX0504"}},
             Row{.statement = "throw .bad", .codes = {"NX0503"}},
             Row{.statement = "count = fails()?", .codes = {"NX0502"}},
             Row{.statement = "count = fails() catch 0", .codes = {}},
             Row{.statement = "fails()", .codes = {"NX0501"}},
             Row{.statement = "let r = fails()", .codes = {"NX0501"}},
             Row{.statement = "count = true", .codes = {"NX0401"}},
         }) {
        EXPECT_EQ(codes_in_block(row.statement), row.codes) << row.statement;
    }
}

TEST(DeclarationDropBlock, TheParametersOfItsStructAreTypesInIt) {
    EXPECT_EQ(type_errors("struct Box<T: Copy> {\n"
                          "    v: T\n"
                          "    drop {\n"
                          "        let old: T = v\n"
                          "        v = old\n"
                          "        v = 1\n"
                          "    }\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 6}}));
}

// Row 15: none of its fields makes it Copy.
TEST(DeclarationDropBlock, AStructWithOneIsNeverCopy) {
    EXPECT_EQ(type_errors("struct Guard { n: u8, drop { } }\n"
                          "struct Empty { drop { } }\n"
                          "fn twice<T: Copy>(t: T) { }\n"
                          "fn a(take g: Guard) { twice(g) }\n"
                          "fn b(take e: Empty) { twice(e) }\n"
                          "fn c(take o: Option<Guard>) { twice(o) }\n"
                          "fn d(g: [Guard; 1]) -> [Guard; 1] { return [..g] }\n"),
              (std::vector<Reported>{{.code = "NX0601", .module = "main", .line = 4},
                                     {.code = "NX0601", .module = "main", .line = 5},
                                     {.code = "NX0601", .module = "main", .line = 6},
                                     {.code = "NX0401", .module = "main", .line = 7}}));
}

// What the block drops of a type parameter is a condition on it, as in a method (S9).
TEST(DeclarationDropBlock, AValueOfATypeParameterThatItDropsMayBeNoResult) {
    EXPECT_EQ(type_errors("enum E { bad }\n"
                          "fn same<T>(take t: T) -> T { return t }\n"
                          "struct Box<T> {\n"
                          "    v: Option<T>\n"
                          "    drop {\n"
                          "        match take replace(edit v, .none) {\n"
                          "            .some(old) => {\n"
                          "                let kept = same(old)\n"
                          "            }\n"
                          "            .none => { }\n"
                          "        }\n"
                          "    }\n"
                          "}\n"
                          "fn good(b: Box<u8>) { }\n"
                          "fn bad(b: Box<Result<u8, E>>) { }\n"),
              (std::vector<Reported>{{.code = "NX0501", .module = "main", .line = 15}}));
}

// A use in the block of a generic struct is reached with each instance of the struct, and one in
// the block of another struct at once.
TEST(DeclarationDropBlock, TheInstancesThatItReachesAreListed) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn twice<T: Copy>(a: T) -> T { return a }\n"
                                             "struct Box<T: Copy> {\n"
                                             "    v: T\n"
                                             "    drop { v = twice(v) }\n"
                                             "}\n"
                                             "struct Unused<T: Copy> {\n"
                                             "    v: T\n"
                                             "    drop { _ = twice(true) }\n"
                                             "}\n"
                                             "struct Plain {\n"
                                             "    n: u16\n"
                                             "    drop { n = twice(n) }\n"
                                             "}\n"
                                             "fn f(b: Box<u8>) { }\n"}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(nex::analysis::render_instances(typed.analysis, typed.checked.resolution),
              "fn main.twice<u16>\nfn main.twice<u8>\ntype main.Box<u8>\n");
}

// ----- Constants (ADR 0057, rows 32 to 35) -----

// A block runs at the end of a value, which a constant does not have. So nothing that is evaluated
// while the program is checked makes a struct that has one.
TEST(DeclarationDropBlock, AConstantBuildsNoStructWithOne) {
    constexpr std::string_view kGuard{"struct Guard { n: u8 = 1, drop { } }\n"
                                      "fn made() -> Guard { return Guard { n: 2 } }\n"
                                      "fn maybe() -> Option<Guard> { return .none }\n"
                                      "fn seven() -> u8 { return 7 }\n"};

    struct Row {
        std::string_view rest;  // from line 5 on, and the last line has the report
        std::uint64_t line{};   // none where there is none
    };

    for (const auto& [rest, line] : {
             Row{.rest = "const n: u8 = Guard { n: 1 }.n\n", .line = 5},
             Row{.rest = "const n: u8 = Guard { }.n\n", .line = 5},
             Row{.rest = "const g: Guard = Guard { n: 1 }\n", .line = 5},
             Row{.rest = "const g = Guard { n: 1 }\n", .line = 5},
             Row{.rest = "const a: [u8; usize(Guard { n: 1 }.n)] = [1]\n", .line = 5},
             Row{.rest = "const a: [Guard; 1] = [Guard { n: 1 }]\n", .line = 5},
             Row{.rest = "const a: Option<Guard> = .some(Guard { n: 1 })\n", .line = 5},
             Row{.rest = "struct Sized { bytes: [u8; usize(Guard { n: 1 }.n)] }\n", .line = 5},
             Row{.rest = "fn f(a: [u8; usize(Guard { n: 1 }.n)]) { }\n", .line = 5},
             Row{.rest = "fn f() { let a: [u8; usize(Guard { n: 1 }.n)] = [1] }\n", .line = 5},
             Row{.rest = "fn f() { const n: u8 = Guard { n: 1 }.n }\n", .line = 5},
             Row{.rest = "fn f<T>(t: T) { const n: u8 = Guard { n: 1 }.n }\n", .line = 5},
             Row{.rest = "comptime assert(Guard { n: 1 }.n == 1)\n", .line = 5},
             // The side that is not evaluated is a constant form too.
             Row{.rest = "const b: bool = false && Guard { n: 1 }.n == 1\n", .line = 5},
             // In a struct that holds one, by a field that is given or by a default, read or not.
             Row{.rest = "struct Holder { g: Guard, m: u8 }\n"
                         "const m: u8 = Holder { g: Guard { n: 1 }, m: 2 }.m\n",
                 .line = 6},
             Row{.rest = "struct Holder { g: Guard = Guard { n: 1 }, m: u8 }\n"
                         "const m: u8 = Holder { m: 2 }.m\n",
                 .line = 6},
             Row{.rest = "struct Holder { g: Guard = Guard { n: 1 } }\n"
                         "const n: u8 = Holder { }.g.n\n",
                 .line = 6},
             Row{.rest = "struct Holder { g: Guard = Guard { n: 1 } }\n"
                         "struct Outer { h: Holder = Holder { }, m: u8 = 1 }\n"
                         "const o: Outer = Outer { }\n",
                 .line = 7},
             Row{.rest = "struct Reader { n: u8 = Guard { n: 1 }.n }\n"
                         "const r: Reader = Reader { }\n",
                 .line = 6},
             // What a function makes is not evaluated, and its type says that it may hold one.
             Row{.rest = "struct Holder { g: Guard = made(), m: u8 }\n"
                         "const m: u8 = Holder { m: 2 }.m\n",
                 .line = 6},
             Row{.rest = "struct Holder { g: Option<Guard> = maybe(), m: u8 }\n"
                         "const h: Holder = Holder { m: 2 }\n",
                 .line = 6},
             // Instances.
             Row{.rest = "struct Box<T> { v: T, drop { } }\n"
                         "const b: Box<u8> = Box { v: 1 }\n",
                 .line = 6},
             Row{.rest = "struct Plain<T> { v: T, m: u8 }\n"
                         "const m: u8 = Plain { v: Guard { n: 1 }, m: 2 }.m\n",
                 .line = 6},
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Plain<T> { v: Option<T> = none(), m: u8 }\n"
                         "const p: Plain<Guard> = Plain { m: 2 }\n",
                 .line = 7},
             // What makes none.
             Row{.rest = "const g: Option<Guard> = .none\n"},
             Row{.rest = "const g: [Guard; 0] = []\n"},
             Row{.rest = "struct Holder { g: Option<Guard> = .none, m: u8 = seven() }\n"
                         "const h: Holder = Holder { }\n"},
             Row{.rest = "struct Holder { g: Guard = Guard { n: 1 }, m: u8 }\n"
                         "fn f() -> u8 { return Holder { m: 2 }.m }\n"},
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Plain<T> { v: Option<T> = none(), m: u8 }\n"
                         "const p: Plain<u8> = Plain { m: 2 }\n"},
             // A type argument counts for its own parameter, and through each default on the way.
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Pair<A, B> { a: Option<A> = none(), b: Option<B>, m: u8 = 1 }\n"
                         "const p: Pair<u8, Guard> = Pair { b: .none }\n"},
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Pair<A, B> { a: Option<A> = none(), b: Option<B>, m: u8 = 1 }\n"
                         "const p: Pair<Guard, u8> = Pair { b: .none }\n",
                 .line = 7},
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Pair<A, B> { a: Option<A> = none(), b: Option<B> = .none }\n"
                         "struct Swap<A, B> { p: Pair<B, A> = Pair { } }\n"
                         "const p: Swap<Guard, u8> = Swap { }\n"},
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Pair<A, B> { a: Option<A> = none(), b: Option<B> = .none }\n"
                         "struct Swap<A, B> { p: Pair<B, A> = Pair { } }\n"
                         "const p: Swap<u8, Guard> = Swap { }\n",
                 .line = 8},
             // The inner literal is of another instance than the one around it.
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Plain<T> { v: Option<T> = none(), m: u8 = 1 }\n"
                         "struct Outer<T> { t: Option<T>, p: Plain<u8> = Plain { } }\n"
                         "const o: Outer<Guard> = Outer { t: .none }\n"
                         "const p: Plain<Plain<u8>> = Plain { v: .some(Plain { }) }\n"
                         "const q: Plain<Option<Guard>> = Plain { v: .none }\n"},
             Row{.rest = "fn none<T>() -> Option<T> { return .none }\n"
                         "struct Plain<T> { v: Option<T> = none(), m: u8 = Via { }.p.m }\n"
                         "struct Via { p: Plain<u8> = Plain { m: 1 } }\n"
                         "const p: Plain<Guard> = Plain { v: .none }\n"},
             // Only what a type holds counts, in a Vec too, and not a parameter that it has no use
             // for.
             Row{.rest = "struct Tag<T> { id: u8 }\n"
                         "fn tag() -> Tag<Guard> { return Tag { id: 1 } }\n"
                         "struct Holder { t: Tag<Guard> = tag(), m: u8 }\n"
                         "const m: u8 = Holder { m: 2 }.m\n"},
             Row{.rest = "struct Bag<T> { all: Vec<T> }\n"
                         "struct Deep<T> { bag: Option<Bag<T>> }\n"
                         "fn deep() -> Deep<Guard> { return Deep { bag: .none } }\n"
                         "struct Holder { t: Deep<Guard> = deep(), m: u8 }\n"
                         "const m: u8 = Holder { m: 2 }.m\n",
                 .line = 9},
             Row{.rest = "struct Tree<T> { item: T, below: Vec<Tree<T>> }\n"
                         "enum Kind<T> { tree(Tree<T>), none }\n"
                         "fn kind() -> Kind<Guard> { return .none }\n"
                         "struct Holder { t: Kind<Guard> = kind(), m: u8 }\n"
                         "const m: u8 = Holder { m: 2 }.m\n",
                 .line = 9},
         }) {
        const auto expected =
            line == 0 ? std::vector<Reported>{}
                      : std::vector<Reported>{{.code = "NX0701", .module = "main", .line = line}};
        EXPECT_EQ(type_errors(std::format("{}{}", kGuard, rest)), expected) << rest;
    }
}

// Each default is searched once for each type parameter, however many ways lead to it: these have
// 2^24 ways.
TEST(DeclarationDropBlock, ADefaultThatManyWaysLeadToIsSearchedOnce) {
    constexpr int kLevels = 24;
    std::string text{"struct Guard { drop { } }\nfn none<T>() -> Option<T> { return .none }\n"};
    for (int k = 0; k < kLevels; ++k) {
        text +=
            std::format("struct N{0}<T> {{ a: L{0}<T> = L{0} {{ }}, b: R{0}<T> = R{0} {{ }} }}\n"
                        "struct L{0}<T> {{ n: N{1}<T> = N{1} {{ }} }}\n"
                        "struct R{0}<T> {{ n: N{1}<T> = N{1} {{ }} }}\n",
                        k, k + 1);
    }
    text += std::format("struct N{}<T> {{ o: Option<T> = none() }}\n"
                        "const a: N0<u8> = N0 {{ }}\n"
                        "const b: N0<Guard> = N0 {{ }}\n",
                        kLevels);
    EXPECT_EQ(
        type_errors(text),
        (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = (3 * kLevels) + 5}}));
}

// The report is at the literal that makes it, and names the struct with the block.
TEST(DeclarationDropBlock, AConstantThatBuildsOneSaysWhichStruct) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Guard { n: u8, drop { } }\n"
                                             "struct Holder { g: Guard = Guard { n: 1 }, m: u8 }\n"
                                             "const n: u8 = 1 + Guard { n: 1 }.n\n"
                                             "const m: u8 = 1 + Holder { m: 2 }.m\n"}});
    std::vector<std::string> said;
    for (const nex::Diagnostic& one : typed.analysis.diagnostics) {
        const nex::Span at = std::get<nex::Span>(one.primary);
        said.push_back(std::format("{}: {}",
                                   typed.checked.map.text(at.file)
                                       .value_or(std::string_view{})
                                       .substr(at.begin, at.end - at.begin),
                                   one.message));
    }
    EXPECT_EQ(said, (std::vector<std::string>{
                        "Guard { n: 1 }: a constant cannot build `Guard`, which has a `drop` block",
                        "Holder { m: 2 }: a constant cannot build `Guard`, which has a `drop` "
                        "block: the default of a field does"}));
}

// A value that is no constant anyway is reported once.
TEST(DeclarationDropBlock, WhatIsNoConstantIsReportedOnce) {
    EXPECT_EQ(type_errors("struct Guard { n: u8, drop { } }\n"
                          "fn read(g: Guard) -> u8 { return g.n }\n"
                          "struct Holder { n: u8 = read(Guard { n: 1 }) }\n"
                          "const a: u8 = read(Guard { n: 1 })\n"
                          "const b: u8 = Holder { }.n\n"),
              (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = 4},
                                     {.code = "NX0701", .module = "main", .line = 5}}));
}

// ----- Lowering -----

// What nex build reports of the program, which passes the check.
[[nodiscard]] std::vector<std::string> built(std::string_view program) {
    return lower_fixture::reports(
        lower_fixture::made_one(std::string{program}, {.for_build = true}));
}

// nex build takes the struct and all that holds one.
TEST(DeclarationDropBlock, AStructWithOneIsLowered) {
    EXPECT_EQ(built("struct Guard {\n    n: u8\n    drop { n = 0 }\n}\n"
                    "struct Holder { guard: Guard }\n"
                    "enum Case { one(Holder), none }\n"
                    "fn f(take c: Case, g: [Guard; 2], v: View<Guard>, o: Option<Guard>) { }\n"),
              std::vector<std::string>{});
}

TEST(DeclarationDropBlock, TheBlockOfAGenericStructIsNotLowered) {
    const std::vector<std::string> found = built("struct Box<T> {\n    v: T\n    drop { }\n}\n"
                                                 "fn f(b: Box<u8>) { }\n");
    ASSERT_EQ(found.size(), 2U);
    EXPECT_TRUE(found[0].starts_with("NX1001 'drop': the `drop` block of a generic struct is not "
                                     "lowered yet: "))
        << found[0];
    EXPECT_TRUE(found[1].contains("a value of type Box<u8> is not")) << found[1];
}

}  // namespace
