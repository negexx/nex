// Structs, enums, members and the lookups that slice 4 deferred (slice 5 spec, Calls, literals and
// patterns, Built-in members, Deferred lookups of slice 4).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using analysis_fixture::codes_in_body;
using analysis_fixture::kDecls;
using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::HandoffReason;
using nex::analysis::TargetKind;

struct Row {
    std::string_view statements;
    std::string_view code;  // empty: clean
};

void expect_rows(const std::vector<Row>& rows, std::string_view declarations) {
    for (const Row& row : rows) {
        SCOPED_TRACE(row.statements);
        const std::vector<std::string> expected =
            row.code.empty() ? std::vector<std::string>{}
                             : std::vector<std::string>{std::string{row.code}};
        EXPECT_EQ(codes_in_body(declarations, row.statements), expected);
    }
}

[[nodiscard]] std::string with_light() { return std::string{kDecls} + "enum Light { on, off }\n"; }

[[nodiscard]] std::vector<HandoffReason> handoff_reasons(const Typed& typed) {
    std::vector<HandoffReason> all;
    all.reserve(typed.analysis.handoffs.size());
    for (const nex::analysis::Handoff& handoff : typed.analysis.handoffs) {
        all.push_back(handoff.reason);
    }
    return all;
}

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

TEST(AnalysisAggregates, BodyStatements) {
    expect_rows(
        {
            {.statements = "_ = Point { x: 1 }", .code = "NX0407"},
            {.statements = "_ = Point { x: 1, y: 2, z: 3 }", .code = "NX0407"},
            {.statements = "_ = Point { x: 1, x: 2, y: 3 }", .code = "NX0407"},
            {.statements = "_ = byte { x: 1 }", .code = "NX0407"},
            {.statements = "_ = Point { x: true, y: 1 }", .code = "NX0401"},
            {.statements = "_ = E.worse", .code = "NX0401"},
            {.statements = "let p = Point { x: 1, y: 2 }\n_ = p.x(1)", .code = "NX0401"},
            {.statements = "let e: E = .worse(1)", .code = ""},
            {.statements = "_ = E.bad", .code = ""},
            {.statements = "let p = Point { x: 1, y: 2 }\nlet v: u8 = p.x", .code = ""},
            {.statements = "let e = .bad", .code = "NX0405"},
            {.statements = "let o = Option.none", .code = "NX0405"},
            {.statements = "let e: E = .nope", .code = "NX0301"},
            {.statements = "_ = u32.max", .code = "NX0301"},
            {.statements = "let s = \"ab\"\nlet n: usize = s.len\nlet b: View<u8> = s.bytes()",
             .code = ""},
            {.statements = "let o = Option.some(byte())", .code = ""},
            {.statements = "print(Light.on)", .code = ""},
            {.statements = "_ = E.bad == E.bad", .code = "NX0404"},
            {.statements = "print(Point { x: 1, y: 2 })", .code = "NX0401"},
            {.statements = "print(E.bad)", .code = "NX0401"},
        },
        with_light());
}

TEST(AnalysisAggregates, OperandsAndArgumentsThatWereUntyped) {
    expect_rows(
        {
            {.statements = "let e: E = .bad\n_ = e == .bad", .code = "NX0404"},
            {.statements = "_ = Point { x: 1, y: 2 } == Point { x: 1, y: 2 }", .code = "NX0404"},
            {.statements = "_ = bool(.none)", .code = "NX0405"},
            {.statements = "_ = u8(.bad)", .code = "NX0405"},
            {.statements = "print(.bad)", .code = "NX0405"},
            {.statements = "print(Option.none)", .code = "NX0405"},
            {.statements = "_ = .bad(1)", .code = "NX0405"},
        },
        kDecls);
}

