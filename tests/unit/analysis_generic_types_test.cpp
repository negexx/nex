// The recorded type arguments of generic uses (slice 6 spec, What slice 7 sees).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::GenericUse;
using nex::analysis::ListRef;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

// The types of a list, in its order.
[[nodiscard]] std::vector<TypeRef> elements(const TypeTable& types, ListRef list) {
    std::vector<TypeRef> found;
    std::vector<ListRef> left{list};  // the nodes to read, the next one last
    while (!left.empty()) {
        const nex::analysis::ListNode node = types.list_node(left.back());
        left.pop_back();
        if (node.height == 0) {
            for (std::size_t at = 0; at < node.count; ++at) {
                found.push_back(nex::analysis::value_at(node, at));
            }
            continue;
        }
        for (std::size_t at = node.count; at-- > 0;) {
            left.push_back(nex::analysis::child_at(node, at));
        }
    }
    return found;
}

// Each type of the list, spelled.
[[nodiscard]] std::vector<std::string> spelled(const Typed& typed, ListRef list) {
    std::vector<std::string> all;
    for (const TypeRef type : elements(typed.analysis.types, list)) {
        all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
    }
    return all;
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
    const Typed typed =
        type_check({{.path = "main",
                     .text = "struct W {\n    x: u8\n    fn one<U>(a: U) -> U { return a }\n}\n"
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
    EXPECT_TRUE(typed.analysis.handoffs.empty());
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
    EXPECT_TRUE(typed.analysis.handoffs.empty());
    const std::vector<std::pair<std::uint64_t, std::string>> expected{
        {4, "bool"}, {5, "u32"}, {6, "u8"}};
    for (const auto& [line, argument] : expected) {
        const GenericUse use = use_at(typed, line);
        EXPECT_EQ(name_of(typed, use), "Maybe");
        EXPECT_EQ(spelled(typed, use.type_arguments), std::vector<std::string>{argument});
        EXPECT_TRUE(spelled(typed, use.arguments).empty());
    }
}

}  // namespace
