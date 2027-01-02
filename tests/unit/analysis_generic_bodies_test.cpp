// What a generic body may do with a value of a type parameter (slice 6 spec, Inside a generic
// body).
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::GenericUse;

[[nodiscard]] std::vector<Reported> one_in_main(std::string_view code, std::uint64_t line) {
    return {Reported{.code = std::string{code}, .module = "main", .line = line}};
}

[[nodiscard]] std::vector<Reported> in_main(std::string_view code,
                                            std::initializer_list<std::uint64_t> lines) {
    std::vector<Reported> found;
    for (const std::uint64_t line : lines) {
        found.push_back(Reported{.code = std::string{code}, .module = "main", .line = line});
    }
    return found;
}

// G2: Ordered gives the four order comparisons, not == or !=, and no arithmetic.
TEST(AnalysisGenericBodies, OrderedGivesTheFourComparisons) {
    EXPECT_EQ(type_errors("fn f<T: Ordered>(a: T, b: T) {\n"
                          "    _ = a < b\n"
                          "    _ = a >= b\n"
                          "    _ = a == b\n"
                          "    _ = a + b\n"
                          "}\n"),
              in_main("NX0404", {4, 5}));
    EXPECT_EQ(type_errors("fn f<T: Ordered>(a: T, b: T) {\n"
                          "    _ = a <= b\n"
                          "    _ = a > b\n"
                          "    if a < b {\n"
                          "    }\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn f<T: Ordered>(a: T, b: T) {\n"
                          "    _ = a != b\n"
                          "}\n"),
              one_in_main("NX0404", 2));
}

// Two type parameters, or a parameter and a number, are two different types; a parameter that is
// not Ordered has no comparison at all.
TEST(AnalysisGenericBodies, OrderedComparesOneTypeOnly) {
    EXPECT_EQ(type_errors("fn f<T: Ordered, U: Ordered>(a: T, b: U) {\n"
                          "    _ = a < b\n"
                          "}\n"),
              one_in_main("NX0401", 2));
    EXPECT_EQ(type_errors("fn f<T: Ordered, U>(a: T, b: U) {\n"
                          "    _ = a < b\n"
                          "}\n"),
              one_in_main("NX0404", 2));
    EXPECT_EQ(type_errors("fn f<T: Copy>(a: T, b: T) {\n"
                          "    _ = a < b\n"
                          "}\n"),
              one_in_main("NX0404", 2));
}

TEST(AnalysisGenericBodies, WhatNoConstraintJustifiesIsNX0404) {
    EXPECT_EQ(type_errors("fn g<T>(a: T, b: T) {\n"
                          "    _ = a < b\n"
                          "    if a {\n"
                          "    }\n"
                          "    print(a)\n"
                          "    _ = u32(a)\n"
                          "    for i in a..b {\n"
                          "    }\n"
                          "    _ = -a\n"
                          "    _ = !a\n"
                          "    _ = a && true\n"
                          "    _ = a + 1\n"
                          "    var c = a\n"
                          "    c += b\n"
                          "    _ = a[0]\n"
                          "}\n"),
              in_main("NX0404", {2, 3, 5, 6, 7, 9, 10, 11, 12, 14, 15}));
}

// A value that no constraint justifies is typed as it is: it has its own type, so what is built
// from it is checked as for any other.
TEST(AnalysisGenericBodies, AValueOfAParameterKeepsItsType) {
    EXPECT_EQ(type_errors("fn g<T>(take a: T) -> T {\n"
                          "    let b = a\n"
                          "    return b\n"
                          "}\n"
                          "fn h<T, U>(take a: T) -> U {\n"
                          "    return a\n"
                          "}\n"),
              one_in_main("NX0504", 6));
}

