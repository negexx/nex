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

#include <algorithm>
#include <array>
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

// ----- Lowering (until the IR has a drop function, task 6.3) -----

// What nex build reports of the program, which passes the check.
[[nodiscard]] std::vector<std::string> built(std::string_view program) {
    return lower_fixture::reports(
        lower_fixture::made_one(std::string{program}, {.for_build = true}));
}

// No code would run the block, so its struct has no IR, and neither has what holds one.
TEST(DeclarationDropBlock, AStructWithOneIsNotLowered) {
    constexpr std::string_view kGuard{"struct Guard {\n    n: u8\n    drop { n = 0 }\n}\n"};
    constexpr std::string_view kBlock{"NX1001 'drop': a value of type Guard is not lowered yet: "};
    EXPECT_EQ(built(kGuard).size(), 1U);
    EXPECT_TRUE(built(kGuard).front().starts_with(kBlock)) << built(kGuard).front();

    struct Row {
        std::string_view rest;
        std::string_view type;
    };

    for (const auto& [rest, type] : {
             Row{.rest = "fn f(g: Guard) { }\n", .type = "Guard"},
             Row{.rest = "fn f() -> Guard => Guard { n: 1 }\n", .type = "Guard"},
             Row{.rest = "struct Holder { guard: Guard }\nfn f(h: Holder) { }\n", .type = "Holder"},
             Row{.rest = "struct Holder { guard: Guard }\nstruct Outer { holder: Holder }\n"
                         "fn f(h: Outer) { }\n",
                 .type = "Outer"},
             Row{.rest = "fn f(g: [Guard; 2]) { }\n", .type = "[Guard; 2]"},
             Row{.rest = "fn f(g: Vec<Guard>) { }\n", .type = "Vec<Guard>"},
             Row{.rest = "fn f(g: View<Guard>) { }\n", .type = "View<Guard>"},
             Row{.rest = "fn f(g: Option<Guard>) { }\n", .type = "Option<Guard>"},
             Row{.rest = "enum Case { one(Guard), none }\nfn f(c: Case) { }\n", .type = "Case"},
             Row{.rest = "struct Box<T> { v: T }\nfn f(b: Box<Guard>) { }\n", .type = "Box<Guard>"},
             Row{.rest = "const G: Guard = Guard { n: 1 }\nfn f() -> u8 => G.n\n", .type = "Guard"},
         }) {
        const std::vector<std::string> found = built(std::format("{}{}", kGuard, rest));
        ASSERT_EQ(found.size(), 2U) << rest;
        EXPECT_TRUE(found[0].starts_with(kBlock)) << found[0];
        EXPECT_TRUE(found[1].starts_with("NX1001 ")) << found[1];
        EXPECT_TRUE(found[1].contains(std::format("a value of type {} is not", type))) << found[1];
    }
}

// A field that is left to its default, in a constant whose type has no IR.
TEST(DeclarationDropBlock, AConstantOfOneThatLeavesOutADefaultIsNotLowered) {
    const std::vector<std::string> found =
        built("struct Guard {\n    n: u8 = 3\n    drop { }\n}\n"
              "const G: Guard = Guard { }\nfn f() -> u8 => G.n\n");
    EXPECT_EQ(found.size(), 2U);
    EXPECT_TRUE(std::ranges::all_of(
        found, [](const std::string& one) { return one.starts_with("NX1001 "); }));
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

// A drop block has no effect on what does not hold its struct.
TEST(DeclarationDropBlock, WhatDoesNotHoldOneIsLowered) {
    EXPECT_EQ(built("struct Guard { drop { } }\nstruct Plain { n: u8 }\n"
                    "fn f(p: Plain) -> u8 => p.n\n")
                  .size(),
              1U);
}

}  // namespace