TEST(AnalysisAggregates, CasesTakeTheirPayload) {
    expect_rows(
        {
            {.statements = "_ = E.worse(1)", .code = ""},
            {.statements = "_ = E.worse(true)", .code = "NX0401"},
            {.statements = "_ = E.worse(256)", .code = "NX0403"},
            {.statements = "_ = E.worse(1, 2)", .code = "NX0401"},
            {.statements = "_ = E.bad(1)", .code = "NX0401"},
            {.statements = "let e: E = .worse", .code = "NX0401"},
            {.statements = "let e: E = .worse(true)", .code = "NX0401"},
            {.statements = "let e: E = .bad(1)", .code = "NX0401"},
            {.statements = "let e: E = E.worse(byte())\n_ = e", .code = ""},
            {.statements = "let e: Light = E.bad", .code = "NX0401"},
            {.statements = "let e: Light = .bad", .code = "NX0301"},
            {.statements = "let e: E = .some(1)", .code = "NX0301"},
            {.statements = "let x: u8 = .bad", .code = "NX0405"},
            {.statements = "let x: Point = .bad", .code = "NX0405"},
        },
        with_light());
}

// A case with no payload is a value, so empty parentheses after it call no function. The success
// of a void result is the exception, which is spelled .ok().
TEST(AnalysisAggregates, ACaseWithNoPayloadIsNotCalled) {
    expect_rows(
        {
            {.statements = "_ = E.bad()", .code = "NX0401"},
            {.statements = "_ = (E.bad)()", .code = "NX0401"},
            {.statements = "let e: E = .bad()", .code = "NX0401"},
            {.statements = "let x: u8 = E.bad()", .code = "NX0401"},
            {.statements = "let o: Option<u8> = .none()", .code = "NX0401"},
            {.statements = "let o: Option<u8> = Option.none()", .code = "NX0401"},
            {.statements = "_ = Option.none()", .code = "NX0401"},
            {.statements = "let a: u8 = Option.none()", .code = "NX0401"},
            {.statements =
                 "let r: Result<void, E> = .ok()\nlet s: Result<void, E> = .ok\n_ = r\n_ = s",
             .code = ""},
            {.statements = "let r: Result<void, E> = Result.ok()\n"
                           "let s: Result<void, E> = Result.ok\n_ = r\n_ = s",
             .code = ""},
        },
        kDecls);
}

TEST(AnalysisAggregates, OptionAndResultCases) {
    expect_rows(
        {
            {.statements = "let o: Option<u8> = .some(1)\nlet p: Option<u8> = .none", .code = ""},
            {.statements = "let o: Option<u8> = Option.some(1)", .code = ""},
            {.statements = "let o: Option<u8> = Option.none", .code = ""},
            {.statements = "let r: Result<u8, E> = .ok(1)\n_ = r", .code = ""},
            {.statements = "let r: Result<u8, E> = .err(.bad)\n_ = r", .code = ""},
            {.statements = "let r: Result<u8, E> = Result.err(E.worse(1))\n_ = r", .code = ""},
            {.statements = "let r: Result<void, E> = .ok()\n_ = r", .code = ""},
            {.statements = "_ = Option.some(1)", .code = ""},
            {.statements = "let o = Option.some(E.bad)\nlet p: Option<E> = o", .code = ""},
            {.statements = "let o = Option.some(1)", .code = "NX0405"},
            {.statements = "let o = Option.some(.bad)", .code = "NX0405"},
            {.statements = "let r = Result.ok(byte())", .code = "NX0405"},
            {.statements = "let r = Result.err(E.bad)", .code = "NX0405"},
            {.statements = "_ = Option.none", .code = "NX0405"},
            {.statements = "let a: u8 = Option.none", .code = "NX0401"},
            {.statements = "let a: u8 = Option.some(byte())", .code = "NX0401"},
            {.statements = "let o: Option<u8> = .ok(1)", .code = "NX0301"},
            {.statements = "let o: Option<u8> = .some(true)", .code = "NX0401"},
            {.statements = "let o: Option<u8> = .some", .code = "NX0401"},
            {.statements = "let o: Option<u8> = .none(1)", .code = "NX0401"},
            {.statements = "_ = Option.some(1, 2)", .code = "NX0401"},
            {.statements = "_ = Option.other", .code = "NX0301"},
            {.statements = "_ = Option.none.x", .code = "NX0405"},
        },
        kDecls);
}