TEST(AnalysisGenericBodies, ReturningAReadPartNeedsCopy) {
    EXPECT_EQ(type_errors("fn id<T>(x: T) -> T {\n    return x\n}\n"), one_in_main("NX0404", 2));
    EXPECT_EQ(type_errors("fn id<T: Copy>(x: T) -> T {\n    return x\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn id<T>(take x: T) -> T {\n    return x\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("struct Box<T> {\n"
                          "    v: T\n"
                          "    fn get() -> T {\n"
                          "        return self.v\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0404", 4));
    // An edit parameter, a part of one, and a field that is named bare, read as well.
    EXPECT_EQ(type_errors("struct Box<T> {\n"
                          "    v: T\n"
                          "    fn get() -> T {\n"
                          "        return v\n"
                          "    }\n"
                          "    fn put(edit b: Box<T>) -> T {\n"
                          "        return b.v\n"
                          "    }\n"
                          "}\n"
                          "fn first<T>(b: View<T>) -> T {\n"
                          "    return b[0]\n"
                          "}\n"),
              in_main("NX0404", {4, 7, 11}));
    // A take receiver and a take parameter own what they hold.
    EXPECT_EQ(type_errors("struct Box<T> {\n"
                          "    v: T\n"
                          "    take fn into() -> T {\n"
                          "        return self.v\n"
                          "    }\n"
                          "}\n"
                          "fn out<T>(take b: Box<T>) -> T {\n"
                          "    return b.v\n"
                          "}\n"),
              std::vector<Reported>{});
}

// A match arm and a catch fallback pass the place in them on, so a returned one needs what a
// return of the place itself needs, at each position that is at fault.
TEST(AnalysisGenericBodies, AReturnedMatchArmThatIsAReadPartNeedsCopy) {
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "fn keep<T>(x: T, c: C) -> T {\n"
                          "    return match c {\n"
                          "        .a => x,\n"
                          "        .b => x,\n"
                          "    }\n"
                          "}\n"),
              in_main("NX0404", {4, 5}));
    // Parentheses, a match in a match, and an arm that owns what it yields.
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "fn f<T>(x: T, y: T, take z: T, c: C) -> T {\n"
                          "    return (match c {\n"
                          "        .a => ((x)),\n"
                          "        .b => (match c {\n"
                          "            .a => y,\n"
                          "            .b => z,\n"
                          "        }),\n"
                          "    })\n"
                          "}\n"),
              in_main("NX0404", {4, 6}));
    // The expression of an expression body is a returned value.
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "fn f<T>(x: T, take z: T, c: C) -> T => match c { .a => z, .b => x }\n"),
              one_in_main("NX0404", 2));
}

TEST(AnalysisGenericBodies, AReturnedMatchThatOwnsWhatItYieldsIsAccepted) {
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "fn taken<T>(take x: T, take y: T, c: C) -> T {\n"
                          "    return match c { .a => x, .b => y }\n"
                          "}\n"
                          "fn copied<T: Copy>(x: T, y: T, c: C) -> T {\n"
                          "    return match c { .a => x, .b => y }\n"
                          "}\n"
                          "fn local<T>(take x: T, take y: T, c: C) -> T {\n"
                          "    let kept: T = y\n"
                          "    return match c { .a => taken(take x, take kept, c), .b => kept }\n"
                          "}\n"),
              std::vector<Reported>{});
    // An arm that is in error is said where it is, and not again.
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "fn f<T>(x: T, take z: T, c: C) -> T {\n"
                          "    return match c { .a => x.nope, .b => z }\n"
                          "}\n"),
              one_in_main("NX0301", 3));
    // Nor is an arm of another type parameter: the mismatch is all there is to say.
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "fn f<T, V: Copy>(y: V, take z: T, c: C) -> T {\n"
                          "    return match c { .a => z, .b => y }\n"
                          "}\n"),
              one_in_main("NX0401", 3));
}

// A part of a place, and a part of what a match or a catch passes on, are parts all the same.
TEST(AnalysisGenericBodies, APartThatAReturnedPositionPassesOnNeedsCopy) {
    EXPECT_EQ(type_errors("enum C { a, b }\n"
                          "struct Box<T> {\n"
                          "    v: T\n"
                          "    w: T\n"
                          "    fn pick(c: C) -> T {\n"
                          "        return match c {\n"
                          "            .a => self.v,\n"
                          "            .b => w,\n"
                          "        }\n"
                          "    }\n"
                          "    take fn into(c: C) -> T {\n"
                          "        return match c { .a => self.v, .b => w }\n"
                          "    }\n"
                          "}\n"
                          "fn parts<T>(b: Box<T>, s: View<T>, c: C) -> T {\n"
                          "    return match c {\n"
                          "        .a => b.v,\n"
                          "        .b => s[0],\n"
                          "    }\n"
                          "}\n"
                          "fn member<T>(p: Box<T>, take q: Box<T>, c: C) -> T {\n"
                          "    return (match c { .a => p, .b => q }).v\n"
                          "}\n"
                          "fn element<T>(take p: [T; 1], q: [T; 1], c: C) -> T {\n"
                          "    return (match c { .a => p, .b => q })[0]\n"
                          "}\n"),
              in_main("NX0404", {7, 8, 17, 18, 22, 25}));
}

