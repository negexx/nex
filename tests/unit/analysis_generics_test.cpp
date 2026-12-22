// Generic calls: what their arguments and the expected type fix, and what nothing fixes.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using analysis_fixture::codes_in_body;
using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::TypeKind;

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

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

// No diagnostic.
void expect_clean(const std::string& text) {
    SCOPED_TRACE(text);
    const Typed typed = type_check({{.path = "main", .text = text}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
}

constexpr std::string_view kGenerics{"fn id<T>(take x: T) -> T { return x }\n"
                                     "fn pick<T>(take a: T, b: T) -> T { return a }\n"
                                     "struct Point { x: u8 }\n"
                                     "enum E { bad, worse(u8) }\n"
                                     "fn wrap<T>(x: T) -> Option<T> { return .some(x) }\n"
                                     "fn unwrap<T>(x: Option<T>) {}\n"
                                     "fn make<T>() -> Option<T> { return .none }\n"
                                     "fn bare<T>() -> T { return bare() }\n"
                                     "fn take(o: Option<u8>) {}\n"};

TEST(AnalysisGenerics, TheTableOfTheBrief) {
    expect_rows(
        {
            {.statements = "let y: u8 = id(1)", .code = ""},
            {.statements = "print(id(1))", .code = ""},
            {.statements = "let p = id(Point { x: 1 })\nlet v: u8 = p.x", .code = ""},
            {.statements = "let y = id(1)", .code = "NX0405"},
            {.statements = "let a: u8 = 1\nlet n: usize = 2\n_ = pick(a, n)", .code = "NX0401"},
        },
        kGenerics);
}

TEST(AnalysisGenerics, ATypeParameterIsFixedByTypedArgumentsFirst) {
    expect_rows(
        {
            {.statements = "let a: u8 = 1\nlet v: u8 = pick(1, a)", .code = ""},
            {.statements = "let a: u8 = 1\nlet v: u8 = pick(a, id(1))", .code = ""},
            {.statements = "let a: u8 = 1\nlet v: u16 = pick(a, a)", .code = "NX0401"},
            {.statements = "let a: u8 = 1\n_ = pick(a, 300)", .code = "NX0403"},
            {.statements = "let a: u8 = 1\nlet x: bool = pick(a, true)", .code = "NX0401"},
            {.statements = "let a: u8 = 1\nlet x: u8 = pick(a, \"a\")", .code = "NX0401"},
        },
        kGenerics);
}

TEST(AnalysisGenerics, ThenByTheExpectedResult) {
    expect_rows(
        {
            {.statements = "let v: u16 = pick(1, 2)", .code = ""},
            {.statements = "let v: u8 = id(id(1))", .code = ""},
            {.statements = "let o: Option<u8> = wrap(1)", .code = ""},
            {.statements = "let o: Option<u8> = make()", .code = ""},
            {.statements = "let o: Option<u8> = id(Option.some(1))", .code = ""},
            {.statements = "let o: Option<u8> = id(.some(1))", .code = ""},
            {.statements = "take(id(Option.none))", .code = ""},
            {.statements = "let v: u8 = id(300)", .code = "NX0403"},
            {.statements = "let v: bool = id(1)", .code = "NX0401"},
            {.statements = "let v: u8 = id(2.5)", .code = "NX0401"},
            {.statements = "let v: u8 = pick(1, 2.5)", .code = "NX0401"},
            {.statements = "let v: u8 = make()", .code = "NX0401"},
        },
        kGenerics);
}

TEST(AnalysisGenerics, ThenByLiteralsAsAnyLiteral) {
    expect_rows(
        {
            {.statements = "_ = id(1)", .code = ""},
            {.statements = "_ = id(18446744073709551615)", .code = ""},
            {.statements = "_ = pick(1, 18446744073709551615)", .code = ""},
            {.statements = "_ = pick(18446744073709551615, -1)", .code = "NX0403"},
            {.statements = "_ = pick(1, 2.5)", .code = "NX0401"},
            {.statements = "let y = pick(1, 2)", .code = "NX0405"},
            {.statements = "var y = id(1 + 2)", .code = "NX0405"},
            {.statements = "let y = wrap(1)", .code = "NX0405"},
            {.statements = "let y = id(id(1))", .code = "NX0405"},
            {.statements = "let y = id(2.5)", .code = "NX0405"},
            {.statements = "let y = id(\"a\")\nlet v: usize = y.len", .code = "NX0602"},
            {.statements = "let y = id(Option.some(1))", .code = "NX0405"},
            {.statements = "_ = id(.bad)", .code = "NX0405"},
            {.statements = "_ = id(Option.none)", .code = "NX0405"},
            {.statements = "_ = pick(Option.none, Option.some(1))", .code = ""},
            {.statements = "_ = pick(.bad, E.bad)", .code = ""},
        },
        kGenerics);
}

// What is found for one call is used again only for one that gives the same types, and every call
// that is wrong is reported.
TEST(AnalysisGenerics, CallsOfOneFunctionDoNotAffectEachOther) {
    EXPECT_EQ(type_errors("fn second<A, B>(a: A, take b: B) -> B { return b }\n"
                          "fn pick<T>(take a: T, b: T) -> T { return a }\n"
                          "fn unwrap<T>(x: Option<T>) {}\n"
                          "fn f(x: u8, y: u16) {\n"
                          "    _ = pick(x, 1) == x\n"
                          "    _ = pick(y, 300) == y\n"
                          "    _ = pick(x, 300)\n"  // line 7
                          "    _ = second(x, 1) == y\n"
                          "    _ = second(y, 1) == x\n"
                          "    _ = second(x, true) == true\n"
                          "    _ = second(x, 1) == true\n"  // line 11
                          "    unwrap(3)\n"
                          "    unwrap(3)\n"
                          "    unwrap(.none)\n"  // line 14: nothing fixes T
                          "    unwrap(.some(x))\n"
                          "    unwrap(3)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0403", "main", 7},
                                     {"NX0401", "main", 11},
                                     {"NX0401", "main", 12},
                                     {"NX0401", "main", 13},
                                     {"NX0405", "main", 14},
                                     {"NX0401", "main", 16}}));
}