// An alias with type arguments gives them to the cases that are named through it.
TEST(AnalysisAggregates, ACaseThroughAnAliasHasItsArguments) {
    expect_rows(
        {
            {.statements = "let o = Maybe.none\nlet p: Option<u8> = o", .code = ""},
            {.statements = "let o = Maybe.some(1)\nlet p: Option<u8> = o", .code = ""},
            {.statements = "let r = Outcome.ok(1)\nlet p: Result<u8, E> = r\n_ = p", .code = ""},
            {.statements = "let e = Other.worse(1)\nlet f: E = e", .code = ""},
        },
        std::string{kDecls} +
            "type Maybe = Option<u8>\ntype Outcome = Result<u8, E>\ntype Other = E\n");
}

TEST(AnalysisAggregates, StructLiterals) {
    constexpr std::string_view kDeclarations{"struct Point { x: u8, y: u8 }\n"
                                             "struct Named { p: Point, n: u8 = 1 }\n"
                                             "enum E { bad }\n"
                                             "type P = Point\n"
                                             "fn byte() -> u8 { return 0 }\n"};
    expect_rows(
        {
            {.statements = "_ = Point { y: 2, x: 1 }", .code = ""},
            {.statements = "_ = P { x: 1, y: 2 }", .code = ""},
            {.statements = "_ = Named { p: Point { x: 1, y: 2 } }", .code = ""},
            {.statements = "_ = Named { p: Point { x: 1, y: 2 }, n: byte() }", .code = ""},
            {.statements = "let p: Point = Point { x: 1, y: 2 }", .code = ""},
            {.statements = "let n: u8 = Point { x: 1, y: 2 }", .code = "NX0401"},
            {.statements = "_ = Named { n: 1 }", .code = "NX0407"},
            {.statements = "_ = Point { x: 1, z: 2 }", .code = "NX0407"},
            {.statements = "_ = E { }", .code = "NX0407"},
            {.statements = "_ = u8 { }", .code = "NX0407"},
            {.statements = "_ = Point { x: 1, z: .bad, y: 2 }", .code = "NX0407"},
            {.statements = "_ = Point { x: 1, y: 256 }", .code = "NX0403"},
        },
        kDeclarations);
}