TEST(AnalysisGenericBodies, AReturnedCatchFallbackThatIsAReadPartNeedsCopy) {
    constexpr std::string_view kE{"enum E { bad }\n"
                                  "enum C { a, b }\n"};
    EXPECT_EQ(type_errors(std::string{kE} + "fn f<T>(take r: Result<T, E>, x: T) -> T {\n"
                                            "    return r catch x\n"
                                            "}\n"
                                            "fn g<T>(take r: Result<T, E>, x: T, take z: T,\n"
                                            "        c: C) -> T {\n"
                                            "    return (r catch match c {\n"
                                            "        .a => z,\n"
                                            "        .b => x,\n"
                                            "    })\n"
                                            "}\n"
                                            "fn h<T>(take r: Result<T, E>, x: T, c: C) -> T {\n"
                                            "    return match c {\n"
                                            "        .a => r catch x,\n"
                                            "        .b => r catch x,\n"
                                            "    }\n"
                                            "}\n"),
              in_main("NX0404", {4, 10, 15, 16}));
    EXPECT_EQ(type_errors(std::string{kE} + "fn f<T>(take r: Result<T, E>, take x: T) -> T {\n"
                                            "    return r catch x\n"
                                            "}\n"
                                            "fn g<T: Copy>(r: Result<T, E>, x: T) -> T {\n"
                                            "    return r catch x\n"
                                            "}\n"),
              std::vector<Reported>{});
    // A block handler yields nothing: what it returns is checked at its own return.
    EXPECT_EQ(type_errors(std::string{kE} + "fn f<T>(take r: Result<T, E>, x: T) -> T {\n"
                                            "    return r catch {\n"
                                            "        return x\n"
                                            "    }\n"
                                            "}\n"),
              one_in_main("NX0404", 5));
}