TEST(AnalysisGenerics, AnOperandBesideAGenericCall) {
    expect_rows(
        {
            {.statements = "let x: u8 = id(1) + 1", .code = ""},
            {.statements = "let x: u8 = 1 + id(1)", .code = ""},
            {.statements = "let a: u8 = 1\n_ = id(1) == a", .code = ""},
            {.statements = "let a: u8 = 1\n_ = a == bare()", .code = ""},
            {.statements = "let x: u8 = bare() + 1", .code = ""},
            {.statements = "let x: u8 = pick(bare(), 1)", .code = ""},
            {.statements = "_ = bare() + 1", .code = "NX0405"},
        },
        kGenerics);
}

// Name resolution cannot name a method of the result of a generic call, nor of a local that has
// its type from one. The checker knows the receiver, and the call is inferred as any other.
TEST(AnalysisGenerics, AMethodThatNameResolutionCannotNameIsInferredAsAnyOther) {
    const std::string declarations{"struct W {\n"
                                   "    x: u8\n"
                                   "    fn one<U>(take a: U) -> U { return a }\n"
                                   "}\n"
                                   "struct P { w: W }\n"
                                   "fn id<T>(take x: T) -> T { return x }\n"
                                   "const kept = W { x: 1 }\n"};
    const auto body = [&declarations](std::string_view statements) {
        return std::format("{}fn f(a: u8) {{\n    let w = id(W {{ x: 1 }})\n"
                           "    let p = id(P {{ w: W {{ x: 1 }} }})\n{}\n}}\n",
                           declarations, statements);
    };
    for (const std::string_view receiver :
         {"w", "id(W { x: 1 })", "p.w", "id(P { w: W { x: 1 } }).w", "kept",
          "id(id(W { x: 1 }).one(W { x: 1 }))", "(w)"}) {
        SCOPED_TRACE(receiver);
        const std::string call = std::format("{}.one(1)", receiver);
        // The literal gives way to the other operand, the expected type or nothing (R1).
        expect_clean(body(std::format("_ = {0} == a\n_ = a == {0}\nlet v: u8 = {0} + 1\n"
                                      "let u: u8 = 1 + {0}\n_ = {0}\nprint({0})\n"
                                      "for i in {0}..a {{}}",
                                      call)));
        for (const std::string_view statement : {"let y = {}", "var y = {} + 1"}) {
            const std::string text = body(std::vformat(statement, std::make_format_args(call)));
            SCOPED_TRACE(text);
            const Typed typed = type_check({{.path = "main", .text = text}});
            ASSERT_EQ(reported(typed).size(), 1U);
            EXPECT_EQ(reported(typed).front().code, "NX0405");
        }
    }
    // expect is a name of test blocks only.
    expect_clean(declarations + "test \"t\" {\n    let w = id(W { x: 1 })\n"
                                "    expect.equal(w.one(1), w.x)\n"
                                "    expect.equal(id(W { x: 1 }).one(1), w.x)\n}\n");
}

// A constant of another module is typed there before anything is asked of it, so the order of the
// modules does not matter.
TEST(AnalysisGenerics, AConstantOfAModuleThatIsCheckedLaterIsInferredTheSameWay) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "import z.{kept}\nfn f(a: u8) {\n    _ = kept.one(1) == a\n"
                  "    _ = a == kept.one(1)\n}\n"},
         {.path = "z",
          .text = "pub struct W {\n    x: u8\n    pub fn one<U>(take a: U) -> U { return a }\n}\n"
                  "pub const kept = W { x: 1 }\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
}

// Constants that name each other through such receivers: each is typed once, so each of the two
// calls of make has one NX0405, for V, and the cycle is one mistake (R12).
TEST(AnalysisGenerics, AReceiverInACycleOfConstantsIsTypedOnce) {
    const std::string text{"struct W {\n    x: u8\n    fn one<U>(take a: U) -> U { return a }\n}\n"
                           "fn make<T, U, V>(t: T, take u: U) -> U { return u }\n"
                           "const a = make(b, W { x: 1 }).one(1)\n"
                           "const b = make(a, W { x: 1 }).one(1)\n"};
    const Typed typed = type_check({{.path = "main", .text = text}});
    EXPECT_EQ(reported(typed),
              (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = 6},
                                     {.code = "NX0405", .module = "main", .line = 6},
                                     {.code = "NX0405", .module = "main", .line = 7}}));
}