TEST(AnalysisAggregates, AFieldDefaultIsCheckedAgainstItsField) {
    EXPECT_EQ(type_errors("struct D {\n    a: u8 = true\n}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2}}));
    EXPECT_EQ(type_errors("enum E { bad }\n"
                          "const limit = 3\n"
                          "struct D {\n    a: u8 = limit,\n    e: E = .bad,\n    s: str = \"a\"\n}"
                          "\n"),
              std::vector<Reported>{});
}

TEST(AnalysisAggregates, AMethodSeesSelf) {
    EXPECT_EQ(type_errors("struct S {\n"
                          "    n: u8\n"
                          "    fn get() -> u8 { return self.n }\n"
                          "    fn twice() -> u8 { return self.get() + self.n }\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("struct S {\n"
                          "    n: u8\n"
                          "    fn get() -> bool { return self.n }\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0504", .module = "main", .line = 3}}));
}

TEST(AnalysisAggregates, MethodsAndStaticFunctionsAreCalled) {
    constexpr std::string_view kDeclarations{"struct S {\n"
                                             "    n: u8\n"
                                             "    static fn make() -> S { return S { n: 1 } }\n"
                                             "    fn twice(x: u8) -> u8 { return x }\n"
                                             "}\n"
                                             "enum E { bad }\n"
                                             "interface Show { fn show() -> u8 }\n"
                                             "impl Show for E {\n"
                                             "    fn show() -> u8 { return 0 }\n"
                                             "}\n"
                                             "type T = S\n"};
    expect_rows(
        {
            {.statements = "let n: u8 = S.make().twice(1)", .code = ""},
            {.statements = "let n: u8 = T.make().n", .code = ""},
            {.statements = "let e = E.bad\nlet n: u8 = e.show()", .code = ""},
            {.statements = "let n: u8 = E.bad.show()", .code = ""},
            {.statements = "_ = S.make().twice(true)", .code = "NX0401"},
            {.statements = "_ = S.make().twice()", .code = "NX0401"},
            {.statements = "let n: u16 = S.make().twice(1)", .code = "NX0401"},
            {.statements = "_ = S.make(1)", .code = "NX0401"},
            {.statements = "_ = S.make", .code = "NX0401"},
            {.statements = "let s = S.make()\n_ = s.twice", .code = "NX0401"},
            {.statements = "_ = S.make().twice", .code = "NX0401"},
            {.statements = "_ = S.make().n(1)", .code = "NX0401"},
        },
        kDeclarations);
}

// A receiver that name resolution does not know the type of: the checker looks the member up.
TEST(AnalysisAggregates, MembersOfAValueThatNamesDoNotKnow) {
    constexpr std::string_view kDeclarations{"fn byte() -> u8 { return 0 }\n"};
    expect_rows(
        {
            {.statements = "let s = \"ab\"\n_ = s.len + 1", .code = ""},
            {.statements = "let s = \"ab\"\n_ = s.nope", .code = "NX0301"},
            {.statements = "let s = \"ab\"\n_ = s.nope\n_ = s.nope", .code = "NX0301"},
            {.statements = "let s = \"ab\"\n_ = s.nope(1)", .code = "NX0301"},
            {.statements = "let s = \"ab\"\n_ = s.len(1)", .code = "NX0401"},
            {.statements = "let s = \"ab\"\n_ = s.bytes", .code = "NX0401"},
            {.statements = "let s = \"ab\"\n_ = s.bytes(1)", .code = "NX0401"},
            {.statements = "let s = \"ab\"\nlet n: u8 = s.len", .code = "NX0401"},
            {.statements = "_ = u32.max\n_ = u32.max", .code = "NX0301"},
            {.statements = "_ = u32.max()", .code = "NX0301"},
            {.statements = "let a = 1 == 2\n_ = a.len", .code = "NX0301"},
        },
        kDeclarations);
}

TEST(AnalysisAggregates, BuiltinMembersHaveTheirTypes) {
    EXPECT_EQ(type_errors("fn f(v: View<u16>, edit b: Buffer<u8>, take w: ViewMut<u8>) {\n"
                          "    let n: usize = v.len + b.len + w.len\n"
                          "    let o: Option<u16> = v.get(0)\n"
                          "    let p: Option<u8> = b.get(n)\n"
                          "    b.clear()\n"
                          "    b.push_reserved(1)\n"
                          "    let r: Result<void, AllocError> = b.try_reserve(4)\n"
                          "    let t: Result<void, AllocError> = b.try_push(1)\n"
                          "    _ = r\n"
                          "    _ = t\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn f(v: View<u16>) {\n"
                          "    _ = v.get(true)\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2}}));
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn f() {\n"
                          "    let r: Result<File, IoError> = File.open(\"a\")\n"
                          "    _ = r\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("import std.fs.{File}\n"
                          "fn f(take file: File) {\n"
                          "    let r: u8 = file.close()\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 3}}));
}

// The two corpus cases that waited for the type of input.len.
TEST(AnalysisAggregates, TheLengthOfAViewIsAUsize) {
    EXPECT_EQ(type_errors("fn narrow(input: View<u8>, n: u8) {\n"
                          "    for i in n..input.len {\n"
                          "    }\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2}}));
    EXPECT_EQ(type_errors("fn empty(input: View<u8>) -> bool {\n"
                          "    if input.len {\n"
                          "    }\n"
                          "    return true\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0404", .module = "main", .line = 2}}));
}

TEST(AnalysisAggregates, TheTestContextIsChecked) {
    constexpr std::string_view kHead{"enum E { bad }\n"
                                     "fn byte() -> u8 { return 0 }\n"
                                     "fn fallible() -> u8 throws(E) { return 0 }\n"
                                     "test \"t\" {\n"};

    // Each statement and the code that is reported for it; none where that is empty.
    struct Statement {
        std::string_view text;
        std::string_view code;
    };

    constexpr std::array kStatements{
        Statement{.text = "expect.equal(byte(), 1)", .code = ""},
        Statement{.text = "expect.equal(1, byte())", .code = ""},
        Statement{.text = "expect.equal(1, 2)", .code = ""},
        Statement{.text = "expect.equal(true, byte() == 0)", .code = ""},
        Statement{.text = "expect.error(fallible(), .bad)", .code = ""},
        Statement{.text = R"(expect.equal("a", "a"))", .code = "NX0401"},
        Statement{.text = "expect.equal(byte(), true)", .code = "NX0401"},
        Statement{.text = "expect.equal(byte(), 256)", .code = "NX0403"},
        Statement{.text = "expect.equal(1)", .code = "NX0401"},
        Statement{.text = "expect.error(byte(), .bad)", .code = "NX0401"},
        Statement{.text = "expect.error(fallible(), 1)", .code = "NX0401"},
        Statement{.text = "expect.error(fallible(), .nope)", .code = "NX0301"},
        Statement{.text = "expect.error(fallible())", .code = "NX0401"},
        Statement{.text = "_ = expect", .code = "NX0401"},
        Statement{.text = "_ = expect.equal", .code = "NX0401"},
    };
    for (const auto& [text, code] : kStatements) {
        SCOPED_TRACE(text);
        std::vector<Reported> expected;
        if (!code.empty()) {
            expected.push_back({.code = std::string{code}, .module = "main", .line = 5});
        }
        EXPECT_EQ(type_errors(std::format("{}    {}\n}}\n", kHead, text)), expected);
    }
}

TEST(AnalysisAggregates, PathSegmentsAreRecorded) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Point { x: u8, y: u8 }\n"
                                             "fn f(p: Point) {\n"
                                             "    _ = p.x\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const auto& paths = typed.analysis.modules.front().paths;
    ASSERT_EQ(paths.size(), 1U);
    const std::vector<nex::analysis::SegmentInfo>& segments = paths.begin()->second;
    ASSERT_EQ(segments.size(), 2U);
    const auto kind_of_target = [](const nex::analysis::Target& target) { return target.kind; };
    EXPECT_EQ(segments[0].target.transform(kind_of_target), TargetKind::binding);
    EXPECT_EQ(segments[1].target.transform(kind_of_target), TargetKind::field);
    EXPECT_EQ(typed.analysis.types.spell(segments[1].type, typed.checked.resolution), "u8");
}

// Every expression has a type, except a callee that names a function, a method or a conversion.
TEST(AnalysisAggregates, EveryExpressionHasAType) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct S {\n"
                                             "    n: u8 = 1\n"
                                             "    fn get() -> u8 { return (self).n }\n"
                                             "    static fn make() -> S { return S { } }\n"
                                             "}\n"
                                             "enum E { bad, worse(u8) }\n"
                                             "fn f() {\n"
                                             "    let s = S.make()\n"
                                             "    _ = (s.get)() + s.n + S.make().get()\n"
                                             "    let e: E = .worse(u8(s.n))\n"
                                             "    _ = E.worse(1)\n"
                                             "    _ = (E.bad)\n"
                                             "    _ = e\n"
                                             "    let o: Option<u8> = .some(1)\n"
                                             "    _ = Option.some(o)\n"
                                             "    _ = \"a\".len\n"
                                             "    _ = (\"ab\").bytes().get(0)\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const nex::analysis::ModuleTypes& tables = typed.analysis.modules.front();

    std::vector<bool> named_callee(tree.expr_count());
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        const auto* call = std::get_if<nex::Call>(&tree.expr({.index = index}).data);
        const std::optional<nex::analysis::Target>& target = tables.targets[index];
        if (call == nullptr || !target || target->kind == TargetKind::enum_case) {
            continue;
        }
        nex::ExprId callee = call->callee;
        named_callee[callee.index] = true;
        while (const auto* paren = std::get_if<nex::Paren>(&tree.expr(callee).data)) {
            callee = paren->inner;
            named_callee[callee.index] = true;
        }
    }
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        if (named_callee[index]) {
            continue;
        }
        const nex::Span span = tree.span(tree.expr({.index = index}).span);
        const std::string_view text = typed.checked.map.text(span.file).value_or("");
        SCOPED_TRACE(text.substr(span.begin, span.end - span.begin));
        const std::optional<nex::analysis::ExprInfo>& info = tables.expressions[index];
        ASSERT_TRUE(info);
        EXPECT_NE(typed.analysis.types.get(info->type).kind, nex::analysis::TypeKind::error);
    }
}

TEST(AnalysisAggregates, APrivateCaseFromAnotherModuleIsNX0302) {
    const Typed typed = type_check(
        {{.path = "lib", .text = "enum Hidden { a }\npub fn take_hidden(h: Hidden) {}\n"},
         {.path = "main", .text = "import lib.{take_hidden}\nfn f() {\n    take_hidden(.a)\n}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0302", .module = "main", .line = 3}}));
}

