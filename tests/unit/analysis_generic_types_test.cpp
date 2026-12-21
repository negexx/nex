// The recorded type arguments of generic uses (slice 6 spec, What slice 7 sees).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::codes_in_body;
using analysis_fixture::type_check;  // which also asserts that no recorded type holds handed_off
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::GenericUse;
using nex::analysis::ListRef;
using nex::analysis::TypeRef;

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

// Each type of the list, spelled.
[[nodiscard]] std::vector<std::string> spelled(const Typed& typed, ListRef list) {
    std::vector<std::string> all;
    for (const TypeRef type : analysis_fixture::elements(typed.analysis.types, list)) {
        all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
    }
    return all;
}

[[nodiscard]] std::vector<Reported> type_errors(std::string main_text) {
    return reported(type_check({{.path = "main", .text = std::move(main_text)}}));
}

// The one entry of generic_uses whose expression begins on that line of main.
[[nodiscard]] GenericUse use_at(const Typed& typed, std::uint64_t line) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    std::vector<GenericUse> found;
    for (const auto& [expr, use] : typed.analysis.modules.front().generic_uses) {
        const nex::Span span = tree.span(tree.expr(nex::ExprId{.index = expr}).span);
        const auto begin = typed.checked.map.locate(span.file, span.begin);
        if (begin && begin->line == line) {
            found.push_back(use);
        }
    }
    if (found.size() != 1) {
        ADD_FAILURE() << found.size() << " generic uses begin on line " << line;
        return {};
    }
    return found.front();
}

[[nodiscard]] std::string_view name_of(const Typed& typed, const GenericUse& use) {
    return nex::names::symbol(typed.checked.resolution, use.declaration).name;
}

// The use of a declaration of this name on each line has exactly this one type argument of its
// owner, and no argument of its own.
void expect_owner_arguments(const Typed& typed, std::string_view name,
                            const std::vector<std::pair<std::uint64_t, std::string>>& expected) {
    for (const auto& [line, argument] : expected) {
        const GenericUse use = use_at(typed, line);
        EXPECT_EQ(name_of(typed, use), name);
        EXPECT_EQ(spelled(typed, use.type_arguments), std::vector<std::string>{argument});
        EXPECT_TRUE(spelled(typed, use.arguments).empty());
    }
}

// What generic_types holds for one written type.
struct Written {
    std::vector<std::string> type_arguments;
    std::vector<std::string> arguments;

    friend bool operator==(const Written&, const Written&) = default;
};

// By the text of each written type that generic_types holds.
[[nodiscard]] std::map<std::string, Written> written_types(const Typed& typed) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    std::map<std::string, Written> all;
    for (const auto& [type, use] : typed.analysis.modules.front().generic_types) {
        const nex::Span span = tree.span(tree.type(nex::TypeId{.index = type}).span);
        const std::string_view text =
            typed.checked.map.text(span.file).value_or(std::string_view{});
        all.emplace(text.substr(span.begin, span.end - span.begin),
                    Written{.type_arguments = spelled(typed, use.type_arguments),
                            .arguments = spelled(typed, use.arguments)});
    }
    return all;
}

TEST(AnalysisGenericTypes, AGenericCallRecordsItsTypeArguments) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn first<A, B>(take a: A, b: B) -> A { return a }\n"
                                             "fn f(x: u8, y: bool) {\n    _ = first(x, y)\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const GenericUse use = use_at(typed, 3);
    EXPECT_EQ(name_of(typed, use), "first");
    EXPECT_TRUE(spelled(typed, use.type_arguments).empty());
    EXPECT_EQ(spelled(typed, use.arguments), (std::vector<std::string>{"u8", "bool"}));
}

TEST(AnalysisGenericTypes, AWrittenGenericTypeRecordsItsArguments) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Box<T> { v: T }\n"
                                             "fn g(b: Box<u8>) {}\n"
                                             "type B = Box<u16>\n"
                                             "fn h(b: B) {}\n"
                                             "enum Maybe<T> { one(T), no }\n"
                                             "fn i(m: Maybe<Box<bool>>) {}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const std::map<std::string, Written> expected{
        {"Box<u8>", {.type_arguments = {"u8"}, .arguments = {}}},
        {"Box<u16>", {.type_arguments = {"u16"}, .arguments = {}}},
        {"B", {.type_arguments = {"u16"}, .arguments = {}}},
        {"Box<bool>", {.type_arguments = {"bool"}, .arguments = {}}},
        {"Maybe<Box<bool>>", {.type_arguments = {"Box<bool>"}, .arguments = {}}},
    };
    EXPECT_EQ(written_types(typed), expected);
}

// A type parameter is interned where it is first written, b: B before a: A here, and the record is
// in the order of the <...>.
TEST(AnalysisGenericTypes, TheArgumentsAreInTheOrderOfTheDeclaration) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn second<A, B>(b: B, a: A) {}\n"
                                             "fn f(x: u8, y: bool) {\n    second(y, x)\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(spelled(typed, use_at(typed, 3).arguments), (std::vector<std::string>{"u8", "bool"}));
}

TEST(AnalysisGenericTypes, AGenericMethodAndAResultFixedCallRecordTheirOwnArguments) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "struct W {\n    x: u8\n    fn one<U>(take a: U) -> U { return a }\n}\n"
                  "fn make<T>() -> Option<T> { return .none }\n"
                  "fn f(w: W, flag: bool) {\n"
                  "    _ = w.one(flag)\n"
                  "    let o: Option<u16> = make()\n"
                  "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const GenericUse method = use_at(typed, 7);
    EXPECT_EQ(name_of(typed, method), "one");
    EXPECT_TRUE(spelled(typed, method.type_arguments).empty());
    EXPECT_EQ(spelled(typed, method.arguments), (std::vector<std::string>{"bool"}));
    const GenericUse made = use_at(typed, 8);
    EXPECT_EQ(name_of(typed, made), "make");
    EXPECT_EQ(spelled(typed, made.arguments), (std::vector<std::string>{"u16"}));
}

// ----- Members and methods of generic structs -----

TEST(AnalysisGenericTypes, AGenericFieldHasTheTypeOfItsArgument) {
    const std::string box{"struct Box<T> { v: T }\n"};
    EXPECT_EQ(type_errors(box + "fn f(b: Box<u8>) -> u16 {\n    return b.v\n}\n"),
              (std::vector<Reported>{{"NX0504", "main", 3}}));
    EXPECT_EQ(type_errors(box + "fn f(b: Box<u8>) {\n    let x: u8 = b.v\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(box + "fn f(b: Box<u8>) {\n    let x: bool = b.v\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 3}}));
}