TEST(AnalysisGenerics, AWrongCallIsOneMistake) {
    expect_rows(
        {
            {.statements = "let v: u8 = id()", .code = "NX0401"},
            {.statements = "let v: u8 = id(1, 2)", .code = "NX0401"},
            {.statements = "let v = id(1, 2)", .code = "NX0401"},
            {.statements = "_ = id", .code = "NX0401"},
            {.statements = "unwrap(3)", .code = "NX0401"},
            {.statements = "_ = id(Point { x: true })", .code = "NX0401"},
        },
        kGenerics);
    // Both are mistakes: the count, and the field in an argument that nothing is checked against.
    EXPECT_EQ(codes_in_body(kGenerics, "_ = id(Point { x: 1 }, Point { x: true })"),
              (std::vector<std::string>{"NX0401", "NX0401"}));
}

// An argument that is wrong fixes nothing, and nothing more is said of the parameter it mentions.
TEST(AnalysisGenerics, AnErrorTypeCausesNoSecondDiagnostic) {
    expect_rows(
        {
            {.statements = "let v: u8 = id(\"a\".nope)", .code = "NX0301"},
            {.statements = "let v = id(\"a\".nope)", .code = "NX0301"},
            {.statements = "_ = pick(\"a\".nope, 300)", .code = "NX0301"},
            {.statements = "_ = pick(\"a\".nope, Option.none)", .code = "NX0301"},
            {.statements = "print(wrap(\"a\".nope))", .code = "NX0301"},
            {.statements = "_ = pick(.bad, .bad)", .code = "NX0405"},
        },
        kGenerics);
}

// A parameter that nothing fixes leaves no mismatch behind where its type is used again.
TEST(AnalysisGenerics, WhatIsUnfixedGoesWithEveryType) {
    EXPECT_EQ(codes_in_body(kGenerics, "let o = make()\ntake(o)"),
              std::vector<std::string>{"NX0405"});
    // The second takes the type of the first, which is error.
    EXPECT_EQ(codes_in_body(kGenerics, "_ = bare() == bare()"), std::vector<std::string>{"NX0405"});
}

// What no constraint gives is reported where it is used.
TEST(AnalysisGenerics, AGenericBodyIsChecked) {
    const Typed members = type_check(
        {{.path = "main", .text = "fn g<T>(a: T, b: T) {\n    _ = a.foo\n    _ = a < b\n}\n"}});
    EXPECT_EQ(reported(members),
              (std::vector<Reported>{{"NX0301", "main", 2}, {"NX0404", "main", 3}}));
    const Typed printed =
        type_check({{.path = "main", .text = "fn g<T>(a: T) {\n    print(a)\n}\n"}});
    EXPECT_EQ(reported(printed), (std::vector<Reported>{{"NX0404", "main", 2}}));
}

TEST(AnalysisGenerics, TheFirstMissingMemberOfAPathCoversTheRest) {
    EXPECT_EQ(type_errors("fn g<T>(a: T) {\n    _ = a.b.c.d\n}\n"),
              (std::vector<Reported>{{"NX0301", "main", 2}}));
    // A field of an instance has its type, so what follows it is looked up in that.
    EXPECT_EQ(type_errors("struct W<T> { a: T }\nfn g(w: W<u8>) {\n    _ = w.a.b.c\n}\n"),
              (std::vector<Reported>{{"NX0301", "main", 3}}));
}

TEST(AnalysisGenerics, ReturningALiteralForTIsNX0504) {
    EXPECT_EQ(type_errors("fn f<T>(x: T) -> T { return 1 }\n"),
              (std::vector<Reported>{{"NX0504", "main", 1}}));
}

// The return is what is wrong, whatever fixes the parameter of a call in it.
TEST(AnalysisGenerics, AGenericCallThatReturnsTheWrongTypeIsNX0504) {
    const std::string id{"fn id<T>(take x: T) -> T { return x }\n"};
    EXPECT_EQ(type_errors(id + "fn g() -> bool { return id(1) }\n"),
              (std::vector<Reported>{{"NX0504", "main", 2}}));
    EXPECT_EQ(type_errors(id + "fn g() {\n    return id(1)\n}\n"),
              (std::vector<Reported>{{"NX0504", "main", 3}}));
    EXPECT_EQ(type_errors(id + "fn g() -> u8 { return id(1) }\n"), std::vector<Reported>{});
}

TEST(AnalysisGenerics, AUserGenericStructIsChecked) {
    expect_clean("struct Pair<T> { a: T }\nfn f() {\n    _ = Pair { a: 1 }\n}\n");
    expect_clean("struct Pair<T> { a: T }\nfn f(p: Pair<u8>) {\n    _ = p.a\n}\n");
}

TEST(AnalysisGenerics, AnUnfixedParameterIsNX0405) {
    EXPECT_EQ(type_errors("fn make<T>() -> Option<T> { return .none }\n"
                          "fn f() {\n    _ = make()\n}\n"),
              (std::vector<Reported>{{"NX0405", "main", 3}}));
    EXPECT_EQ(type_errors("fn none<T>() {}\nfn f() {\n    none()\n}\n"),
              (std::vector<Reported>{{"NX0405", "main", 3}}));
}