// ?, the operand of a catch, the binding of a payload and throw each move by themselves, which the
// ownership checker rejects (NX0211, NX0210). A return of what they give is not a return of a place
// (slice 6 spec: every other move of a T is left to slice 8).
TEST(AnalysisGenericBodies, AMoveThatIsNotTheReturnItselfIsLeftToTheOwnershipChecker) {
    EXPECT_EQ(type_errors("enum E { bad }\n"
                          "fn question<T>(r: Result<T, E>) -> T throws(E) {\n"
                          "    return r?\n"
                          "}\n"
                          "fn operand<T>(r: Result<T, E>, take z: T) -> T {\n"
                          "    return r catch z\n"
                          "}\n"
                          "fn payload<T>(o: Option<T>, take z: T) -> T {\n"
                          "    return match o { .some(v) => v, .none => z }\n"
                          "}\n"
                          "fn thrown<T>(x: T) throws(T) {\n"
                          "    throw x\n"
                          "}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericBodies, GetNeedsACopyElement) {
    EXPECT_EQ(type_errors("fn g<T>(b: Vec<T>) {\n    _ = b.get(0)\n}\n"), one_in_main("NX0401", 2));
    EXPECT_EQ(type_errors("fn g<T: Copy>(b: Vec<T>) {\n    _ = b.get(0)\n}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericBodies, ASpreadNeedsCopyElements) {
    EXPECT_EQ(type_errors("fn g<T>(a: [T; 1]) {\n    _ = [..a]\n}\n"), one_in_main("NX0401", 2));
    EXPECT_EQ(type_errors("fn g<T: Copy>(a: [T; 1]) {\n    _ = [..a]\n}\n"),
              std::vector<Reported>{});
}

// A spread whose elements are solved after it is typed, by another argument of the call.
TEST(AnalysisGenericBodies, ASpreadOfElementsSolvedLaterNeedsCopy) {
    constexpr std::string_view kDeclarations{"fn same<U>() -> [U; 1] { return same() }\n"
                                             "fn one<U>() -> U { return one() }\n"
                                             "fn arrays<T>(take a: [T; 1], take x: T) {}\n"
                                             "fn options<T>(take a: [Option<T>; 1], take x: T) {}\n"
                                             "fn two<T>(take a: [T; 2], take x: T) {}\n"};
    for (const std::string_view call :
         {"arrays([..same()], x)", "arrays([..[one()]], x)", "options([..[.none]], x)",
          "options([..[Option.some(one())]], x)", "two([x, ..same()], x)",
          "two([..same(), ..same()], x)"}) {
        SCOPED_TRACE(call);
        EXPECT_EQ(
            type_errors(std::format("{}fn f(take x: u8) {{\n    {}\n}}\n", kDeclarations, call)),
            std::vector<Reported>{});
        // A String is not Copy, so its last argument is written `take x`.
        std::string taken{call};
        taken.insert(taken.rfind("x)"), "take ");
        const Typed typed =
            type_check({{.path = "main",
                         .text = std::format("{}fn f(take x: String) {{\n    {}\n}}\n",
                                             kDeclarations, taken)}});
        const std::size_t spreads = call.starts_with("two([..") ? 2U : 1U;
        ASSERT_EQ(typed.analysis.diagnostics.size(), spreads);
        for (const auto& diagnostic : typed.analysis.diagnostics) {
            EXPECT_TRUE(diagnostic.message.starts_with("a spread needs `Copy` elements"))
                << diagnostic.message;
        }
    }
}

TEST(AnalysisGenericBodies, MembersComeFromTheConstraints) {
    constexpr std::string_view kA{"interface A { fn m() -> u8 }\n"};
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) -> u8 {{\n    return x.m()\n}}\n", kA)),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) {{\n    _ = x.n()\n}}\n", kA)),
              one_in_main("NX0301", 3));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) {{\n    _ = x.v\n}}\n", kA)),
              one_in_main("NX0301", 3));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) {{\n    _ = T.zzz\n}}\n", kA)),
              one_in_main("NX0301", 3));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) {{\n    T.zzz(1)\n}}\n", kA)),
              one_in_main("NX0301", 3));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) {{\n    _ = T.zzz.more\n}}\n", kA)),
              one_in_main("NX0301", 3));
    // A parameter with no constraint has no member, and a method is not a value.
    EXPECT_EQ(type_errors("fn g<T>(x: T) {\n    _ = x.m()\n}\n"), one_in_main("NX0301", 2));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>(x: T) {{\n    _ = x.m\n}}\n", kA)),
              one_in_main("NX0401", 3));
    // A static function is no instance method, and an instance method is no static one.
    EXPECT_EQ(type_errors("interface F { static fn create() -> u8 }\n"
                          "fn g<T: F>(x: T) {\n    _ = x.create()\n}\n"),
              one_in_main("NX0301", 3));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A>() {{\n    _ = T.m()\n}}\n", kA)),
              one_in_main("NX0301", 3));
}

TEST(AnalysisGenericBodies, TwoConstraintsWithOneNameDiffer) {
    constexpr std::string_view kBoth{"interface A { fn m() -> u8 }\n"
                                     "interface B { fn m() -> u16 }\n"};
    EXPECT_EQ(type_errors(std::format("{}fn g<T: A + B>(x: T) {{\n    _ = x.m()\n}}\n", kBoth)),
              one_in_main("NX0401", 4));
    // The same signature in both is one method.
    EXPECT_EQ(type_errors("interface A { fn m() -> u8 }\n"
                          "interface B { fn m() -> u8 }\n"
                          "fn g<T: A + B>(x: T) -> u8 {\n    return x.m()\n}\n"),
              std::vector<Reported>{});
    // A constraint written twice does not differ from itself.
    EXPECT_EQ(type_errors("interface A { fn m() -> u8 }\n"
                          "fn g<T: A + A>(x: T) -> u8 {\n    return x.m()\n}\n"),
              std::vector<Reported>{});
    // A static method and an instance method of one name are two methods, and the third constraint
    // differs from the first of its kind only.
    EXPECT_EQ(type_errors("interface A { fn m() -> u8 }\n"
                          "interface B { static fn m() -> u16 }\n"
                          "fn g<T: A + B>(x: T) {\n    let a: u8 = x.m()\n    let b: u16 = T.m()\n"
                          "    _ = a\n    _ = b\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("interface A { fn m() -> u8 }\n"
                          "interface B { fn m() -> u8 }\n"
                          "interface C { fn m() -> u16 }\n"
                          "fn g<T: A + B + C>(x: T) {\n    _ = x.m()\n}\n"),
              one_in_main("NX0401", 5));
}