// A field, a method and a case of an instance have its arguments in place. What depends on the type
// parameters in a literal, or in a case whose type nothing gives, is left to slice 6, and what does
// not is checked.
TEST(AnalysisAggregates, WhatDependsOnTypeParametersIsHandedOff) {
    const Typed literal = type_check({{.path = "main",
                                       .text = "struct Pair<T> { a: T, n: u8 }\n"
                                               "fn f() {\n"
                                               "    _ = Pair { a: 1, n: 2 }\n"
                                               "}\n"}});
    EXPECT_EQ(reported(literal), std::vector<Reported>{});
    EXPECT_EQ(handoff_reasons(literal),
              (std::vector<HandoffReason>{HandoffReason::generic_literal}));

    const Typed field = type_check({{.path = "main",
                                     .text = "struct Pair<T> { a: T, n: u8 }\n"
                                             "fn f(p: Pair<u8>) {\n"
                                             "    let n: u8 = p.n\n"
                                             "    let a: u8 = p.a\n"
                                             "}\n"}});
    EXPECT_EQ(reported(field), std::vector<Reported>{});
    EXPECT_TRUE(handoff_reasons(field).empty());

    const Typed method = type_check({{.path = "main",
                                      .text = "struct Pair<T> {\n"
                                              "    a: T\n"
                                              "    fn get(n: u8) -> T { return self.a }\n"
                                              "}\n"
                                              "enum Box<T> { full(T), empty }\n"
                                              "fn f(p: Pair<u8>) {\n"
                                              "    let a: u8 = p.get(1)\n"
                                              "    let b: Box<u8> = .full(1)\n"
                                              "    let c: Box<u8> = .empty\n"
                                              "    _ = Box.full(true)\n"
                                              "}\n"}});
    EXPECT_EQ(reported(method), std::vector<Reported>{});
    // The method is checked with the arguments of its receiver, and the cases with those of the
    // expected type; nothing gives the last one a type.
    EXPECT_EQ(handoff_reasons(method), std::vector<HandoffReason>{HandoffReason::generic_literal});

    const Typed impl = type_check({{.path = "main",
                                    .text = "interface I { fn extra() -> u8 }\n"
                                            "impl I for View<u8> {\n"
                                            "    fn extra() -> u8 { return 0 }\n"
                                            "}\n"
                                            "fn f(v: View<u8>) {\n"
                                            "    _ = v.extra()\n"
                                            "}\n"}});
    EXPECT_EQ(reported(impl), std::vector<Reported>{});
    // The impl itself is unchecked, and comes first.
    EXPECT_EQ(handoff_reasons(impl),
              (std::vector<HandoffReason>{HandoffReason::unchecked_interface,
                                          HandoffReason::generic_impl_member}));
}