// A conformance is checked: a method that differs or is missing is NX0603 at the name of the
// interface.
TEST(AnalysisGenerics, ConformancesAreChecked) {
    const auto codes = [](std::string text) {
        const Typed typed = type_check({{.path = "main", .text = std::move(text)}});
        return reported(typed);
    };
    EXPECT_EQ(codes("interface I { fn extra() -> u8 }\n"
                    "struct P { x: u8 }\n"
                    "impl I for P {\n    fn extra() -> bool { return true }\n}\n"),
              (std::vector<Reported>{{"NX0603", "main", 3}}));
    EXPECT_EQ(codes("interface I { fn extra() -> u8 }\n"
                    "struct P: I { x: u8 }\n"),
              (std::vector<Reported>{{"NX0603", "main", 2}}));
    EXPECT_EQ(codes("interface I { fn extra() -> u8 }\n"
                    "enum F: I { one }\n"),
              (std::vector<Reported>{{"NX0603", "main", 2}}));
    // An impl whose path names no interface is NX0401, once.
    EXPECT_EQ(codes("struct Q { x: u8 }\n"
                    "struct P { x: u8 }\n"
                    "impl Q for P {}\n"),
              (std::vector<Reported>{{"NX0401", "main", 3}}));
}

TEST(AnalysisGenerics, AGenericParameterIsNoValue) {
    EXPECT_EQ(type_errors("fn h<T>() {\n    _ = T\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 2}}));
    EXPECT_EQ(type_errors("fn h<T>() {\n    T()\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 2}}));
    EXPECT_EQ(type_errors("fn h<T>() {\n    print(T)\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 2}}));
}

TEST(AnalysisGenerics, AMemberOfAGenericParameterNoConstraintGivesIsNX0301) {
    for (const std::string_view statement : {"_ = T.zzz", "T.zzz(1)", "_ = T.zzz.more"}) {
        SCOPED_TRACE(statement);
        EXPECT_EQ(type_errors(std::format("fn h<T>() {{\n    {}\n}}\n", statement)),
                  (std::vector<Reported>{{"NX0301", "main", 2}}));
    }
}

// The static method of an impl for one instance is not a member of the bare generic type (S6): it
// is NX0301 there.
TEST(AnalysisGenerics, AStaticMemberOfAGenericImplIsNotOfTheBareType) {
    const std::string declarations{"interface I { static fn extra() -> u8 }\n"
                                   "struct S<T> {}\n"
                                   "impl I for S<u8> {\n"
                                   "    static fn extra() -> u8 { return 0 }\n"
                                   "}\n"};
    for (const std::string_view statement : {"let v: u8 = S.extra()", "_ = S.extra"}) {
        SCOPED_TRACE(statement);
        const Typed typed = type_check(
            {{.path = "main",
              .text = std::format("{}fn f() {{\n    {}\n}}\n", declarations, statement)}});
        EXPECT_EQ(reported(typed), (std::vector<Reported>{{"NX0301", "main", 7}}));
    }
}

TEST(AnalysisGenerics, AMemberFromAnArrayImplIsFoundOnThatArrayOnly) {
    const std::string declarations{"interface I { fn m() }\n"
                                   "impl I for [u8; 2] {\n    fn m() {}\n}\n"};
    expect_clean(declarations + "fn f(a: [u8; 2]) {\n    a.m()\n}\n");
    const Typed other =
        type_check({{.path = "main", .text = declarations + "fn f(a: [u8; 3]) {\n    a.m()\n}\n"}});
    EXPECT_EQ(reported(other), (std::vector<Reported>{{"NX0301", "main", 6}}));
}

TEST(AnalysisGenerics, AMemberAfterACaseIsAnUnknownMember) {
    const std::string declarations{"enum E { bad, worse(u8) }\n"
                                   "interface I { fn show() -> u8 }\n"
                                   "impl I for E {\n    fn show() -> u8 { return 0 }\n}\n"
                                   "type F = E\n"};
    expect_rows(
        {
            {.statements = "_ = E.bad.zzz", .code = "NX0301"},
            {.statements = "E.bad.zzz()", .code = "NX0301"},
            {.statements = "let e: u8 = E.bad.zzz", .code = "NX0301"},
            {.statements = "_ = F.bad.zzz", .code = "NX0301"},
            {.statements = "_ = E.bad.zzz.more", .code = "NX0301"},
            {.statements = "_ = E.worse.zzz", .code = "NX0401"},
            {.statements = "let v: u8 = E.bad.show()", .code = ""},
            {.statements = "let v: u8 = F.bad.show()", .code = ""},
            {.statements = "_ = E.bad.show(1)", .code = "NX0401"},
            {.statements = "_ = E.bad.show", .code = "NX0401"},
        },
        declarations);
}

constexpr std::string_view kMethods{"struct W {\n"
                                    "    x: u8\n"
                                    "    fn two<U>(take a: U, b: u8) -> U { return a }\n"
                                    "    static fn one<U>(take a: U) -> U { return a }\n"
                                    "}\n"
                                    "struct Box<K> {\n"
                                    "    v: K\n"
                                    "    fn put<U>(k: K, take u: U) -> U { return u }\n"
                                    "    static fn of<U>(k: K, take u: U) -> U { return u }\n"
                                    "    fn again(k: K) {\n"
                                    "        let n: u8 = self.put(k, 1)\n"
                                    "    }\n"
                                    "}\n"};

TEST(AnalysisGenerics, GenericMethodsInferAsFunctionsDo) {
    const std::string declarations = std::string{kMethods} + "fn w() -> W { return W { x: 1 } }\n";
    expect_rows(
        {
            {.statements = "let v: u16 = w().two(1, 2)", .code = ""},
            {.statements = "let a = w()\nlet v: u16 = a.two(1, 2)", .code = ""},
            {.statements = "let v: u16 = W.one(1)", .code = ""},
            {.statements = "let v = W.one(1)", .code = "NX0405"},
            {.statements = "let a = W { x: 1 }\nlet v = a.two(1, 2)", .code = "NX0405"},
            {.statements = "_ = w().two(1, true)", .code = "NX0401"},
            {.statements = "_ = w().two(1, Point { x: 1 })", .code = "NX0401"},
            {.statements = "_ = w().two(1)", .code = "NX0401"},
            {.statements = "_ = W.one(W { x: true })", .code = "NX0401"},
        },
        declarations + "struct Point { x: u8 }\n");
}

// The receiver fixes the arguments of its type, so only the method's own are inferred; a static
// call infers both.
TEST(AnalysisGenerics, TheReceiverFixesTheOwnerAndTheCallItsOwn) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::string{kMethods} + "fn f(b: Box<u8>) {\n"
                                                     "    let x: u16 = b.put(true, 2)\n"
                                                     "    let y: u16 = Box.of(true, 2)\n"
                                                     "}\n"}});
    EXPECT_EQ(reported(typed), (std::vector<Reported>{{"NX0401", "main", 15}}));
}

TEST(AnalysisGenerics, AViewParameterTakesItsElementFromAnOwner) {
    const std::string declarations{"fn first<T>(v: View<T>, take x: T) -> T { return x }\n"
                                   "fn pair<T>(x: T) -> [T; 2] { return pair(x) }\n"};
    EXPECT_EQ(type_errors(declarations + "fn f(b: Buffer<u8>, a: [u8; 4]) {\n"
                                         "    let x: u8 = first(b, 1)\n"
                                         "    let y: u8 = first(a, 1)\n"
                                         "    let v: View<u8> = pair(1)\n"
                                         "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(declarations + "fn f(b: Buffer<u8>, n: usize) {\n"
                                         "    _ = first(b, n)\n"
                                         "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 4}}));
    // A parameter that is bound to a view is not written as one, so an owner forms none there (a
    // view type argument is NX0602).
    EXPECT_EQ(type_errors("fn both<T>(a: T, b: T) {}\n"
                          "fn f(v: View<u8>, a: [u8; 4], w: [u16; 4]) {\n"
                          "    both(v, a)\n"
                          "    both(v, w)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 3}, {"NX0401", "main", 4}}));
}

TEST(AnalysisGenerics, AGenericBodyCallsItselfAndOthers) {
    EXPECT_EQ(type_errors("fn id<T>(take x: T) -> T { return x }\n"
                          "fn f<T>(x: T, n: u8) -> T {\n"
                          "    let a: T = id(x)\n"
                          "    let b: u8 = f(n, n)\n"
                          "    return f(a, b)\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn pick<T>(take a: T, b: T) -> T { return a }\n"
                          "fn f<U>(x: U, n: u8) {\n"
                          "    _ = pick(x, n)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 3}}));
}

// A generic function that throws gives a Result of its type.
TEST(AnalysisGenerics, AThrowingGenericFunctionGivesAResult) {
    const std::string declarations{"enum E { bad }\n"
                                   "fn risky<T>(take x: T) -> T throws(E) { return x }\n"
                                   "fn sink(r: Result<u8, E>) {}\n"};
    expect_rows(
        {
            {.statements = "sink(risky(1))", .code = ""},
            {.statements = "let r: Result<u8, E> = risky(1)\n_ = r", .code = ""},
            {.statements = "let r = risky(1)", .code = "NX0405"},
            {.statements = "let r: u8 = risky(1)", .code = "NX0401"},
        },
        declarations);
}

// A static call through a constraint takes what nothing else fixes from what is expected of the
// call around it, as a call of a generic function does, and so does an instance call.
constexpr std::string_view kMakers{"enum E { bad }\n"
                                   "interface I {\n"
                                   "    static fn make<U>() -> U\n"
                                   "    static fn of<U>(n: usize, take u: U) -> U\n"
                                   "    static fn try_make<U>() -> U throws(E)\n"
                                   "    fn get<U>() -> U\n"
                                   "}\n"
                                   "interface J { static fn make<U>() -> U }\n"
                                   "struct P { a: u8 }\n"
                                   "fn wrap<A>(take a: A) -> A { return a }\n"};

TEST(AnalysisGenerics, AStaticCallThroughAConstraintIsAGenericSource) {
    for (const std::string_view function : {
             "fn f<T: I>() -> u8 { return wrap(T.make()) }\n",
             "fn f<T: I>() -> u8 { return wrap(wrap(T.make())) }\n",
             "fn f<T: I>() -> u8 { return wrap((T.make)()) }\n",
             "fn f<T: I>(x: T) -> u8 { return wrap(x.get()) }\n",
             "fn f<T: I>() -> [u8; 1] { return wrap([T.make()]) }\n",
             "fn f<T: I>() -> P { return wrap(P { a: T.make() }) }\n",
             "fn f<T: I>() -> Option<u8> { return wrap(.some(T.make())) }\n",
             "fn f<T: I>() -> u8 { return wrap(T.of(1, 2)) }\n",
             "fn f<T: I>() -> u8 { return wrap(T.of(1, 2)) + 1 }\n",
             "fn f<T: I>() -> u8 throws(E) { return wrap(T.try_make()?) }\n",
             "fn f<T: I>() -> u8 { return wrap(T.try_make() catch 0) }\n",
             "fn f<T: I + J>() -> u8 { return wrap(T.make()) }\n",
             "struct B<T: I> {\n    static fn k() -> u8 { return wrap(T.make()) }\n}\n",
         }) {
        SCOPED_TRACE(function);
        EXPECT_EQ(type_errors(std::string{kMakers} + std::string{function}),
                  std::vector<Reported>{});
    }
}

// What nothing fixes is still said once, and so is a name that two constraints disagree about.
TEST(AnalysisGenerics, AStaticCallThroughAConstraintThatNothingFixesIsOneDiagnostic) {
    for (const std::string_view function : {
             "fn f<T: I>() { let x = T.make() }\n",
             "fn f<T: I>() { let x = wrap(T.make()) }\n",
             "fn f<T: I>(x: T) { let y = wrap(x.get()) }\n",
         }) {
        SCOPED_TRACE(function);
        EXPECT_EQ(type_errors(std::string{kMakers} + std::string{function}),
                  (std::vector<Reported>{{"NX0405", "main", 11}}));
    }
    EXPECT_EQ(type_errors(std::string{kMakers} +
                          "interface K { static fn make() -> u8 }\n"
                          "fn f<T: I + K>() -> u8 { return wrap(T.make()) }\n"),
              (std::vector<Reported>{{"NX0401", "main", 12}}));
}

TEST(AnalysisGenerics, EveryArgumentOfAGenericCallHasItsType) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "fn pick<T>(take a: T, b: T) -> T { return a }\n"
                  "fn f() {\n    let y: u8 = pick((1), 1 + 2)\n    _ = pick(3, 4, 5)\n}\n"}});
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const auto& expressions = typed.analysis.modules.front().expressions;
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        const nex::Span at = tree.span(tree.expr(nex::ExprId{.index = index}).span);
        const std::string_view text =
            typed.checked.map.text(at.file).value_or("").substr(at.begin, at.end - at.begin);
        // The callee of a function has a target and no type.
        if (text == "pick") {
            continue;
        }
        const std::optional<nex::analysis::ExprInfo>& info = expressions[index];
        ASSERT_TRUE(info) << text;
        const TypeKind kind = typed.analysis.types.get(info->type).kind;
        if (text == "1 + 2" || text == "(1)" || text == "pick((1), 1 + 2)") {
            EXPECT_EQ(kind, TypeKind::u8) << text;
        }
    }
}

// ----- Arrays, arms and arguments that need one type, in either order -----

constexpr std::string_view kSources{"enum E { a, b }\n"
                                    "type O = Option<u8>\n"
                                    "type P = O\n"
                                    "type R = Result<u8, E>\n"
                                    "type Q = R\n"
                                    "fn pick<T>(take a: T, b: T) -> T { return a }\n"};

// The two values as the elements of an array, the arms of a match and the arguments of pick, in
// both orders, each as the initializer of what the text before them binds.
[[nodiscard]] std::vector<std::string>
one_type_forms(std::string_view binder, std::string_view first, std::string_view second) {
    std::vector<std::string> forms;
    for (const bool reversed : {false, true}) {
        const std::string_view left = reversed ? second : first;
        const std::string_view right = reversed ? first : second;
        // What is bound is used, so that one of a Result type is not dropped.
        const std::string_view used = binder == "_" ? "" : "\n_ = x";
        forms.push_back(std::format("{} = [{}, {}]{}", binder, left, right, used));
        forms.push_back(std::format("let e: E = .a\n{} = match e {{ .a => {}, .b => {} }}{}",
                                    binder, left, right, used));
        forms.push_back(std::format("{} = pick({}, {}){}", binder, left, right, used));
    }
    return forms;
}

void expect_forms(std::string_view binder, std::string_view first, std::string_view second,
                  const std::vector<std::string>& codes) {
    for (const std::string& statements : one_type_forms(binder, first, second)) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(codes_in_body(kSources, statements), codes);
    }
}

// An alias before a case gives its type arguments, so the case needs no context.
TEST(AnalysisGenerics, ACaseThatAnAliasQualifiesNeedsNoContext) {
    const std::vector<std::pair<std::string_view, std::string_view>> pairs{
        {".some(1)", "O.none"}, {".some(1)", "P.none"},      {".some(1)", "O.some(2)"},
        {".none", "O.some(1)"}, {".ok(1)", "R.err(.a)"},     {".err(.a)", "Q.ok(1)"},
        {".ok(1)", "R.ok(2)"},  {"Option.none", "P.some(1)"}};
    for (const auto& [first, second] : pairs) {
        expect_forms("let x", first, second, {});
    }
}

// Where literals alone fix a type argument, a binding with no annotation has no type to take,
// whatever else needs one from the context.
TEST(AnalysisGenerics, LiteralsAloneFixNoTypeOfABinding) {
    const std::vector<std::pair<std::string_view, std::string_view>> pairs{
        {"Option.some(1)", "Option.none"},
        {"Option.some(1.5)", "Option.none"},
        {".some(1)", "Option.some(2)"},
        {".none", "Option.some(1)"},
        {"[Option.some(1)]", "[Option.none]"},
        {"pick(Option.none, Option.some(1))", "Option.none"}};
    for (const auto& [first, second] : pairs) {
        expect_forms("let x", first, second, {"NX0405"});
        // Where nothing is bound, a literal takes its default.
        expect_forms("_", first, second, {});
    }
    // A typed value anywhere gives the type, in every order.
    for (const std::string_view statements :
         {"let x = [Option.some(1), Option.none, Option.some(u8(2))]",
          "let x = [Option.some(u8(2)), Option.none, Option.some(1)]",
          "let x = [Option.none, Option.some(1), Option.some(u8(2))]",
          "let x = pick(pick(Option.none, Option.some(1)), Option.some(u8(1)))",
          "let x: Option<u8> = pick(Option.none, Option.some(1))"}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(codes_in_body(kSources, statements), std::vector<std::string>{});
    }
    expect_forms("let x", "Option.some(u8(1))", "Option.none", {});
}

// Where nothing is bound, what puts a literal into a type of its own takes the default, as a
// literal does: no element is asked for an integer that it is not.
TEST(AnalysisGenerics, AWrappedLiteralIsNotAskedToBeAScalar) {
    constexpr std::string_view kDecls{"fn wrap<T>(x: T) -> Option<T> { return .some(x) }\n"
                                      "fn pick<T>(take a: T, b: T) -> T { return a }\n"
                                      "fn len<T>(x: Option<T>) -> T { return len(x) }\n"
                                      "enum E { bad }\n"
                                      "fn low<T>(take x: T) -> T throws(E) { return x }\n"
                                      "const o = Option.some(1)\n"};
    for (const std::string_view statements :
         {"_ = [Option.some(1), Option.some(2)]", "_ = [wrap(1), wrap(2)]", "_ = [wrap(1)]",
          "_ = [Option.some(1), Option.some(18446744073709551615)]",
          "_ = [Option.some(1.5), Option.some(2.5)]", "_ = [o, o]",
          "_ = pick([Option.some(1)], [Option.some(2)])", "_ = [[Option.some(1)], [o]]",
          "_ = [pick(Option.some(1), Option.some(2)), o]", "_ = [pick(1, 2), 18446744073709551615]",
          "_ = [len(o), 2]", "let c: bool = true\n_ = [low(1)? , 18446744073709551615]"}) {
        SCOPED_TRACE(statements);
        const std::vector<std::string> codes = codes_in_body(kDecls, statements);
        // ? has no error type to return in this body.
        const std::vector<std::string> expected = statements.contains('?')
                                                      ? std::vector<std::string>{"NX0502"}
                                                      : std::vector<std::string>{};
        EXPECT_EQ(codes, expected);
    }
    // Where something is bound, it has no type of its own.
    for (const std::string_view statements :
         {"let x = [Option.some(1), Option.some(2)]", "let x = [wrap(1)]", "let x = [o, o]"}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(codes_in_body(kDecls, statements), std::vector<std::string>{"NX0405"});
    }
}

// A constant of literals has no annotation to ask for, in either order, and what is made of it has
// a type: the one that it was given.
TEST(AnalysisGenerics, AConstantOfLiteralCasesIsTypedInEitherOrder) {
    for (const std::string_view value :
         {"[Option.some(1), Option.none]", "[Option.none, Option.some(1)]"}) {
        SCOPED_TRACE(value);
        EXPECT_EQ(
            codes_in_body(kSources, std::format("const c = {}\nlet y = c\nlet z = [c, c]", value)),
            std::vector<std::string>{});
        EXPECT_EQ(type_errors(std::format("const c = {}\nfn f() {{ let y = c }}\n", value)),
                  std::vector<Reported>{});
    }
    // An untyped constant is still as a literal.
    EXPECT_EQ(codes_in_body(kSources, "const c = Option.some(1)\nlet y = c"),
              std::vector<std::string>{"NX0405"});
    EXPECT_EQ(codes_in_body(kSources, "const c = 1\nlet y = [c]"),
              std::vector<std::string>{"NX0405"});
}

// The calls of one method on receivers of two types start from two states, one of which binds the
// parameter of the struct to itself: what is found for a state is then kept for each apart.
TEST(AnalysisGenerics, AReceiverOfTheOwnTypeIsInferredApartFromAnInstance) {
    constexpr std::string_view kInside{"struct Box<T> {\n"
                                       "    fn join<U>(x: Result<T, U>) {}\n"
                                       "    fn f() { self.join(.ok(1)) }\n"
                                       "}\n"};
    constexpr std::string_view kOutside{"fn g(b: Box<u8>) { b.join(.ok(1)) }\n"};
    // Nothing fixes U in either call.
    EXPECT_EQ(type_errors(std::format("{}{}", kInside, kOutside)),
              (std::vector<Reported>{{.code = "NX0405", .module = "main", .line = 3},
                                     {.code = "NX0401", .module = "main", .line = 3},
                                     {.code = "NX0405", .module = "main", .line = 5}}));
    EXPECT_EQ(type_errors(std::format("{}{}", kOutside, kInside)),
              (std::vector<Reported>{{.code = "NX0405", .module = "main", .line = 1},
                                     {.code = "NX0405", .module = "main", .line = 4},
                                     {.code = "NX0401", .module = "main", .line = 4}}));
}

// Every diagnostic says that it expected the type and found it, where both are cut to the same
// text.
void expect_both_spelled(const Typed& typed, std::string spelled) {
    spelled.resize(nex::analysis::kMaxSpelledLength - 3);
    spelled += "...";
    const std::string message = std::format("expected `{0}`, found `{0}`", spelled);
    for (const nex::Diagnostic& diagnostic : typed.analysis.diagnostics) {
        EXPECT_EQ(diagnostic.message, message);
    }
}

// The first let of the program, which has three annotated ones, records the type of its
// annotation for the call that it takes.
void expect_the_written_type_of_the_first_let(const Typed& typed) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const nex::analysis::ModuleTypes& tables = typed.analysis.modules.front();
    std::size_t lets = 0;
    for (const auto& [site, written] : tables.bindings) {
        const auto* stmt = std::get_if<nex::StmtId>(&site);
        if (stmt == nullptr || lets++ > 0) {
            continue;
        }
        const auto* let = std::get_if<nex::Binding>(&tree.stmt(*stmt).data);
        ASSERT_NE(let, nullptr);
        const auto& init = tables.expressions[let->init.index];
        EXPECT_EQ(init.transform([](const nex::analysis::ExprInfo& info) { return info.type; }),
                  written);
    }
    EXPECT_EQ(lets, 3U);
}

// Instances with many arguments: the one that a call makes is the type that is written out, and
// two that differ in one argument, past the first 256, are two types.
TEST(AnalysisGenerics, AnInstanceMadeByACallIsTheTypeWrittenOut) {
    constexpr std::size_t kParameters = 300;
    constexpr std::size_t kOther = 257;
    std::string a;
    std::string b;
    std::string bytes;
    std::string other;
    for (std::size_t at = 0; at < kParameters; ++at) {
        const std::string_view comma = at == 0 ? "" : ", ";
        const std::string_view element = at == 0 ? "[u8; 3]" : "u8";
        std::format_to(std::back_inserter(a), "{}A{}", comma, at);
        std::format_to(std::back_inserter(b), "{}B{}", comma, at);
        std::format_to(std::back_inserter(bytes), "{}{}", comma, element);
        std::format_to(std::back_inserter(other), "{}{}", comma, at == kOther ? "i32" : element);
    }
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("struct Many<{0}> {{}}\n"
                                         "fn first<{0}>(x: A0) -> Many<{0}> {{ return first(x) }}\n"
                                         "fn take<{1}>(m: Many<{1}>) -> Many<{1}> {{ return m }}\n"
                                         "type Other = Many<{3}>\n"
                                         "fn g(x: [u8; 3]) {{\n"
                                         "    let m: Many<{2}> = take(first(x))\n"
                                         "    let n: Other = m\n"
                                         "    let k: Other = take(m)\n"
                                         "}}\n",
                                         a, b, bytes, other)}});
    EXPECT_EQ(reported(typed),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 7},
                                     {.code = "NX0401", .module = "main", .line = 8}}));
    // The two types differ past the cut, so both are spelled alike.
    expect_both_spelled(typed, std::format("Many<{}>", bytes));
    // Where every argument is known, the type of a call is the very one of the annotation.
    expect_the_written_type_of_the_first_let(typed);
}