// The diagnostics of a body that asks a T: A + B and the further constraints for many names, some
// of them given with two signatures. Line 8 has the head of g, and each call has its own line.
[[nodiscard]] std::vector<Reported> two_constraint_reports(std::string_view further) {
    return type_errors(std::format(
        "interface A {{ fn f() -> u8\n fn g() -> u8\n fn k() -> u8\n static fn s() -> u8 }}\n"
        "interface B {{ fn f() -> u16\n fn k() -> u16\n fn s() -> u16 }}\n"
        "fn g<T: A + B{}>(x: T) {{\n"
        "    _ = x.f()\n"
        "    _ = x.g()\n"
        "    _ = x.k()\n"
        "    _ = x.f()\n"
        "    _ = x.none()\n"
        "    _ = T.s()\n"
        "    _ = x.s()\n"
        "    _ = x.k()\n"
        "}}\n"
        "interface E0 {{}}\ninterface E1 {{}}\ninterface E2 {{}}\n"
        "interface E3 {{}}\ninterface E4 {{}}\ninterface E5 {{}}\n",
        further));
}

// A name is first looked for constraint by constraint, and from some cost on in one list of all the
// methods. The answers are the same: with the empty interfaces the list is made after the first
// name, and without them after the fourth.
TEST(AnalysisGenericBodies, TwoConstraintsAnswerTheSameHoweverANameIsLookedFor) {
    const std::vector<Reported> expected{{.code = "NX0401", .module = "main", .line = 9},
                                         {.code = "NX0401", .module = "main", .line = 11},
                                         {.code = "NX0401", .module = "main", .line = 12},
                                         {.code = "NX0301", .module = "main", .line = 13},
                                         {.code = "NX0401", .module = "main", .line = 16}};
    EXPECT_EQ(two_constraint_reports(""), expected);
    EXPECT_EQ(two_constraint_reports(" + E0 + E1 + E2 + E3 + E4 + E5"), expected);
}

TEST(AnalysisGenericBodies, StaticCallsNeedAnImplementation) {
    EXPECT_EQ(type_errors("interface F { static fn create() -> u8 }\n"
                          "fn g<T: F>() -> u8 {\n    return T.create()\n}\n"),
              std::vector<Reported>{});
    // The interface's own name implements nothing.
    EXPECT_EQ(type_errors("interface F { static fn create() -> u8 }\n"
                          "fn h() -> u8 {\n    return F.create()\n}\n"),
              one_in_main("NX0401", 3));
    EXPECT_EQ(type_errors("interface F { static fn create() -> u8 }\n"
                          "struct S: F {\n"
                          "    static fn create() -> u8 {\n        return 1\n    }\n"
                          "}\n"
                          "fn h() -> u8 {\n    return S.create()\n}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericBodies, ACallThroughAConstraintHandlesItsResult) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface C { fn close() throws(IoError) }\n"
                          "fn g<T: C>(x: T) {\n    x.close()\n}\n"),
              one_in_main("NX0501", 4));
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface C { fn close() throws(IoError) }\n"
                          "fn g<T: C>(x: T) throws(IoError) {\n    x.close()?\n}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericBodies, ABodyIsCheckedOnceWhateverCallsIt) {
    EXPECT_EQ(type_errors("fn lt<T>(take a: T, take b: T) -> bool {\n"
                          "    return a < b\n"
                          "}\n"
                          "struct P {}\n"
                          "fn c(a: u8, b: u8, x: u16, y: u16) {\n"
                          "    _ = lt(a, b)\n"
                          "    _ = lt(x, y)\n"
                          "    _ = lt(P {}, P {})\n"
                          "}\n"),
              one_in_main("NX0404", 2));
}