// A call through an interface name: no implementation is named, so what it gives and whether its
// arguments fit are left to slice 6, and the arguments are checked for themselves.
TEST(AnalysisAggregates, AStaticCallThroughAnInterfaceIsHandedOff) {
    constexpr std::string_view kInterface{"interface I { static fn f() -> u8 }\n"};
    for (const std::string_view statements :
         {"let b: bool = I.f()", "_ = I.f()", "_ = I.f(123)", "_ = I.f().missing",
          "let n: u8 = I.f() + 1", "_ = I.f([], .none, .some(1), [1])",
          "for i in 0..2 { _ = I.f()[i] }"}) {
        SCOPED_TRACE(statements);
        const Typed typed =
            type_check({{.path = "main",
                         .text = std::format("{}fn g() {{\n{}\n}}\n", kInterface, statements)}});
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
        const std::vector<HandoffReason> handed = handoff_reasons(typed);
        ASSERT_FALSE(handed.empty());
        EXPECT_EQ(handed.front(), HandoffReason::unchecked_interface);
    }
}

// The arguments of such a call have their own mistakes.
TEST(AnalysisAggregates, TheArgumentsOfAStaticCallThroughAnInterfaceAreChecked) {
    constexpr std::string_view kInterface{"interface I { static fn f() -> u8 }\n"};
    EXPECT_EQ(codes_in_body(kInterface, "_ = I.f(View.missing)"),
              std::vector<std::string>{"NX0301"});
    EXPECT_EQ(codes_in_body(kInterface, "_ = I.f(u8(1) + true)"),
              std::vector<std::string>{"NX0404"});
    EXPECT_EQ(codes_in_body(kInterface, "_ = I.f(\"s\"[true])"),
              std::vector<std::string>{"NX0404"});
}