// The bindings of an argument are merged into those of the expected result and of the arguments
// before it, over lists of more than one node: an argument replaces what the expected result alone
// gave, and two arguments that disagree at one place do not go together.
TEST(AnalysisGenerics, BindingsOfManyParametersAreMergedByTheirPlaces) {
    constexpr std::size_t kParameters = 40;
    const auto list = [](std::string_view name) {
        std::string text;
        for (std::size_t at = 0; at < kParameters; ++at) {
            std::format_to(std::back_inserter(text), "{}{}{}", at == 0 ? "" : ", ", name, at);
        }
        return text;
    };
    const auto bytes_but = [](std::size_t other, std::string_view type) {
        std::string text;
        for (std::size_t at = 0; at < kParameters; ++at) {
            text += at == 0 ? "" : ", ";
            text += at == other ? type : "u8";
        }
        return text;
    };
    EXPECT_EQ(
        type_errors(std::format(
            "struct Many<{0}> {{}}\n"
            "fn keep<{0}>(m: Many<{0}>) -> Many<{0}> {{ return keep(m) }}\n"
            "fn both<{0}>(m: Many<{0}>, n: Many<{0}>) -> Many<{0}> {{ return both(m, n) }}\n"
            "fn f(x: Many<{1}>, y: Many<{2}>) {{\n"
            "    let a: Many<{3}> = keep(x)\n"
            "    _ = both(x, y)\n"
            "    let b: Many<{1}> = both(x, x)\n"
            "}}\n",
            list("T"), bytes_but(kParameters, "u8"), bytes_but(20, "i32"), bytes_but(33, "u16"))),
        (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 5},
                               {.code = "NX0401", .module = "main", .line = 6}}));
}

}  // namespace