// An operation on a parameter is typed by what its constraints give, or reported.
TEST(AnalysisGenericBodies, AnOperationOnAParameterIsTypedByItsConstraints) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "interface A { fn m() -> u8 }\n"
                                             "fn f<T: A + Ordered + Copy>(a: T, b: T) -> u8 {\n"
                                             "    _ = a < b\n"
                                             "    return a.m()\n"
                                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
}

// The nested uses of a parameter: results, matches and catches take the code that they give a
// concrete type that they do not take.
TEST(AnalysisGenericBodies, QuestionCatchAndMatchKeepTheirCodes) {
    EXPECT_EQ(type_errors("fn f<T>(take x: T) -> T throws(E) {\n"
                          "    return x?\n"
                          "}\n"
                          "enum E { a }\n"),
              one_in_main("NX0502", 2));
    EXPECT_EQ(type_errors("fn f<T>(take x: T) {\n"
                          "    _ = x catch 0\n"
                          "}\n"),
              one_in_main("NX0401", 2));
    EXPECT_EQ(type_errors("fn f<T>(take x: T) {\n"
                          "    match x {\n"
                          "        _ => { }\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0401", 2));
    EXPECT_EQ(type_errors("fn f<T>(take x: Option<T>) {\n"
                          "    match x {\n"
                          "        .some(.a) => { }\n"
                          "        .none => { }\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0401", 3));
}

// A catch block whose success is T must give a value: T is never void.
TEST(AnalysisGenericBodies, ACatchBlockOfAParameterMustGiveAValue) {
    EXPECT_EQ(type_errors("fn make<T>(take r: Result<T, u8>) -> T {\n"
                          "    return r catch |e| {\n"
                          "        _ = e\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0401", 2));
}

// A length that reads a parameter has no value, and a constant of a generic enum that nothing
// fixes is NX0405 (it was left to this task by slice 5).
TEST(AnalysisGenericBodies, ALengthThatReadsAParameterIsDiagnosed) {
    EXPECT_EQ(type_errors("fn g<T>(a: [u8; T.size]) {\n    let x: bool = a[0]\n}\n"),
              one_in_main("NX0701", 1));
    EXPECT_EQ(type_errors("enum Gap<T> { g, held(T) }\n"
                          "fn f() {\n"
                          "    let a: [u8; Gap.g.value] = [1]\n"
                          "}\n"),
              one_in_main("NX0405", 3));
}

// generic_signature of an interface method: the arguments of a call through a constraint are
// checked against the parameters of the signature, and its own parameters are inferred.
TEST(AnalysisGenericBodies, TheArgumentsOfACallThroughAConstraintAreChecked) {
    constexpr std::string_view kI{"interface I {\n"
                                  "    fn add(x: u8) -> u8\n"
                                  "    fn pick<U>(take y: U) -> U\n"
                                  "}\n"};
    EXPECT_EQ(type_errors(std::format("{}fn g<T: I>(x: T) -> u8 {{\n"
                                      "    _ = x.pick(true)\n"
                                      "    let b: bool = x.pick(false)\n"
                                      "    return x.add(1)\n"
                                      "}}\n",
                                      kI)),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(std::format("{}fn g<T: I>(x: T) {{\n"
                                      "    _ = x.add(true)\n"
                                      "    _ = x.add()\n"
                                      "    let b: bool = x.add(1)\n"
                                      "}}\n",
                                      kI)),
              in_main("NX0401", {6, 7, 8}));
    EXPECT_EQ(type_errors(std::format("{}fn g<T: I>(x: T) {{\n"
                                      "    let b: u8 = x.pick(true)\n"
                                      "}}\n",
                                      kI)),
              one_in_main("NX0401", 6));
}