// R13 for a built-in type that takes type arguments, which its bare name does not give: the name
// stands for it, as a value, as a callee and as a pattern.
TEST(AnalysisAggregates, AMissingMemberOfABareTypeName) {
    for (const std::string_view name : {"View", "ViewMut", "Buffer", "Option", "Result"}) {
        SCOPED_TRACE(name);
        for (const std::string_view use :
             {"_ = {0}.missing", "_ = {0}.missing()", "_ = {0}.missing(1)",
              "let e: E = .bad\nmatch e {{ {0}.missing => {{}}, _ => {{}} }}",
              "let e: E = .bad\nmatch e {{ {0}.missing(x) => {{}}, _ => {{}} }}"}) {
            SCOPED_TRACE(use);
            EXPECT_EQ(codes_in_body(kDecls, std::vformat(use, std::make_format_args(name))),
                      std::vector<std::string>{"NX0301"});
        }
    }
    // Once for each type and name, and each type name is its own type.
    EXPECT_EQ(codes_in_body(kDecls, "_ = View.missing\n_ = View.missing()"),
              std::vector<std::string>{"NX0301"});
    EXPECT_EQ(codes_in_body(kDecls, "_ = View.missing\n_ = ViewMut.missing"),
              (std::vector<std::string>{"NX0301", "NX0301"}));
    EXPECT_EQ(codes_in_body("type V = View<u8>\nenum E { bad }\n",
                            "_ = V.missing\nlet e: E = .bad\nmatch e { V.other => {}, _ => {} }"),
              (std::vector<std::string>{"NX0301", "NX0301"}));
}

// A constraint that names no interface is left to slice 6.
TEST(AnalysisAggregates, AConstraintThatIsNoInterfaceIsHandedOff) {
    const Typed typed =
        type_check({{.path = "main", .text = "struct P { x: u8 }\nfn f<T: P>(x: T) {}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(handoff_reasons(typed),
              (std::vector<HandoffReason>{HandoffReason::unchecked_interface}));
}

}  // namespace