TEST(AnalysisGenericTypes, AMethodOfAGenericStructIsSubstituted) {
    EXPECT_EQ(type_errors("struct Box<T: Copy> {\n"
                          "    v: T\n"
                          "    fn get() -> T { return self.v }\n"
                          "}\n"
                          "fn f(b: Box<u8>) {\n"
                          "    let x: u8 = b.get()\n"
                          "    let y: bool = b.get()\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
}

// The receiver fixes the arguments of its type for each call apart, whatever the other arguments of
// the calls are alike.
TEST(AnalysisGenericTypes, EachReceiverFixesTheArgumentsOfItsOwnCall) {
    EXPECT_EQ(type_errors("struct Box<K> {\n"
                          "    v: K\n"
                          "    fn put(k: K) {}\n"
                          "}\n"
                          "fn f(a: Box<u8>, b: Box<u16>, x: u8) {\n"
                          "    a.put(x)\n"
                          "    b.put(x)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
}

// The arguments of the struct are recorded beside those that the method declares, for a receiver
// and for a static call that infers them.
TEST(AnalysisGenericTypes, AMethodOfAGenericStructRecordsTheArgumentsOfTheStruct) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Pair<A, B> {\n"
                                             "    a: A\n"
                                             "    fn pick<U>(take u: U) -> U { return u }\n"
                                             "    fn none() {}\n"
                                             "    static fn both(a: A, b: B) {}\n"
                                             "}\n"
                                             "fn f(p: Pair<u8, bool>, x: u16) {\n"
                                             "    _ = p.pick(x)\n"
                                             "    p.none()\n"
                                             "    Pair.both(x, true)\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const std::vector<std::string> of_receiver{"u8", "bool"};
    const GenericUse picked = use_at(typed, 8);
    EXPECT_EQ(name_of(typed, picked), "pick");
    EXPECT_EQ(spelled(typed, picked.type_arguments), of_receiver);
    EXPECT_EQ(spelled(typed, picked.arguments), (std::vector<std::string>{"u16"}));
    const GenericUse none = use_at(typed, 9);
    EXPECT_EQ(name_of(typed, none), "none");
    EXPECT_EQ(spelled(typed, none.type_arguments), of_receiver);
    EXPECT_TRUE(spelled(typed, none.arguments).empty());
    const GenericUse both = use_at(typed, 10);
    EXPECT_EQ(spelled(typed, both.type_arguments), (std::vector<std::string>{"u16", "bool"}));
    EXPECT_TRUE(spelled(typed, both.arguments).empty());
}

// A receiver of the body's own type binds each parameter of the struct to itself.
TEST(AnalysisGenericTypes, SelfInAGenericBodyKeepsItsParameters) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Box<K> {\n"
                                             "    v: K\n"
                                             "    fn put<U>(k: K, take u: U) -> U { return u }\n"
                                             "    fn again(k: K) {\n"
                                             "        let n: u8 = self.put(k, 1)\n"
                                             "    }\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const GenericUse use = use_at(typed, 5);
    EXPECT_EQ(spelled(typed, use.type_arguments), (std::vector<std::string>{"K"}));
    EXPECT_EQ(spelled(typed, use.arguments), (std::vector<std::string>{"u8"}));
}

TEST(AnalysisGenericTypes, ABareFieldInAnImplForAnInstance) {
    EXPECT_EQ(type_errors("interface Get { fn get() -> u8 }\n"
                          "struct Box<T> { v: T }\n"
                          "impl Get for Box<u8> {\n"
                          "    fn get() -> u8 {\n"
                          "        let b: bool = v\n"
                          "        return 0\n"
                          "    }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 5}}));
}

// The known gap of ADR 0012: the field has the type that the instance gives it, so the two
// lengths that are assigned to it are compared.
TEST(AnalysisGenericTypes, AFieldOfAGenericStructJoinsAsAnyValue) {
    EXPECT_EQ(type_errors("struct Z<T> { a: [T; 2] }\n"
                          "fn f(z: Z<u8>, x: [u8; 2], y: [u8; 3]) {\n"
                          "    var w = z\n"
                          "    w.a = x\n"
                          "    w.a = y\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 5}}));
}

// An alias before a static method gives the arguments of the struct, as a receiver does.
TEST(AnalysisGenericTypes, AStaticCallThroughAnAliasHasTheArgumentsOfTheAlias) {
    const std::string declarations{"struct Box<T> {\n"
                                   "    v: T\n"
                                   "    static fn of(take t: T) -> T { return Box.of(t) }\n"
                                   "}\n"
                                   "type Bytes = Box<u8>\n"};
    EXPECT_EQ(type_errors(declarations + "fn f() {\n    let b = Bytes.of(1)\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(declarations + "fn f() {\n    _ = Bytes.of(true)\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
}

// ----- Methods of impls for exact types (S6) -----

constexpr std::string_view kExtra{"interface I { fn extra() -> u8 }\n"};

TEST(AnalysisGenericTypes, AnImplForAnInstanceIsFoundOnThatTypeOnly) {
    const std::string declarations{"interface I { fn extra() -> u8 }\n"
                                   "struct Box<T> { v: T }\n"
                                   "impl I for Box<u8> {\n"
                                   "    fn extra() -> u8 { return 0 }\n"
                                   "}\n"};
    EXPECT_EQ(type_errors(declarations + "fn f(a: Box<u8>, b: Box<u16>) {\n"
                                         "    let x: u8 = a.extra()\n"
                                         "    _ = b.extra()\n"
                                         "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 8}}));
    // The method is typed as the impl declares it, and the bare type has none.
    EXPECT_EQ(type_errors(declarations + "fn f(a: Box<u8>) {\n    let x: bool = a.extra()\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
    EXPECT_EQ(type_errors(declarations + "fn f(a: Box<u8>) {\n    _ = a.extra(1)\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
    EXPECT_EQ(type_errors(declarations + "fn f(a: Box<u8>) {\n    _ = a.extra\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
}

TEST(AnalysisGenericTypes, AnImplForAnInstanceOfAnArrayOrABuiltInIsFoundOnThatTypeOnly) {
    const std::string array{std::string{kExtra} +
                            "impl I for [u8; 2] {\n    fn extra() -> u8 { return 0 }\n}\n"};
    EXPECT_EQ(type_errors(array + "fn f(a: [u8; 2], b: [u8; 3]) {\n"
                                  "    _ = a.extra()\n"
                                  "    _ = b.extra()\n"
                                  "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 7}}));
    const std::string buffer{std::string{kExtra} +
                             "impl I for Buffer<u8> {\n    fn extra() -> u8 { return 0 }\n}\n"};
    EXPECT_EQ(type_errors(buffer + "fn f(a: Buffer<u8>, b: Buffer<u16>) {\n"
                                   "    _ = a.extra()\n"
                                   "    _ = b.extra()\n"
                                   "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 7}}));
    const std::string view{std::string{kExtra} +
                           "impl I for View<u8> {\n    fn extra() -> u8 { return 0 }\n}\n"};
    EXPECT_EQ(type_errors(view + "fn f(a: View<u8>, b: View<u16>) {\n"
                                 "    _ = a.extra()\n"
                                 "    _ = b.extra()\n"
                                 "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 7}}));
}

TEST(AnalysisGenericTypes, AnImplForAnAliasIsFoundOnWhatTheAliasStandsFor) {
    EXPECT_EQ(type_errors(std::string{kExtra} + "struct Box<T> { v: T }\n"
                                                "type Bytes = Box<u8>\n"
                                                "impl I for Bytes {\n"
                                                "    fn extra() -> u8 { return 0 }\n"
                                                "}\n"
                                                "fn f(a: Box<u8>, b: Bytes, c: Box<u16>) {\n"
                                                "    _ = a.extra()\n"
                                                "    _ = b.extra()\n"
                                                "    _ = c.extra()\n"
                                                "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 10}}));
}

TEST(AnalysisGenericTypes, AStaticMethodOfAnInstanceIsReachedThroughAnAlias) {
    const std::string declarations{"interface S { static fn make() -> u8 }\n"
                                   "struct Box<T> { v: T }\n"
                                   "impl S for Box<u8> {\n"
                                   "    static fn make() -> u8 { return 0 }\n"
                                   "}\n"
                                   "type Bytes = Box<u8>\n"
                                   "type Words = Box<u16>\n"};
    EXPECT_EQ(type_errors(declarations + "fn f() {\n"
                                         "    let v: u8 = Bytes.make()\n"
                                         "    _ = Box.make()\n"
                                         "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 10}}));
    EXPECT_EQ(type_errors(declarations + "fn f() {\n    _ = Words.make()\n}\n"),
              (std::vector<Reported>{{"NX0301", "main", 9}}));
    EXPECT_EQ(type_errors(declarations + "fn f() {\n    let v: bool = Bytes.make()\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 9}}));
    EXPECT_EQ(type_errors(declarations + "fn f() {\n    _ = Bytes.make(1)\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 9}}));
    EXPECT_EQ(type_errors(declarations + "fn f() {\n    _ = Bytes.make\n}\n"),
              (std::vector<Reported>{{"NX0401", "main", 9}}));
    // An instance method is no static one, and the other way round.
    EXPECT_EQ(type_errors(declarations + "fn f(a: Box<u8>) {\n    _ = a.make()\n}\n"),
              (std::vector<Reported>{{"NX0301", "main", 9}}));
    EXPECT_EQ(type_errors(std::string{kExtra} + "struct Box<T> { v: T }\n"
                                                "impl I for Box<u8> {\n"
                                                "    fn extra() -> u8 { return 0 }\n"
                                                "}\n"
                                                "type Bytes = Box<u8>\n"
                                                "fn f() {\n    _ = Bytes.extra()\n}\n"),
              (std::vector<Reported>{{"NX0301", "main", 8}}));
}

// G9: a method of such an impl may not take the name of a member of its type, nor of another impl
// for the same type. It is NX0303 at the name of the impl method, and the later of two impls.
TEST(AnalysisGenericTypes, AnImplMethodMayNotTakeTheNameOfAnotherMember) {
    const std::string field{"interface I { fn v() -> u8 }\n"
                            "struct Box<T> { v: T }\n"
                            "impl I for Box<u8> {\n"
                            "    fn v() -> u8 { return 0 }\n"
                            "}\n"};
    EXPECT_EQ(type_errors(field), (std::vector<Reported>{{"NX0303", "main", 4}}));
    const std::string method{"interface L { fn get() -> u8 }\n"
                             "struct Box<T> {\n"
                             "    v: T\n"
                             "    fn get() -> u8 { return 0 }\n"
                             "}\n"
                             "impl L for Box<u8> {\n"
                             "    fn get() -> u8 { return 1 }\n"
                             "}\n"};
    EXPECT_EQ(type_errors(method), (std::vector<Reported>{{"NX0303", "main", 7}}));
    // A member of a built-in type, and of an array.
    EXPECT_EQ(type_errors("interface L { fn len() -> usize }\n"
                          "impl L for Buffer<u8> {\n"
                          "    fn len() -> usize { return 0 }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0303", "main", 3}}));
    EXPECT_EQ(type_errors("interface L { fn len() -> usize }\n"
                          "impl L for [u8; 2] {\n"
                          "    fn len() -> usize { return 0 }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0303", "main", 3}}));
    // Of two impls for one type, the later keeps no name that the earlier has.
    const std::string twice{std::string{kExtra} + "interface J { fn extra() -> u8 }\n"
                                                  "struct Box<T> { v: T }\n"
                                                  "impl I for Box<u8> {\n"
                                                  "    fn extra() -> u8 { return 0 }\n"
                                                  "}\n"
                                                  "impl J for Box<u8> {\n"
                                                  "    fn extra() -> u8 { return 1 }\n"
                                                  "}\n"
                                                  "fn f(a: Box<u8>) {\n    _ = a.extra()\n}\n"};
    EXPECT_EQ(type_errors(twice), (std::vector<Reported>{{"NX0303", "main", 8}}));
    // Two methods of one impl, and a static one against an instance one or a field or a case.
    EXPECT_EQ(type_errors(std::string{kExtra} + "struct Box<T> { v: T }\n"
                                                "impl I for Box<u8> {\n"
                                                "    fn extra() -> u8 { return 0 }\n"
                                                "    fn extra() -> u8 { return 1 }\n"
                                                "}\n"),
              (std::vector<Reported>{{"NX0303", "main", 5}}));
    EXPECT_EQ(type_errors(std::string{kExtra} + "struct Box<T> { v: T }\n"
                                                "impl I for Box<u8> {\n"
                                                "    fn extra() -> u8 { return 0 }\n"
                                                "    static fn extra() -> u8 { return 1 }\n"
                                                "}\n"),
              (std::vector<Reported>{{"NX0303", "main", 5}}));
    EXPECT_EQ(type_errors("interface S { static fn v() -> u8 }\n"
                          "struct Box<T> { v: T }\n"
                          "impl S for Box<u8> {\n"
                          "    static fn v() -> u8 { return 0 }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0303", "main", 4}}));
    EXPECT_EQ(type_errors("interface S { static fn one() -> u8 }\n"
                          "enum Pick<T> { one(T), none }\n"
                          "impl S for Pick<u8> {\n"
                          "    static fn one() -> u8 { return 0 }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0303", "main", 4}}));
    // Another instance, or one impl, has no such trouble.
    EXPECT_EQ(type_errors(std::string{kExtra} + "struct Box<T> { v: T }\n"
                                                "impl I for Box<u8> {\n"
                                                "    fn extra() -> u8 { return 0 }\n"
                                                "}\n"
                                                "impl I for Box<u16> {\n"
                                                "    fn extra() -> u8 { return 1 }\n"
                                                "}\n"),
              std::vector<Reported>{});
}

// ----- Cases and patterns of generic enums -----

TEST(AnalysisGenericTypes, APayloadHasTheTypeOfItsArgument) {
    EXPECT_EQ(type_errors("enum Box<T> { full(T), empty }\n"
                          "fn f() {\n"
                          "    let b: Box<u8> = .full(1)\n"
                          "    let c: Box<u8> = .full(true)\n"
                          "    let d: Box<u8> = .empty\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 4}}));
}

// A parameter inside a type of the payload has the argument too, and so does one that stands for a
// parameter of the function that the use is in.
TEST(AnalysisGenericTypes, ATypeOfAPayloadHasTheArgumentsInside) {
    const std::string box{"enum Box<T> { full(Option<T>), empty }\ntype Bytes = Box<u8>\n"};
    EXPECT_EQ(type_errors(box + "fn f() {\n"
                                "    _ = Bytes.full(.some(1))\n"
                                "    _ = Bytes.full(.some(true))\n"
                                "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 5}}));
    EXPECT_EQ(type_errors(box + "fn g<U>(take u: U) -> Box<U> {\n"
                                "    return .full(.some(u))\n"
                                "}\n"
                                "fn h<U>(x: u8) {\n"
                                "    let b: Box<U> = .full(.some(x))\n"
                                "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 7}}));
}

TEST(AnalysisGenericTypes, AThrownCaseHasTheTypesOfItsError) {
    EXPECT_EQ(type_errors("enum Fail<T> { with(T) }\n"
                          "fn f() throws(Fail<u8>) {\n"
                          "    throw .with(true)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0503", "main", 3}}));
}

TEST(AnalysisGenericTypes, APatternBindsTheSubstitutedPayload) {
    EXPECT_EQ(type_errors("enum Box<T> { full(T), empty }\n"
                          "fn f(b: Box<u8>) -> u16 {\n"
                          "    match b { .full(v) => { return v }, .empty => { return 0 } }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0504", "main", 3}}));
}

// The known gap of ADR 0012, section 7.
TEST(AnalysisGenericTypes, ExhaustivenessLooksIntoGenericPayloads) {
    const std::string box{"enum Box<T> { full(Option<T>), empty }\nfn f(b: Box<u8>) {\n"};
    EXPECT_EQ(type_errors(box + "    match b { .full(.some(v)) => {} }\n}\n"),
              (std::vector<Reported>{{"NX0402", "main", 3}}));
    EXPECT_EQ(type_errors(
                  box + "    match b { .full(.some(v)) => {}, .full(.none) => {}, .empty => {} }\n"
                        "}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericTypes, ACaseThatHoldsADifferentTypeIsRejected) {
    EXPECT_EQ(type_errors("fn f(x: [u8; 2], y: [u8; 3]) {\n"
                          "    var z: Option<[u8; 2]> = .some(x)\n"
                          "    z = .some(y)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 3}}));
    EXPECT_EQ(type_errors("enum Box<T> { full(T), empty }\n"
                          "fn f(x: [u8; 2], y: [u8; 3]) {\n"
                          "    var z: Box<[u8; 2]> = .full(x)\n"
                          "    z = .full(y)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0401", "main", 4}}));
}

// The arguments are those of the type that the case makes: from the expected type or from an alias.
TEST(AnalysisGenericTypes, ACaseOfAKnownTypeRecordsItsArguments) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "enum Maybe<T> { one(T), no }\n"
                                             "type Bytes = Maybe<u8>\n"
                                             "fn f() {\n"
                                             "    let a: Maybe<bool> = .one(true)\n"
                                             "    let b: Maybe<u32> = .no\n"
                                             "    _ = Bytes.one(1)\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    expect_owner_arguments(typed, "Maybe", {{4, "bool"}, {5, "u32"}, {6, "u8"}});
}

// ----- Inferred type arguments -----

constexpr std::string_view kBoxes{"struct Box<T> {\n"
                                  "    v: T\n"
                                  "    static fn of(take t: T) -> Box<T> { return Box { v: t } }\n"
                                  "}\n"
                                  "enum Two<T> { one(T), none }\n"
                                  "type Bytes = Box<u8>\n"};

// The codes of the statements after kBoxes.
[[nodiscard]] std::vector<std::string> codes_of(std::string_view statements) {
    return codes_in_body(kBoxes, statements);
}

// Each statement after kBoxes gives exactly these codes.
void expect_codes_of(
    const std::vector<std::pair<std::string_view, std::vector<std::string>>>& rows) {
    for (const auto& [statements, expected] : rows) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(codes_of(statements), expected);
    }
}

TEST(AnalysisGenericTypes, ALiteralInfersItsArguments) {
    expect_codes_of({{"let b: Box<u16> = Box { v: 1 }", {}},
                     {"_ = Box { v: true }", {}},
                     {"let b = Box { v: 1 }", {"NX0405"}},
                     {"let b: Box<u8> = Box { v: true }", {"NX0401"}},
                     // A field that is wrong is the one mistake, not what it leaves unfixed.
                     {"_ = Box { w: 1 }", {"NX0407"}},
                     {"_ = Box { }", {"NX0407"}}});

    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Box<T> { v: T }\n"
                                             "fn f(x: u8) {\n"
                                             "    let b: Box<u16> = Box { v: 1 }\n"
                                             "    _ = Box { v: x }\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    expect_owner_arguments(typed, "Box", {{3, "u16"}, {4, "u8"}});
}

// The fields of a literal are given in any order, and a parameter that none of them mentions is
// fixed by the expected type alone.
TEST(AnalysisGenericTypes, TheFieldsOfALiteralAreInAnyOrder) {
    EXPECT_EQ(type_errors("struct P<A, B> { a: A, b: B }\n"
                          "fn f(x: u8, y: bool) {\n"
                          "    let p = P { a: x, b: y }\n"
                          "    let q = P { b: x, a: y }\n"
                          "    let r: P<u8, bool> = p\n"
                          "    let s: P<bool, u8> = q\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("struct N<T> { n: u8 }\n"
                          "fn f() {\n"
                          "    let b: N<u8> = N { n: 1 }\n"
                          "    _ = N { n: 1 }\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0405", "main", 4}}));
}

TEST(AnalysisGenericTypes, ACaseInfersItsArguments) {
    expect_codes_of({{"_ = Two.one(true)", {}},
                     {"let t = Two.one(1)", {"NX0405"}},
                     {"_ = Two.none", {"NX0405"}},
                     {"let t: Two<u8> = Two.one(1)\nlet u: Two<bool> = Two.none", {}},
                     {"let x: u8 = Two.one(1)", {"NX0401"}},
                     // A case that is not called, or with a wrong number of values, is that
                     // mistake alone.
                     {"let f = Two.one", {"NX0401"}},
                     {"_ = Two.one()", {"NX0401"}}});

    const Typed typed = type_check({{.path = "main",
                                     .text = "enum Two<T> { one(T), none }\n"
                                             "fn f(x: u8) {\n"
                                             "    _ = Two.one(x)\n"
                                             "    let t: Two<u16> = Two.none\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    expect_owner_arguments(typed, "Two", {{3, "u8"}, {4, "u16"}});
}

TEST(AnalysisGenericTypes, AStaticCallInfersTheOwnersArguments) {
    EXPECT_EQ(codes_of("let b: Box<u8> = Box.of(1)"), std::vector<std::string>{});
    EXPECT_EQ(codes_of("_ = Box.of(true)"), std::vector<std::string>{});
    EXPECT_EQ(codes_of("let b: Bytes = Bytes.of(1)"), std::vector<std::string>{});
}

TEST(AnalysisGenericTypes, AParameterThatNothingFixesIsNX0405) {
    EXPECT_EQ(type_errors("fn none<T>() {}\nfn f() {\n    none()\n}\n"),
              (std::vector<Reported>{{"NX0405", "main", 3}}));
    EXPECT_EQ(type_errors("fn first<T>(take v: [T; 0]) {}\nfn f() {\n    first([])\n}\n"),
              (std::vector<Reported>{{"NX0405", "main", 3}}));
    EXPECT_EQ(type_errors("fn make<T>() -> Option<T> { return .none }\n"
                          "fn take(o: Option<u8>) {}\n"
                          "fn f() {\n"
                          "    let o = make()\n"
                          "    take(o)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0405", "main", 4}}));
    // Once for each use, whatever the number of parameters; the type keeps what the others fix.
    EXPECT_EQ(type_errors("fn none<A, B>() {}\n"
                          "fn both<A, B>(take a: A) -> A { return a }\n"
                          "fn f(x: u8) {\n"
                          "    none()\n"
                          "    let y: u8 = both(x)\n"
                          "    let z: bool = both(x)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0405", "main", 4},
                                     {"NX0405", "main", 5},
                                     {"NX0405", "main", 6},
                                     {"NX0401", "main", 6}}));
    // A test takes any error, and so does a catch: neither says what it is.
    const std::string low{"fn low<E>() -> u8 throws(E) { return 0 }\n"};
    EXPECT_EQ(type_errors(low + "test \"t\" {\n    _ = low()?\n}\n"),
              (std::vector<Reported>{{"NX0405", "main", 3}}));
    EXPECT_EQ(type_errors(low + "fn f() {\n    _ = low() catch 0\n}\n"),
              (std::vector<Reported>{{"NX0405", "main", 3}}));
}

// A member that no constraint gives is one NX0301, and what it fixes is error: nothing more is
// said.
TEST(AnalysisGenericTypes, AMissingMemberOfAParameterFixesNothingAndIsOneReport) {
    EXPECT_EQ(type_errors("fn id<T>(take x: T) -> T { return x }\n"
                          "fn g<U>(u: U) {\n"
                          "    _ = id(u.zzz)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 3}}));
}

// Programs in which a value is typed before the type that it has in a use is solved.
constexpr std::string_view kSolved{
    "enum E { a, b }\n"
    "struct Pair<T, S> { t: T, s: S }\n"
    "struct Box<T> { v: T }\n"
    "enum Two<T> { one(T), none }\n"
    "fn mk<A, B>(take a: A) -> Pair<A, B> { return mk(a) }\n"
    "fn opts<T>(take a: Option<T>, take b: Pair<T, u8>) {}\n"
    "fn arrs<T>(take a: [T; 1], take b: Pair<T, u8>) {}\n"
    "fn boxes<T>(take a: Box<T>, take b: Pair<T, u8>) {}\n"
    "fn twos<T>(take a: Two<T>, take b: Pair<T, u8>) {}\n"
    "fn tri<T>(take a: Option<T>, take b: Pair<T, u8>) -> T { return tri(a, b) }\n"
    "fn want(take t: Two<bool>) {}\n"
    "fn some<T>(take a: Option<T>) {}\n"
    "fn keep<T>(take a: Option<T>, take b: Option<T>) {}\n"
    "fn keep3<T>(take a: Option<T>, take b: Option<T>, take c: T) {}\n"
    "fn none_of<U>() -> Option<U> { return .none }\n"
    "fn id<T>(take a: T) -> T { return a }\n"
    "fn res<U>(take u: U) -> Result<U, E> { return .ok(u) }\n"
    "fn low<U>() -> Option<U> throws(E) { return .none }\n"
    "fn vs<T>(v: View<Option<T>>, take b: Pair<T, u8>) {}\n"
    "fn g2<U>() -> U { return g2() }\n"
    "fn arr1<U>() -> [U; 1] { return arr1() }\n"
    "struct Err1 { code: u8 }\n"
    "fn rr<T, F>() -> Result<T, F> { return rr() }\n"
    "fn rs<T>() -> Result<T, E> { return rs() }\n"
    "fn rt<T>() -> Result<T, Err1> { return rt() }\n"
    "fn rb<T, U>() -> Result<T, Box<U>> { return rb() }\n"
    "fn rf<T, F>(take f: F) -> Result<T, F> { return rf(f) }\n"
    "fn rh<U>() -> Result<U, Box<U>> { return rh() }\n"
    "fn rg<U>() -> Result<Box<U>, Box<U>> { return rg() }\n"
    "fn rh2<U>() -> Result<U, Two<U>> { return rh2() }\n"
    "fn rh4<U>() -> Result<U, [U; 1]> { return rh4() }\n"
    "interface Marker { fn mark() -> u8 }\n"
    "struct Cap<T: Marker> { v: T }\n"};

[[nodiscard]] Typed solved(std::string_view functions) {
    return type_check({{.path = "main", .text = std::format("{}{}", kSolved, functions)}});
}

// The codes of the statements, in a function that has a u8 x, a bool b and an Option<u8> o. No
// table holds handed_off after, wrong as the statements may be.
[[nodiscard]] std::vector<std::string> solved_codes(std::string_view statements) {
    const Typed typed =
        solved(std::format("fn f(x: u8, b: bool, o: Option<u8>) {{\n    {}\n}}\n", statements));
    std::vector<std::string> codes;
    for (const Reported& each : reported(typed)) {
        codes.push_back(each.code);
    }
    return codes;
}

TEST(AnalysisGenericTypes, ACaseTypedBeforeItsTypeIsSolvedIsStillChecked) {
    using Codes = std::vector<std::string>;
    for (const auto& [statements, codes] : std::vector<std::pair<std::string_view, Codes>>{
             {"opts(.some(.zzz), mk(E.b))", {"NX0301"}},
             {"opts(.some(.none), mk(x))", {"NX0405"}},
             {"arrs([.zzz], mk(x))", {"NX0405"}},
             {"boxes(Box { v: .zzz }, mk(x))", {"NX0405"}},
             {"opts(.some(.zzz(1, true)), mk(x))", {"NX0405"}},
             {"let r = tri(.some(.nope), mk(E.a))", {"NX0301"}},
             {"opts(.some(.one(true)), mk(Two.one(x)))", {"NX0401"}},
             {"twos(.one(true), mk(x))", {"NX0401"}},
             {"twos(.one(x), mk(E.a))", {"NX0401"}},
             // A call that nothing fixes, under a type that the mistake leaves unsolved.
             {"opts(.some([.one(x), (low() catch Two.none)][0]), mk(Two.one(x)))", {"NX0401"}},
             {"opts(.some(.b), mk(E.a))", {}},
             {"arrs([.a], mk(E.b))", {}},
             {"twos(.one(.a), mk(E.b))", {}},
             {"opts(.some(.one(x)), mk(Two.one(x)))", {}},
             {"boxes(Box { v: .b }, mk(E.a))", {}}}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(solved_codes(statements), codes);
    }
}

// What an index leaves with nothing to solve it is reported, and so is what a spread, which gives
// its parts no type to take, leaves in them.
TEST(AnalysisGenericTypes, WhatNothingSolvesInsideAnArgumentIsReported) {
    for (const std::string_view statements :
         {"opts(.some(g2()[0]), mk(x))", "opts(.some(g2()[0]), mk(x == 1))",
          "opts(.some(id(g2()[0])), mk(x))", "opts(.some(g2()[0][0]), mk(x))",
          "twos(Two.one(g2()[0]), mk(x))", "boxes(Box { v: g2()[0] }, mk(x))",
          "arrs([g2()[0]], mk(x))", "opts(.some(arr1()[0][0]), mk(x))",
          "opts(.some((match o { .some(v) => g2(), .none => g2() })[0]), mk(x))",
          "opts(.some([..Option.some(g2())]), mk(x))", "opts(.some([..g2()][0]), mk(x))",
          "opts(.some([..Option.some(.zzz)]), mk(x))",
          "opts(.some([..Option.some(.some(.zzz))]), mk(x))",
          "boxes(Box { v: [..Option.some(.zzz)] }, mk(x))",
          "opts(.some([..Option.some((g2() catch 1))]), mk(x))"}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(solved_codes(statements), std::vector<std::string>{"NX0405"});
    }
}

// What a catch binds is the failure of what it handles, and the handler asks for any error. The
// use that holds the catch solves it, or nothing does. Where the call's own arguments or its
// signature fix it, the handler is checked as with a concrete failure. Where it shares a parameter
// with the success, the handler is typed with nothing reported until the use has solved that, and
// is typed again then. Where nothing fixes the parameter the use is reported once (NX0405) and what
// the handler does with the name (a member, a pattern, a case) adds nothing.
// The code, and the line of the statements, the first being 1.
using Found = std::pair<std::string_view, std::uint64_t>;

[[nodiscard]] std::vector<Reported> solved_reports(std::string_view statements) {
    const Typed typed =
        solved(std::format("fn f(x: u8, b: bool, o: Option<u8>) {{\n    {}\n}}\n", statements));
    // kSolved ends the line before the head of f, which is the line before the first statement.
    const auto before = static_cast<std::uint64_t>(std::ranges::count(kSolved, '\n')) + 1;
    std::vector<Reported> found = reported(typed);
    for (Reported& each : found) {
        each.line -= before;
    }
    return found;
}

TEST(AnalysisGenericTypes, TheFailureOfACatchIsCheckedOnceTheUseHasSolvedIt) {
    using Row = std::pair<std::string_view, std::vector<Found>>;

    const std::vector<Row> rows{
        // The failure is fixed by the arguments or the signature: as with a concrete failure.
        {"opts(.some(rs() catch |e| x), mk(x))", {}},
        {"opts(.some(rt() catch |e| e.code), mk(x))", {}},
        {"opts(.some(rt() catch |e| e.zzz), mk(x))", {{"NX0301", 1}}},
        {"opts(.some(rf(E.a) catch |e| x), mk(x))", {}},
        {"opts(.some(rf(Box { v: x }) catch |e| e.v), mk(x))", {}},
        {"opts(.some(rf(Box { v: x }) catch |e| e.v + true), mk(x))", {{"NX0404", 1}}},
        // It shares a parameter with the success, which the arguments of the use fix.
        {"opts(.some(rh() catch |e| e.v), mk(x))", {}},
        {"opts(.some(rg() catch |e| e), mk(Box { v: x }))", {}},
        {"boxes(Box { v: rh() catch |e| e.v }, mk(x))", {}},
        {"arrs([rh() catch |e| e.v], mk(x))", {}},
        {"opts(.some(rh2() catch |e| match (e) { .one(v) => v, .none => x }), mk(x))", {}},
        {"opts(.some(rh() catch |e| { let y = e.v + 1\n    return }), mk(x))", {}},
        {"opts(.some(rh() catch |e| id(e.v)), mk(x))", {}},
        {"opts(.some(rh() catch |e| g2()), mk(x))", {}},
        {"opts(.some(rh() catch |e| (rh() catch |f| f.v)), mk(x))", {}},
        // The handler is checked against what is solved, with the diagnostics of a concrete catch.
        {"let w = x\n    opts(.some(rh() catch |e| e.v + true), mk(x))", {{"NX0404", 2}}},
        {"arrs([rh() catch |e| e.v + true], mk(x))", {{"NX0404", 1}}},
        {"boxes(Box {\n        v: rh() catch |e| e.v + true }, mk(x))", {{"NX0404", 2}}},
        {"keep(.some(rh() catch |e| e.v + true), .some(x))", {{"NX0404", 1}}},
        {"opts(.some(rg() catch |e| e.v + true), mk(Box { v: x }))", {{"NX0404", 1}}},
        {"opts(.some(rh4() catch |e| e[0] + true), mk(x))", {{"NX0404", 1}}},
        {"let w = x\n    let u = w\n    opts(.some(rh() catch |e| e.zzz), mk(x))", {{"NX0301", 3}}},
        {"opts(.some(rh() catch |e| id(e.v + true)), mk(x))", {{"NX0404", 1}}},
        {"opts(.some(rh() catch |e| (rh() catch |f| f.v + true)), mk(x))", {{"NX0404", 1}}},
        {"opts(.some(rh() catch |e| b), mk(x))", {{"NX0401", 1}}},
        // What the handler fixes by itself is not lost, and is reported once if it is wrong.
        {"opts(.some(rh() catch |e| x + true), mk(x))", {{"NX0404", 1}}},
        {"let w = x\n    opts(.some(rh() catch |e| x + true), mk(x))", {{"NX0404", 2}}},
        // Two wrong catches in one list are each reported once, in source order.
        {"keep3(.some(rh() catch |e| e.v + true),\n        .some(rh() catch |e| e.v + true), x)",
         {{"NX0404", 1}, {"NX0404", 2}}},
        {"opts(.some(rh() catch |e| e.v + true), mk(x))\n    opts(.some(rh() catch |e| x + true), "
         "mk(x))",
         {{"NX0404", 1}, {"NX0404", 2}}},
        {"keep3(.some(rh() catch |e| x + true),\n        .some(rh() catch |e| e.v + true), x)",
         {{"NX0404", 1}, {"NX0404", 2}}},
        // What an inner catch has to fix is not reported while the name of the outer one has no
        // type, and is fixed once it has.
        {"opts(.some(rh() catch |e| e.v + (rh() catch 1)), mk(x))", {}},
        {"opts(.some(rh() catch |e| e.v + (rh() catch |f| f.v)), mk(x))", {}},
        {"opts(.some(id(rh() catch |f| f.v)), mk(x))", {}},
        {"opts(.some(rh() catch |e| e.v + (rh() catch |f| f.v + true)), mk(x))", {{"NX0404", 1}}},
        {"opts(.some(rb() catch |e| e.v + (rb() catch 1)), mk(x))", {{"NX0405", 1}}},
        // What the handler reports once is reported once, as is what it reports where the failure
        // stays unsolved, which is kept from the first time it was typed.
        {"opts(.some(rh() catch |e| { let w: Cap<u8> = Cap { v: x }\n    return }), mk(x))",
         {{"NX0601", 1}}},
        {"opts(.some(rh() catch |e| { let w: Cap<u8> = Cap { v: x }\n    return 1 }), mk(x))",
         {{"NX0601", 1}, {"NX0504", 2}}},
        {"opts(.some(rh() catch |e| { let w: Cap<u8> = Cap { v: x }\n    let z: u8 = true\n"
         "    return 1 }), mk(x))",
         {{"NX0601", 1}, {"NX0401", 2}, {"NX0504", 3}}},
        {"opts(.some(rh() catch |e| { let z: u8 = true\n    let w: Cap<u8> = Cap { v: x }\n"
         "    return 1 }), mk(x))",
         {{"NX0401", 1}, {"NX0601", 2}, {"NX0504", 3}}},
        {"let q = x\n    opts(.some(rh() catch |e| { let w: Cap<u8> = Cap { v: x }\n"
         "    let z: u8 = true\n    return 1 }), mk(x))",
         {{"NX0601", 2}, {"NX0401", 3}, {"NX0504", 4}}},
        {"opts(.some(rr() catch |e| { let w: Cap<u8> = Cap { v: x }\n    return }), mk(x))",
         {{"NX0405", 1}, {"NX0601", 1}}},
        {"opts(.some(rh2() catch |e| (rs() catch |e| e.zzz)), mk(x))", {{"NX0301", 1}}},
        // Nothing fixes the failure: the use is reported, and the name says nothing more.
        {"opts(.some(rr() catch |e| 1), mk(x))", {{"NX0405", 1}}},
        {"opts(.some(rr() catch |e| e.code), mk(x))", {{"NX0405", 1}}},
        {"opts(.some(rb() catch |e| e.v), mk(x))", {{"NX0405", 1}}},
        {"opts(.some(rb() catch |e| e.extra()), mk(x))", {{"NX0405", 1}}},
        {"some(.some(rr() catch |e| (match (e) { .code => 1, _ => 2 })))", {{"NX0405", 1}}},
        {"opts(.some(rr() catch |e| 1), mk(x))\n    opts(.some(.none), mk(x))",
         {{"NX0405", 1}, {"NX0405", 2}}},
        {"let z = rh() catch |e| e.v\n    opts(.some(z), mk(x))", {{"NX0405", 1}}},
    };
    for (const auto& [statements, expected] : rows) {
        SCOPED_TRACE(statements);
        std::vector<Reported> want;
        want.reserve(expected.size());
        for (const Found& each : expected) {
            want.push_back(
                Reported{.code = std::string{each.first}, .module = "main", .line = each.second});
        }
        EXPECT_EQ(solved_reports(statements), want);
    }
}

// The net under the rest: a type that is left open at the end of a use with no report is reported.
TEST(AnalysisGenericTypes, WhatIsStillOpenAtTheEndOfAUseIsReported) {
    for (const std::string_view statements :
         {"some(.some([..1][0]))", "opts(.some([..1 + 2][0]), mk(x))",
          "keep(.some([..1][0]), .none)", "keep(.some([..Option.some(.zzz)]), .none)"}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(solved_codes(statements), std::vector<std::string>{"NX0405"});
    }
}

// An array with a spread of what was not solved is checked once its parts have their types.
TEST(AnalysisGenericTypes, ASpreadOfWhatWasNotSolvedIsCheckedOnce) {
    using Codes = std::vector<std::string>;
    for (const auto& [statements, codes] : std::vector<std::pair<std::string_view, Codes>>{
             {"arrs([..arr1()], mk(x))", {}},
             {"arrs([..[g2()]], mk(x))", {}},
             {"opts(.some([..arr1()][0]), mk(x))", {}},
             {"opts(.some(g2() + g2()), mk(x))", {}},
             {"arrs([..[g2(), g2()]], mk(x))", {"NX0401"}},
             {"arrs([..arr1(), ..arr1()], mk(x))", {"NX0401"}},
             {"opts(.some([..arr1()]), mk(x))", {"NX0401"}}}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(solved_codes(statements), codes);
    }
}

// A literal or an operator that is typed before its type is solved takes it after.
TEST(AnalysisGenericTypes, AValueTypedBeforeItsTypeIsSolvedIsCheckedAgainstIt) {
    using Codes = std::vector<std::string>;
    for (const auto& [statements, codes] : std::vector<std::pair<std::string_view, Codes>>{
             {"keep(.some(1), .some(b))", {"NX0401"}},
             {"keep(.some(1 + 2), .some(b))", {"NX0404"}},
             {"keep(.some(-x), .some(b))", {"NX0404"}},
             {"keep(.some(-(1 + 2)), .some(x))", {"NX0404"}},
             {"keep(.some(-1), .some(x))", {"NX0403"}},
             {"keep(.some(match o { .some(v) => 1, .none => 2 }), .some(b))", {"NX0401", "NX0401"}},
             {"keep(.some([1][0]), .some(b))", {"NX0401"}},
             {"keep(.some([1][0]), .some(x))", {}},
             {"keep(.some(1 + 2), .none)", {"NX0405"}},
             {"keep(.some(match o { .some(v) => 1, .none => 2 }), .some(x))", {}}}) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(solved_codes(statements), codes);
    }
}

TEST(AnalysisGenericTypes, APartThatOneValueLeavesOpenIsSolvedByAnother) {
    for (const std::string_view statements :
         {"keep(.some(Two.none), .some(Two.one(x)))", "keep(.some(Two.none), .some(.one(x)))",
          "keep(.some(id(Two.none)), .some(Two.one(x)))", "keep(res(.some(.a))?, .some(E.a))"}) {
        SCOPED_TRACE(statements);
        const Typed typed =
            solved(std::format("fn h(x: u8) throws(E) {{\n    {}\n}}\n", statements));
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
    }
    EXPECT_EQ(solved_codes("let r = tri(.some(Two.none), mk(Two.one(x)))\nwant(r)"),
              std::vector<std::string>{"NX0401"});
    EXPECT_EQ(solved_codes("let r = tri(.some(Two.none), mk(Two.one(x)))\nlet s: Two<u8> = r"),
              std::vector<std::string>{});
    EXPECT_EQ(solved_codes("_ = tri(.some(Two.none), mk(Two.none))"),
              std::vector<std::string>{"NX0405"});
}

TEST(AnalysisGenericTypes, NoRecordedTableHoldsAPlaceholderForASolvedUse) {
    for (const std::string_view statements :
         {"opts(none_of(), mk(x))", "opts((none_of()), mk(x))",
          "opts(match o { .some(v) => none_of(), .none => .none }, mk(x))",
          "opts(match o { .some(v) => .none, .none => .some(x) }, mk(x))", "twos(Two.none, mk(x))",
          "opts(Option.none, mk(x))", "opts(Option.some(.a), mk(E.a))",
          "opts(low() catch .none, mk(x))", "opts(low() catch Option.none, mk(x))",
          "opts(.some([.none][0]), mk(Option.some(x)))", "vs([.none], mk(x))",
          "let r = tri(.some(Two.none), mk(Two.one(x)))", "keep(.some(1 + 2), .some(x))",
          "keep(.some(1), .some(2 - x))"}) {
        SCOPED_TRACE(statements);
        const Typed typed =
            solved(std::format("fn f(x: u8, o: Option<u8>) {{\n    {}\n}}\n", statements));
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
    }
    const Typed typed = solved("fn h(x: u8) throws(E) {\n    opts(low()?, mk(x))\n}\n");
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
}

// The view that an argument forms stays recorded when its values take their types afterwards.
TEST(AnalysisGenericTypes, AFilledViewArgumentKeepsItsConversion) {
    for (const std::string_view statements :
         {"vs([Option.some(x)], mk(x))", "vs([.none], mk(x))", "vs([Option.none], mk(x))",
          "vs([..arr1()], mk(x))"}) {
        SCOPED_TRACE(statements);
        const Typed typed = solved(std::format("fn f(x: u8) {{\n    {}\n}}\n", statements));
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
        std::vector<std::string> views;
        for (const auto& info : typed.analysis.modules.front().expressions) {
            if (info && info->converted) {
                views.push_back(
                    typed.analysis.types.spell(*info->converted, typed.checked.resolution));
            }
        }
        EXPECT_EQ(views, std::vector<std::string>{"View<Option<u8>>"});
    }
}

constexpr std::string_view kPick{"fn pick<T>(take a: T, take b: T) -> T { return a }\n"
                                 "fn keep<T>(take a: Option<T>, take b: Option<T>) {}\n"
                                 "fn arrays<T>(take a: [Option<T>; 1], take b: Option<T>) {}\n"
                                 "enum Two<T> { one(T), none }\n"
                                 "struct Box<T> { v: T }\n"
                                 "fn twos<T>(take a: Two<Option<T>>, take b: Option<T>) {}\n"
                                 "fn boxes<T>(take a: Box<Option<T>>, take b: Option<T>) {}\n"};

TEST(AnalysisGenericTypes, NoRecordedTypeHoldsHandedOff) {
    for (const std::string_view statements :
         {"_ = pick([Option.none], [Option.some(1)])", "_ = pick(Option.none, Option.some(1))",
          "keep(.none, .some(x))", "keep(.some(1), .some(x))", "arrays([.none], .some(x))",
          "arrays([..[.none]], .some(x))", "keep((.none), .some(x))",
          "keep(match o { .some(v) => .none, .none => .none }, .some(x))",
          "twos(.one(.none), .some(x))", "twos(Two.one(.none), .some(x))",
          "boxes(Box { v: .none }, .some(x))"}) {
        SCOPED_TRACE(statements);
        const Typed typed =
            type_check({{.path = "main",
                         .text = std::format("{}fn f(x: u8, o: Option<u8>) {{\n    {}\n}}\n", kPick,
                                             statements)}});
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
    }
}

// A literal that takes its type after it is typed is still checked against it.
TEST(AnalysisGenericTypes, AFilledLiteralIsStillChecked) {
    EXPECT_EQ(codes_in_body(kPick, "let x: u8 = 1\nkeep(.some(300), .some(x))"),
              std::vector<std::string>{"NX0403"});
}

// A length through a field of a generic struct is a number that slice 5 could not read, and is
// evaluated now: 2 here.
constexpr std::string_view kOpenN{"struct Open<T> { n: T }\n"
                                  "const open: Open<usize> = Open { n: 2 }\n"};

[[nodiscard]] Typed with_open_n(std::string_view declarations) {
    return type_check({{.path = "main", .text = std::format("{}{}", kOpenN, declarations)}});
}

TEST(AnalysisGenericTypes, ALengthThroughAGenericFieldIsEvaluated) {
    const Typed wrong = with_open_n("fn f(a: [u8; open.n]) {\n    let b: [u8; 3] = a\n}\n");
    EXPECT_EQ(reported(wrong), (std::vector<Reported>{{"NX0401", "main", 4}}));
    const Typed right = with_open_n("fn f(a: [u8; open.n]) {\n    let b: [u8; 2] = a\n}\n");
    EXPECT_EQ(reported(right), std::vector<Reported>{});
}

TEST(AnalysisGenericTypes, AnAssertThroughAGenericFieldIsEvaluated) {
    const Typed wrong = with_open_n("comptime assert(open.n == 3)\n");
    EXPECT_EQ(reported(wrong), (std::vector<Reported>{{"NX0703", "main", 3}}));
    const Typed right = with_open_n("comptime assert(open.n == 2)\n");
    EXPECT_EQ(reported(right), std::vector<Reported>{});
}

// A length that reads what nothing fixes is NX0405 where the value is made, has no value and no
// open length, and the array is of no known type.
TEST(AnalysisGenericTypes, ALengthThatReadsWhatNothingFixesHasNoValue) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "enum Gap<T> { g, held(T) }\n"
                                             "const b = Gap.g.value\n"
                                             "fn f(a: [u8; b.value]) {}\n"
                                             "comptime assert(b.value == 4)\n"}});
    EXPECT_EQ(reported(typed), (std::vector<Reported>{{"NX0405", "main", 2}}));
    for (const std::string& record : analysis_fixture::open_records(typed)) {
        EXPECT_FALSE(record.contains("open length")) << record;
    }
}

// The known gaps of slice 5 (ADR 0012, Consequences) with a length that is read through a field of
// a generic struct in the place of one that slice 5 left open: each is reported once, at the value
// that does not go with what came before, NX0401 but for a number that does not fit (NX0403).
TEST(AnalysisGenericTypes, TheKnownGapsOfSliceFiveAreRejected) {
    struct Row {
        std::string_view statements;
        std::uint64_t line;  // of the statements, from 1
        std::string_view code = "NX0401";
    };

    const std::vector<Row> rows{
        // Two variables that are tied only by a value.
        {.statements = "var z = a\nvar u = z\nz = x\nu = y", .line = 4},
        {.statements = "var z = w.n\nvar u = z\nz = x\nu = y", .line = 4},
        // A field of a generic struct.
        {.statements = "var z = Open { n: a }\nz.n = x\nz.n = y", .line = 3},
        {.statements = "var z = Open { n: w.n }\nvar u = z.n\nz.n = x\nu = y", .line = 4},
        // Assignments at two depths.
        {.statements = "var z = [a]\nz[0] = x\nz = [y]", .line = 3},
        {.statements = "var z = [w.n]\nz[0] = x\nz = [y]", .line = 3},
        // A number that does not fit what a later value says, and one that literals give through
        // an index.
        {.statements = "let z = [n8.n, 300, byte]", .line = 1, .code = "NX0403"},
        {.statements = "let z = [nb.n, arr[0], true]", .line = 1},
        {.statements = "let z = [a, 300]", .line = 1},
        {.statements = "let z = [w.n, arr[0]]", .line = 1},
    };
    constexpr std::string_view kHead{
        "fn f(a: [u8; open.n], x: [u8; 2], y: [u8; 3], "
        "w: Open<[u8; open.n]>, n8: Open<u8>, nb: Open<bool>, byte: u8) {\n"};
    for (const Row& row : rows) {
        SCOPED_TRACE(row.statements);
        const Typed typed =
            with_open_n(std::format("const arr = [1, 2]\n{}{}\n}}\n", kHead, row.statements));
        // kOpenN and arr are three lines, and the statements begin on the line after the head.
        EXPECT_EQ(reported(typed),
                  (std::vector<Reported>{{std::string{row.code}, "main", 4 + row.line}}));
    }
}

}  // namespace