// S12: the use records the interface method, the receiver type and its own arguments.
TEST(AnalysisGenericBodies, ACallThroughAConstraintRecordsTheUse) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "interface I {\n"
                                             "    fn add(x: u8) -> u8\n"
                                             "    fn pick<U>(take y: U) -> U\n"
                                             "    static fn make() -> u8\n"
                                             "}\n"
                                             "fn g<T: I>(x: T) {\n"
                                             "    _ = x.add(1)\n"
                                             "    _ = x.pick(true)\n"
                                             "    _ = T.make()\n"
                                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    ASSERT_EQ(typed.analysis.modules.size(), 1U);
    const std::map<std::uint32_t, GenericUse>& uses = typed.analysis.modules[0].generic_uses;
    ASSERT_EQ(uses.size(), 3U);
    std::vector<std::string> found;
    for (const auto& [at, use] : uses) {
        const auto receiver = analysis_fixture::elements(typed.analysis.types, use.type_arguments);
        const auto own = analysis_fixture::elements(typed.analysis.types, use.arguments);
        found.push_back(std::format(
            "{} <{}> <{}>", nex::names::symbol(typed.checked.resolution, use.declaration).name,
            receiver.size() == 1 ? typed.analysis.types.spell(receiver[0], typed.checked.resolution)
                                 : std::string{"?"},
            own.size() == 1 ? typed.analysis.types.spell(own[0], typed.checked.resolution)
                            : std::string{}));
    }
    EXPECT_EQ(found, (std::vector<std::string>{"add <T> <>", "pick <T> <bool>", "make <T> <>"}));
}

// The default of a field of a generic struct is a body: the parameters of the struct are the names
// in it, and what its constraints give is all that they stand for. Checked once for the struct.
TEST(AnalysisGenericBodies, AFieldDefaultOfAGenericStructIsCheckedAgainstTheConstraints) {
    EXPECT_EQ(type_errors("interface Z { static fn zero() -> u8 }\n"
                          "struct W<T: Z> {\n"
                          "    n: bool = T.zero()\n"
                          "    m: bool = T.nope()\n"
                          "    k: u8 = T.zero()\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 3},
                                     {.code = "NX0301", .module = "main", .line = 4}}));
    // One report for the struct, whoever builds it.
    EXPECT_EQ(type_errors("interface Z { static fn zero() -> u8 }\n"
                          "struct W<T: Z> {\n"
                          "    m: u8 = T.nope()\n"
                          "}\n"
                          "fn f<U: Z, V: Z>(a: W<U>, b: W<V>) {}\n"),
              one_in_main("NX0301", 3));
}

// A literal names a struct: a type parameter is none (NX0407).
TEST(AnalysisGenericBodies, ALiteralOfAParameterIsNX0407) {
    EXPECT_EQ(type_errors("fn f<T>() {\n    _ = T { v: 1 }\n}\n"), one_in_main("NX0407", 2));
}

enum class Outcome : std::uint8_t { code, any_error, accepted };

// A program that could leave a graph open, and what type checking it gives.
struct OpenForm {
    std::string_view program;
    Outcome outcome{};
    std::string_view code;  // of Outcome::code
};

void expect_outcome(const OpenForm& row, const std::vector<Reported>& found) {
    if (row.outcome == Outcome::code) {
        EXPECT_TRUE(std::ranges::contains(found, row.code, &Reported::code));
    } else if (row.outcome == Outcome::any_error) {
        EXPECT_FALSE(found.empty());
    } else {
        EXPECT_EQ(found, std::vector<Reported>{});
    }
}

// Each graph of the program verifies in resolved mode.
void expect_resolved_graphs(const Typed& typed) {
    const nex::analysis::flow::GraphSet set = nex::analysis::flow::build_graphs(
        typed.checked.map, typed.checked.package, typed.checked.resolution, typed.analysis);
    for (const nex::analysis::flow::Graph& graph : set.graphs) {
        for (const nex::analysis::flow::Problem& problem : nex::analysis::flow::verify(
                 graph, typed.analysis.types, nex::analysis::flow::VerifyMode::resolved)) {
            ADD_FAILURE() << problem.message;
        }
    }
}

