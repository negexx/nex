// The `drop` block of a struct (ADR 0057, task 6.1): its names, and its body typed as an `edit fn`
// with no parameters, no result and no throws. nex check refuses a block until its ownership rules
// are checked, so these tests parse with DropBlocks::accepted (names_fixture.hpp).
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "lower/lower.hpp"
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

// Until task 6.2 the block has no graph, and the readers of the members step over it.
TEST(DeclarationDropBlock, ItHasNoGraphAndNoFunctionYet) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct S {\n"
                                             "    a: bool = true\n"
                                             "    drop { a = false }\n"
                                             "    fn get() -> bool { return a }\n"
                                             "}\n"}},
                                   {.keep_constants = true});
    const Checked& checked = typed.checked;
    const nex::analysis::flow::GraphSet set = nex::analysis::flow::build_graphs(
        checked.map, checked.package, checked.resolution, typed.analysis);
    ASSERT_EQ(set.graphs.size(), 2U);
    EXPECT_EQ(set.graphs[0].kind, nex::analysis::flow::GraphKind::field_default);
    EXPECT_EQ(set.graphs[1].kind, nex::analysis::flow::GraphKind::function);

    const auto lowered =
        nex::lower::lower(checked.map, checked.package, checked.resolution, typed.analysis);
    ASSERT_TRUE(lowered.has_value()) << lowered.error();
    EXPECT_EQ(lowered->module.functions.size(), 2U);
}

}  // namespace