// The forms that could leave a graph open (ADR 0015): each is reported, or lowers to graphs that
// verify in resolved mode.
TEST(AnalysisGenericBodies, NoOpenFormReachesTheGraphs) {
    using enum Outcome;
    constexpr auto kRows = std::to_array<OpenForm>({
        {.program = "fn f<T>(x: T) {\n    _ = x == nothing()\n}\n",
         .outcome = code,
         .code = "NX0404"},
        {.program = "fn f(list: [u8; 2]) {\n    _ = list[nothing()]\n}\n",
         .outcome = any_error,
         .code = {}},
        {.program = "fn f() {\n    for i in 0..nothing() {\n    }\n}\n",
         .outcome = any_error,
         .code = {}},
        {.program = "fn f() {\n    var n: u8 = 0\n    n += nothing()\n}\n",
         .outcome = any_error,
         .code = {}},
        {.program = "fn f<T>(x: T) throws(u8) {\n    _ = x?\n}\n",
         .outcome = code,
         .code = "NX0502"},
        {.program = "fn f<T>() {\n    _ = T.x\n}\n", .outcome = code, .code = "NX0301"},
        {.program = "fn f<T>() {\n    T.x.go()\n}\n", .outcome = code, .code = "NX0301"},
        {.program = "fn one() {}\nfn f() {\n    _ = one.x\n}\n", .outcome = code, .code = "NX0401"},
        {.program = "fn f<T>() {\n    T.x = nothing()\n}\n", .outcome = code, .code = "NX0301"},
        // A void arm or fallback beside a value of a type parameter, on either side.
        {.program = "enum C { a, b }\nfn f<T>(c: C, x: T) {\n"
                    "    _ = match c { .a => nothing(), .b => x }\n}\n",
         .outcome = code,
         .code = "NX0401"},
        {.program = "enum C { a, b }\nfn f<T>(c: C, x: T) {\n"
                    "    _ = match c { .a => x, .b => nothing() }\n}\n",
         .outcome = code,
         .code = "NX0401"},
        {.program = "fn f<T: Copy>(r: Result<T, u8>) {\n    _ = r catch nothing()\n}\n",
         .outcome = code,
         .code = "NX0401"},
        {.program =
             "fn f<T: Copy>(r: Result<T, u8>) {\n    _ = r catch {\n        nothing()\n    }\n}\n",
         .outcome = code,
         .code = "NX0401"},
        {.program = "fn f() {\n    let x = nothing()\n}\n", .outcome = accepted, .code = {}},
        {.program = "fn id<T>(take x: T) -> T {\n    return x\n}\nfn f() {\n    id(nothing())\n}\n",
         .outcome = accepted,
         .code = {}},
    });
    for (const OpenForm& row : kRows) {
        SCOPED_TRACE(row.program);
        const Typed typed = type_check(
            {{.path = "main", .text = std::format("fn nothing() {{}}\n{}", row.program)}});
        const std::vector<Reported> found =
            names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
        expect_outcome(row, found);
        if (found.empty()) {
            expect_resolved_graphs(typed);
        }
    }
}

// A method or a constraint is no value, so nothing can be read off it, called or written through
// it.
TEST(AnalysisGenericBodies, AMemberOfAMethodOrAConstraintIsReportedOnce) {
    struct Case {
        std::string_view program;
        std::uint64_t line{};
    };

    constexpr auto kCases = std::to_array<Case>({
        {.program = "struct S { static fn make() {} }\nfn f() {\n    _ = S.make.x\n}\n", .line = 3},
        {.program = "struct S { static fn make() {} }\nfn f() {\n    S.make.x()\n}\n", .line = 3},
        {.program = "struct S { static fn make() {} }\nfn f() {\n    _ = S.make.x.y\n}\n",
         .line = 3},
        {.program = "struct S { static fn make() {} }\nfn f() {\n    S.make.x = 1\n}\n", .line = 3},
        {.program =
             "struct S { static fn make() {} }\nfn f() throws(u8) {\n    throw S.make.x\n}\n",
         .line = 3},
        {.program = "interface I { static fn make() }\nfn f() {\n    _ = I.make.x\n}\n", .line = 3},
        {.program = "interface I { static fn make() }\nfn f() {\n    I.make.x()\n}\n", .line = 3},
        {.program = "import std.fs.{File}\nfn f() {\n    _ = File.open.x\n}\n", .line = 3},
        {.program = "fn f() {\n    _ = Copy.x\n}\n", .line = 2},
        {.program = "fn f() {\n    Copy.x()\n}\n", .line = 2},
        {.program = "fn f() {\n    _ = Ordered.x.y\n}\n", .line = 2},
        {.program = "fn f() {\n    Copy.x = 1\n}\n", .line = 2},
    });
    for (const Case& one : kCases) {
        SCOPED_TRACE(one.program);
        EXPECT_EQ(type_errors(std::string{one.program}), one_in_main("NX0401", one.line));
    }
}

}  // namespace
