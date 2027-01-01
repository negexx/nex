// Constraint names, interface signatures and NX0604 (slice 6 spec, Type constraints).
#include "analysis/analysis.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::AccessMode;
using nex::analysis::TypeKind;
using nex::analysis::detail::constraints_of;
using nex::analysis::detail::Context;
using nex::analysis::detail::declare_types;
using nex::analysis::detail::FnTypes;
using nex::analysis::detail::make_context;
using nex::analysis::detail::meets_constraints;
using nex::analysis::detail::ParamConstraints;
using nex::names::SymbolId;

// A name that is no interface and no built-in constraint is NX0401 in a constraint, a conformance
// and an impl, each at that name.
TEST(AnalysisConstraints, ANameThatIsNoConstraintIsNX0401) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct P { x: u8 }\n"
                                             "fn f<T: P>(take x: T) {}\n"
                                             "struct Q: P {}\n"
                                             "impl P for Q {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{
                  {"NX0401", "main", 2}, {"NX0401", "main", 3}, {"NX0401", "main", 4}}));
}

// Copy and Ordered are satisfied by built-in types alone: declaring either is NX0604 (G6 and the
// ruling for Ordered).
TEST(AnalysisConstraints, DeclaringOrderedOrCopyIsNX0604) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct V: Ordered { x: u8 }\n"
                                             "impl Copy for V {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{"NX0604", "main", 1}, {"NX0604", "main", 2}}));
}

TEST(AnalysisConstraints, AnEnumThatDeclaresCopyIsNX0604) {
    EXPECT_EQ(type_errors("enum E: Copy { a }\n"), (std::vector<Reported>{{"NX0604", "main", 1}}));
}

// A user interface of a built-in name replaces that name in its module, as any declaration does
// under name lookup. This is the final behaviour (ADR 0014, known gaps), not a diagnostic that is
// still missing: S declares the interface and not the built-in one, and T: Copy gives no copy.
TEST(AnalysisConstraints, AUserInterfaceNamedOrderedOrCopyShadowsTheBuiltInOne) {
    EXPECT_EQ(type_errors("interface Ordered {}\nstruct S: Ordered {}\n"), std::vector<Reported>{});
    EXPECT_EQ(type_errors("interface Copy {}\n"
                          "fn keep<T: Copy>(a: T) -> T {\n    return a\n}\n"
                          "fn f(x: u8) {\n    _ = keep(x)\n}\n"),
              (std::vector<Reported>{{"NX0404", "main", 3}, {"NX0601", "main", 6}}));
}

// As a constraint of a parameter, either name is as good as an interface.
TEST(AnalysisConstraints, CopyAndOrderedOnAParameterAreNotNX0604) {
    EXPECT_EQ(type_errors("fn f<T: Ordered + Copy>(take x: T) {}\n"), std::vector<Reported>{});
}

// The generic parameters of the function f of a program that has no name error, with the
// constraints that each declares.
class Parameters {
public:
    explicit Parameters(std::string_view text)
        : checked_(names_fixture::check_one(std::string{text})),
          context_(make_context(checked_.map, checked_.package, checked_.resolution, {})) {}

    [[nodiscard]] const names_fixture::Checked& checked() const { return checked_; }

    [[nodiscard]] const ParamConstraints& constraints(std::uint32_t index) {
        return constraints_of(context_, parameter(index));
    }

    [[nodiscard]] std::vector<std::string> interfaces(std::uint32_t index) {
        std::vector<std::string> names;
        for (const SymbolId each : constraints(index).interfaces) {
            names.push_back(nex::names::symbol(checked_.resolution, each).name);
        }
        return names;
    }

private:
    [[nodiscard]] SymbolId parameter(std::uint32_t index) const {
        return context_.queries
            .declared(nex::names::ModuleId{.index = 0}, nex::names::SymbolKind::generic_param,
                      nex::FnId{.index = 0}, index)
            .value_or(SymbolId{});
    }

    names_fixture::Checked checked_;
    Context context_;
};

constexpr std::string_view kParameters{
    "interface I { fn a() }\n"
    "interface J {}\n"
    "struct P { x: u8 }\n"
    "fn f<T: Ordered + J + I + Copy, U: I + P, V>(take x: T) {}\n"};

// What a parameter declares: the two built-in constraints as flags.
TEST(AnalysisConstraints, AParameterDeclaresTheTwoBuiltInConstraintsAsFlags) {
    Parameters declared{kParameters};
    ASSERT_EQ(names_fixture::reported(declared.checked()), std::vector<Reported>{});
    EXPECT_TRUE(declared.constraints(0).copy);
    EXPECT_TRUE(declared.constraints(0).ordered);
    EXPECT_FALSE(declared.constraints(1).copy);
    EXPECT_FALSE(declared.constraints(1).ordered);
    EXPECT_FALSE(declared.constraints(2).copy);
}

// The interfaces in the order written, and nothing for a name that is no constraint: P is left out
// (NX0401 is reported where it is written).
TEST(AnalysisConstraints, AParameterDeclaresItsInterfacesInOrder) {
    Parameters declared{kParameters};
    ASSERT_EQ(names_fixture::reported(declared.checked()), std::vector<Reported>{});
    EXPECT_EQ(declared.interfaces(0), (std::vector<std::string>{"J", "I"}));
    EXPECT_EQ(declared.interfaces(1), std::vector<std::string>{"I"});
    EXPECT_EQ(declared.interfaces(2), std::vector<std::string>{});
}

// Found once: the answer is the same object, and the first answer is still valid.
TEST(AnalysisConstraints, TheConstraintsOfAParameterAreFoundOnce) {
    Parameters declared{kParameters};
    ASSERT_EQ(names_fixture::reported(declared.checked()), std::vector<Reported>{});
    const ParamConstraints& first = declared.constraints(0);
    EXPECT_EQ(&declared.constraints(0), &first);
    EXPECT_EQ(first.interfaces.size(), 2U);
}

// Only a walker knows which types are Copy: in a context that none has registered with, no type is.
TEST(AnalysisConstraints, WithoutAWalkerNoTypeMeetsCopy) {
    const names_fixture::Checked checked =
        names_fixture::check_one("fn f<T: Copy, U: Ordered>(take x: T, take y: U) {}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    const auto meets = [&context](std::uint32_t index) {
        const std::optional<SymbolId> parameter = context.queries.declared(
            nex::names::ModuleId{.index = 0}, nex::names::SymbolKind::generic_param,
            nex::FnId{.index = 0}, index);
        return parameter &&
               meets_constraints(context, context.result.types.of(TypeKind::u8), *parameter);
    };
    EXPECT_FALSE(meets(0));
    EXPECT_TRUE(meets(1));
}

// The signatures of an interface are typed with its generic parameters, by method symbol, and are
// not among the functions that a call can name.
TEST(AnalysisConstraints, TheSignaturesOfAnInterfaceAreKept) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface I {\n"
                                 "    fn a(x: u8) -> bool\n"
                                 "    static fn b<T>(take y: T) -> T throws(u8)\n"
                                 "}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    const std::optional<SymbolId> interface = context.queries.declared(
        nex::names::ModuleId{.index = 0}, nex::names::SymbolKind::interface, nex::InterfaceId{});
    ASSERT_TRUE(interface.has_value());
    const std::vector<SymbolId> methods = context.queries.interface_methods(*interface);
    ASSERT_EQ(methods.size(), 2U);
    EXPECT_FALSE(context.declared.functions.find(methods[0]).has_value());
    EXPECT_FALSE(context.declared.functions.find(methods[1]).has_value());
    ASSERT_EQ(context.declared.interface_methods.size(), 2U);

    const FnTypes& a = context.declared.interface_methods.at(methods[0]);
    ASSERT_EQ(a.params.size(), 1U);
    EXPECT_EQ(context.result.types.get(a.params[0]).kind, TypeKind::u8);
    EXPECT_EQ(context.result.types.get(a.result).kind, TypeKind::boolean);
    EXPECT_FALSE(a.throws.has_value());

    const FnTypes& b = context.declared.interface_methods.at(methods[1]);
    ASSERT_EQ(b.params.size(), 1U);
    EXPECT_EQ(b.modes, std::vector<AccessMode>{AccessMode::take});
    EXPECT_EQ(context.result.types.get(b.params[0]).kind, TypeKind::generic_param);
    EXPECT_EQ(b.result, b.params[0]);
    ASSERT_TRUE(b.throws.has_value());
    EXPECT_EQ(context.result.types.get(*b.throws).kind, TypeKind::u8);
}

// ----- Constraints and views at uses (slice 6 spec, Type constraints) -----

constexpr std::string_view kMin{"fn min<T: Ordered + Copy>(a: T, b: T) -> T {\n"
                                "    return a\n"
                                "}\n"};

TEST(AnalysisConstraints, MinOverOrderedScalars) {
    EXPECT_EQ(type_errors(std::string{kMin} + "fn f(a: u32, b: usize, c: i8) {\n"
                                              "    _ = min(a, a)\n"
                                              "    _ = min(b, b)\n"
                                              "    _ = min(c, c)\n"
                                              "}\n"),
              std::vector<Reported>{});
}

// Ordered holds for the integer types alone: not for a float, a struct or a bool.
TEST(AnalysisConstraints, MinOverFloatsOrAStructIsNX0601) {
    EXPECT_EQ(type_errors(std::string{kMin} + "struct P {}\n"
                                              "fn f(a: f64, p: P, c: bool) {\n"
                                              "    _ = min(a, a)\n"
                                              "    _ = min(p, p)\n"
                                              "    _ = min(c, c)\n"
                                              "}\n"),
              (std::vector<Reported>{
                  {"NX0601", "main", 6}, {"NX0601", "main", 7}, {"NX0601", "main", 8}}));
}

// Copy holds for what the reference marks Yes: a view and an Option of one are Copy, a struct and
// an array are not.
TEST(AnalysisConstraints, CopyHoldsForTheCopyTypesOfTheReference) {
    const std::string keep{"fn keep<T: Copy>(x: T) {}\n"
                           "struct P {}\n"
                           "enum Plain { a, b }\n"
                           "enum Held { a(u8) }\n"};
    EXPECT_EQ(type_errors(keep + "fn f(p: Plain, o: Option<u8>, v: View<u8>, s: str, n: f32) {\n"
                                 "    keep(p)\n"
                                 "    keep(o)\n"
                                 "    keep(n)\n"
                                 "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(keep + "fn f(p: P, h: Held, a: [u8; 2], s: String, o: Option<P>) {\n"
                                 "    keep(p)\n"
                                 "    keep(take h)\n"
                                 "    keep(take a)\n"
                                 "    keep(s)\n"
                                 "    keep(o)\n"
                                 "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 6},
                                     {"NX0601", "main", 7},
                                     {"NX0601", "main", 8},
                                     {"NX0601", "main", 9},
                                     {"NX0601", "main", 10}}));
}

constexpr std::string_view kShape{"interface Shape { fn area() -> u32 }\n"
                                  "fn total<T: Shape>(take s: T) -> u32 {\n"
                                  "    return s.area()\n"
                                  "}\n"};

TEST(AnalysisConstraints, ASatisfiedInterfaceConstraint) {
    EXPECT_EQ(type_errors(std::string{kShape} + "struct Sq: Shape {\n"
                                                "    fn area() -> u32 { return 1 }\n"
                                                "}\n"
                                                "fn f() {\n"
                                                "    _ = total(Sq {})\n"
                                                "}\n"),
              std::vector<Reported>{});
    // An impl declares it as well.
    EXPECT_EQ(type_errors(std::string{kShape} + "struct Sq {\n"
                                                "    fn area() -> u32 { return 1 }\n"
                                                "}\n"
                                                "impl Shape for Sq {}\n"
                                                "fn f() {\n"
                                                "    _ = total(Sq {})\n"
                                                "}\n"),
              std::vector<Reported>{});
}

// Matching methods without a declaration do not conform.
TEST(AnalysisConstraints, ConformanceByAccidentIsNX0601) {
    EXPECT_EQ(type_errors(std::string{kShape} + "struct Sq {\n"
                                                "    fn area() -> u32 { return 1 }\n"
                                                "}\n"
                                                "fn f() {\n"
                                                "    _ = total(Sq {})\n"
                                                "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 9}}));
}

// A broken conformance still counts, so a mistake is said once, at the declaration.
TEST(AnalysisConstraints, ABrokenConformanceStillSatisfiesTheConstraint) {
    EXPECT_EQ(type_errors(std::string{kShape} + "struct Sq: Shape {}\n"
                                                "fn f() {\n"
                                                "    _ = total(Sq {})\n"
                                                "}\n"),
              (std::vector<Reported>{{"NX0603", "main", 5}}));
}

// A view, a holder of one and an Option of one are rejected as arguments of a user generic; the
// built-in Option and Result keep holding views.
TEST(AnalysisConstraints, TheViewTableOfTheSpec) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "struct Box<T> { v: T }\n"
                          "fn a(x: Box<View<u8>>) {}\n"
                          "fn b(x: Box<Option<View<u8>>>) {}\n"
                          "fn c(x: Option<View<u8>>) {}\n"
                          "fn d(x: Result<View<u8>, IoError>) {}\n"),
              (std::vector<Reported>{{"NX0602", "main", 3}, {"NX0602", "main", 4}}));
}

TEST(AnalysisConstraints, WhatHoldsAViewIsFoundThroughDeclarations) {
    // The field of Holder and that of Slice are wrong themselves (NX0208). Each is the one report,
    // whatever the struct is an argument of (ADR 0022).
    const std::string declarations{"struct Box<T> { v: T }\n"
                                   "struct Holder { v: View<u8> }\n"
                                   "struct Deep { h: Vec<Holder> }\n"
                                   "struct Slice<T> { v: View<T> }\n"
                                   "enum Pick { a(Holder), b }\n"};
    EXPECT_EQ(type_errors(declarations + "fn a(x: Box<Holder>) {}\n"
                                         "fn b(x: Box<Deep>) {}\n"
                                         "fn c(x: Box<Slice<u8>>) {}\n"
                                         "fn d(x: Box<Pick>) {}\n"
                                         "struct S { x: Box<Holder> }\n"
                                         // An argument that holds a view is NX0602 as before.
                                         "fn e(x: Box<str>) {}\n"
                                         "fn f(x: Box<[View<u8>; 2]>) {}\n"
                                         "fn g(x: Box<ViewMut<u8>>) {}\n"),
              (std::vector<Reported>{{"NX0208", "main", 2},
                                     {"NX0208", "main", 4},
                                     {"NX0602", "main", 11},
                                     {"NX0602", "main", 12},
                                     {"NX0602", "main", 13}}));
    // What holds none is accepted, and so is a view that no argument names.
    EXPECT_EQ(type_errors("struct Box<T> { v: T }\n"
                          "fn a(x: Box<u8>) {}\n"
                          "fn b(x: Box<Option<u8>>) {}\n"
                          "fn c(v: View<u8>, w: str) {\n"
                          "    let x: Option<View<u8>> = .some(v)\n"
                          "}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisConstraints, AViewArgumentIsNX0602NotNX0601) {
    EXPECT_EQ(type_errors("fn id<T: Copy>(take x: T) -> T {\n"
                          "    return x\n"
                          "}\n"
                          "fn f() -> usize {\n"
                          "    let l: [u8; 2] = [1, 2]\n"
                          "    let v = id(l[..])\n"
                          "    return v.len\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0602", "main", 6}}));
    // A parameter that also has a constraint: the view rule is said first, and alone.
    EXPECT_EQ(type_errors("fn both<T: Ordered>(take x: T) {}\n"
                          "fn f(v: View<u8>) {\n"
                          "    both(v)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0602", "main", 3}}));
    // As a type argument of a literal, a case and a static call.
    const std::string boxes{"struct Box<T> {\n"
                            "    v: T\n"
                            "    static fn of(take t: T) -> Box<T> { return Box { v: t } }\n"
                            "}\n"
                            "enum Two<T> { one(T), none }\n"};
    EXPECT_EQ(type_errors(boxes + "fn f(v: View<u8>) {\n"
                                  "    _ = Box { v: v }\n"
                                  "    _ = Two.one(v)\n"
                                  "    _ = Box.of(v)\n"
                                  "}\n"),
              (std::vector<Reported>{
                  {"NX0602", "main", 7}, {"NX0602", "main", 8}, {"NX0602", "main", 9}}));
}

// The argument is written once, and what is made of it afterwards says nothing more.
TEST(AnalysisConstraints, AWrongTypeArgumentIsReportedWhereItIsWritten) {
    const std::string box{"struct Box<T: Ordered> { v: T }\n"};
    EXPECT_EQ(type_errors(box + "fn f(b: Box<f64>) {\n"
                                "    let x: f64 = b.v\n"
                                "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 2}}));
    // An alias is checked at its target, not where it is named.
    EXPECT_EQ(type_errors(box + "type F = Box<f64>\n"
                                "fn f(a: F, b: F) {}\n"),
              (std::vector<Reported>{{"NX0601", "main", 2}}));
    // In a body, with the body: once for the annotation, and none for a literal that it gives.
    EXPECT_EQ(type_errors(box + "fn f() {\n"
                                "    let b: Box<f64> = Box { v: 1.5 }\n"
                                "    let x: f64 = b.v\n"
                                "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 3}}));
    // After the wrong instance, its members and methods are checked as for any other, and say
    // nothing more.
    EXPECT_EQ(type_errors("struct Box<T: Ordered> {\n"
                          "    v: T\n"
                          "    fn get() -> u8 { return 1 }\n"
                          "    fn with(n: u8) -> u8 { return n }\n"
                          "}\n"
                          "fn f() {\n"
                          "    let b: Box<f64> = Box { v: 1.5 }\n"
                          "    let x: f64 = b.v\n"
                          "    _ = b.get()\n"
                          "    _ = b.with(1)\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 7}}));
    // A literal that is given no type names its own arguments, and is one use.
    EXPECT_EQ(type_errors(box + "fn f(a: f64) {\n"
                                "    let b = Box { v: a }\n"
                                "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 3}}));
}

// Each place that writes the type says it, and a field, a payload and a result are such places.
TEST(AnalysisConstraints, EveryPlaceThatWritesAWrongTypeSaysIt) {
    const std::string box{"struct Box<T: Ordered> { v: T }\n"};
    EXPECT_EQ(type_errors(box + "struct S { b: Box<f64> }\n"
                                "enum E { a(Box<bool>), b }\n"
                                "fn r() -> Box<f32> { return r() }\n"
                                "fn t() throws(Box<f64>) {}\n"),
              (std::vector<Reported>{{"NX0601", "main", 2},
                                     {"NX0601", "main", 3},
                                     {"NX0601", "main", 4},
                                     {"NX0601", "main", 5}}));
    // Inside another type, and as an argument of a generic that is not constrained.
    EXPECT_EQ(type_errors(box + "fn f(x: Option<Box<f64>>, y: Vec<Box<u8>>) {}\n"),
              (std::vector<Reported>{{"NX0601", "main", 2}}));
}

// A method called on a receiver binds its own parameters only: those of the receiver's type were
// written, and checked there.
TEST(AnalysisConstraints, AMethodOnAReceiverChecksItsOwnParametersOnly) {
    const std::string declarations{"struct Box<T: Ordered> {\n"
                                   "    v: T\n"
                                   "    fn with<U: Copy>(take u: U) -> U { return u }\n"
                                   "}\n"};
    EXPECT_EQ(type_errors(declarations + "fn f(b: Box<u8>, s: String) {\n"
                                         "    _ = b.with(1)\n"
                                         "    _ = b.with(take s)\n"
                                         "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 7}}));
    // A static call infers the struct's parameters itself.
    const std::string statics{"struct Box<T: Ordered> {\n"
                              "    v: T\n"
                              "    static fn of(take t: T) -> Box<T> { return Box { v: t } }\n"
                              "}\n"
                              "enum Two<T: Ordered> { one(T), none }\n"};
    EXPECT_EQ(type_errors(statics + "fn f(a: f64) {\n"
                                    "    _ = Box.of(a)\n"
                                    "    _ = Box { v: a }\n"
                                    "    _ = Two.one(a)\n"
                                    "    _ = Box.of(1)\n"
                                    "}\n"),
              (std::vector<Reported>{
                  {"NX0601", "main", 7}, {"NX0601", "main", 8}, {"NX0601", "main", 9}}));
}

// What is in error is said where it is, and not again where it is used.
TEST(AnalysisConstraints, AnArgumentInErrorIsNotCheckedAgain) {
    const std::string declarations{std::string{kMin} + "struct P {}\n"};
    EXPECT_EQ(type_errors(declarations + "fn f(x: f64) {\n"
                                         "    _ = min(x, \"a\".nope)\n"
                                         "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 6}}));
    EXPECT_EQ(type_errors(declarations + "fn f(p: P) {\n"
                                         "    _ = min(\"a\".nope, 1)\n"
                                         "    _ = min(p, \"a\".other)\n"
                                         "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 6}, {"NX0301", "main", 7}}));
    // The same for a view rule and a name that is no value: the first mistake is the only one.
    EXPECT_EQ(type_errors("fn id<T: Copy>(take x: T) -> T { return x }\n"
                          "fn f(v: View<u8>) {\n"
                          "    _ = id(\"a\".nope)\n"
                          "    _ = id(Option.some(\"a\".other))\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 3}, {"NX0301", "main", 4}}));
    // A written type with an error argument is the error, not a second report.
    EXPECT_EQ(type_errors("struct Box<T: Ordered> { v: T }\n"
                          "fn f(x: Box<Box<f64, f64>>) {}\n"),
              (std::vector<Reported>{{"NX0401", "main", 2}}));
}

TEST(AnalysisConstraints, ATypeParameterSatisfiesWhatItDeclares) {
    EXPECT_EQ(type_errors("fn g<U: Copy>(take u: U) {}\n"
                          "fn h<T: Ordered>(take t: T) { g(take t) }\n"
                          "fn k<T: Copy + Ordered>(take t: T) { g(t) }\n"),
              (std::vector<Reported>{{"NX0601", "main", 2}}));
    EXPECT_EQ(type_errors("interface I { fn m() -> u8 }\n"
                          "interface J { fn n() -> u8 }\n"
                          "fn g<U: I>(take u: U) {}\n"
                          "fn h<T: J>(take t: T) { g(take t) }\n"
                          "fn k<T: J + I>(take t: T) { g(take t) }\n"
                          "fn l<T: Ordered>(take t: T) { g(take t) }\n"),
              (std::vector<Reported>{{"NX0601", "main", 4}, {"NX0601", "main", 6}}));
    // A type parameter written as the argument of a constrained struct needs the same.
    EXPECT_EQ(type_errors("struct Box<T: Ordered> { v: T }\n"
                          "fn a<T>(x: Box<T>) {}\n"
                          "fn b<T: Ordered>(x: Box<T>) {}\n"
                          "struct Pair<T: Ordered> { a: Box<T> }\n"
                          "struct Bad<T> { a: Box<T> }\n"),
              (std::vector<Reported>{{"NX0601", "main", 2}, {"NX0601", "main", 5}}));
}

// The own parameters of the signature of an interface are checked at a call through a constraint
// as those of a method are, for an instance call and a static one.
constexpr std::string_view kChecked{"interface J {}\n"
                                    "interface I {\n"
                                    "    fn ordered<U: Ordered>(u: U)\n"
                                    "    static fn ordered_of<U: Ordered>(u: U)\n"
                                    "    fn copied<U: Copy>(take u: U)\n"
                                    "    fn joined<U: J>(u: U)\n"
                                    "    fn any<V, U>(take v: V, take u: U)\n"
                                    "    static fn any_of<U>(u: U)\n"
                                    "    fn get<U: Ordered>() -> U\n"
                                    "    static fn make<U: Ordered>() -> U\n"
                                    "}\n"};

[[nodiscard]] std::vector<Reported> checked_reports(std::string_view functions) {
    return type_errors(std::string{kChecked} + std::string{functions});
}

TEST(AnalysisConstraints, ACallThroughAConstraintChecksTheSignaturesConstraints) {
    EXPECT_EQ(checked_reports("fn f<T: I>(x: T, take s: String) {\n"
                              "    x.ordered(true)\n"
                              "    T.ordered_of(1.5)\n"
                              "    x.copied(take s)\n"
                              "    x.joined(1)\n"
                              "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 13},
                                     {"NX0601", "main", 14},
                                     {"NX0601", "main", 15},
                                     {"NX0601", "main", 16}}));
    EXPECT_EQ(checked_reports("struct P {}\n"
                              "impl J for P {}\n"
                              "fn f<T: I>(x: T, p: P) {\n"
                              "    x.ordered(1)\n"
                              "    T.ordered_of(2)\n"
                              "    x.copied(true)\n"
                              "    x.joined(p)\n"
                              "    x.any(take p, 1.5)\n"
                              "}\n"),
              std::vector<Reported>{});
}

// What only the expected type fixes is checked too.
TEST(AnalysisConstraints, AnExpectedTypeIsCheckedAgainstTheSignaturesConstraints) {
    EXPECT_EQ(checked_reports("fn f<T: I>(x: T) {\n"
                              "    let a: f64 = x.get()\n"
                              "    let b: f64 = T.make()\n"
                              "    let c: u8 = x.get()\n"
                              "    let d: u8 = T.make()\n"
                              "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 13}, {"NX0601", "main", 14}}));
}

// A view is NX0602, and that before NX0601.
TEST(AnalysisConstraints, AViewArgumentOfACallThroughAConstraintIsNX0602) {
    EXPECT_EQ(checked_reports("fn f<T: I>(x: T, v: View<u8>) {\n"
                              "    x.any(1, v)\n"
                              "    T.any_of(Option.some(v))\n"
                              "    x.ordered(v)\n"
                              "}\n"),
              (std::vector<Reported>{
                  {"NX0602", "main", 13}, {"NX0602", "main", 14}, {"NX0602", "main", 15}}));
}

// A type parameter of the caller satisfies what it declares, and a use is said once.
TEST(AnalysisConstraints, ACallThroughAConstraintTakesAParameterThatDeclaresTheConstraint) {
    EXPECT_EQ(checked_reports("fn f<T: I, W, V: Ordered>(x: T, w: W, v: V) {\n"
                              "    x.ordered(v)\n"
                              "    x.ordered(w)\n"
                              "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 14}}));
}

TEST(AnalysisConstraints, AnArgumentInErrorOfACallThroughAConstraintIsNotCheckedAgain) {
    EXPECT_EQ(checked_reports("fn f<T: I>(x: T) {\n"
                              "    x.ordered(\"a\".nope)\n"
                              "    T.ordered_of(\"a\".other)\n"
                              "}\n"),
              (std::vector<Reported>{{"NX0301", "main", 13}, {"NX0301", "main", 14}}));
}

// A conforming method does not make the call good: it is the signature that is checked, and no
// instance is listed for a program with the mistake.
TEST(AnalysisConstraints, AConformingMethodDoesNotLiftTheSignaturesConstraint) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "interface I { fn m<U: Ordered>(u: U) }\n"
                                             "struct S: I { fn m<U: Ordered>(u: U) {} }\n"
                                             "fn f<T: I>(x: T) { x.m(true) }\n"
                                             "fn g(s: S) { f(s) }\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{"NX0601", "main", 3}}));
    EXPECT_EQ(typed.analysis.instances.size(), 0U);
}

// A diagnostic in a signature stops the bodies, so it is the only one (plan decision D6).
TEST(AnalysisConstraints, ABadArgumentInASignatureStopsTheBodies) {
    EXPECT_EQ(type_errors("struct Box<T: Ordered> { v: T }\n"
                          "fn f(b: Box<f64>) {\n"
                          "    let y: bool = 1\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 2}}));
    // An annotation in a body is no signature: the bodies are checked.
    EXPECT_EQ(type_errors("struct Box<T: Ordered> { v: T }\n"
                          "fn f() {\n"
                          "    let b: Box<f64> = Box { v: 1.5 }\n"
                          "    let y: bool = 1\n"
                          "}\n"),
              (std::vector<Reported>{{"NX0601", "main", 3}, {"NX0401", "main", 4}}));
}

// A declaration with no constrained position costs nothing at its uses, and the checks are the
// same however many types hold the instance.
TEST(AnalysisConstraints, AGenericWithNoConstraintAcceptsWhatItIsGiven) {
    EXPECT_EQ(type_errors("fn id<T>(take x: T) -> T { return x }\n"
                          "struct Box<T> { v: T }\n"
                          "struct P {}\n"
                          "fn f(a: f64, p: P, c: bool) {\n"
                          "    _ = id(a)\n"
                          "    _ = id(take p)\n"
                          "    _ = Box { v: c }\n"
                          "    let b: Box<f64> = Box { v: 1.5 }\n"
                          "}\n"),
              std::vector<Reported>{});
}

// Types made over a program with a struct whose field is a view (Holder), one that holds a number
// (Plain) and a generic one (Box).
class ViewShapes {
public:
    ViewShapes()
        : checked_(names_fixture::check_one("struct Holder { v: View<u8> }\n"
                                            "struct Plain { v: u8 }\n"
                                            "struct Box<T> { v: T }\n")),
          context_(make_context(checked_.map, checked_.package, checked_.resolution, {})),
          u8_(context_.result.types.of(TypeKind::u8)),
          view_(of_kind(TypeKind::view, std::array{u8_})) {
        declare_types(context_);
    }

    [[nodiscard]] const names_fixture::Checked& checked() const { return checked_; }

    [[nodiscard]] nex::analysis::TypeRef u8() const { return u8_; }

    [[nodiscard]] nex::analysis::TypeRef view() const { return view_; }

    // A type of the kind with the arguments.
    [[nodiscard]] nex::analysis::TypeRef of_kind(TypeKind kind,
                                                 std::span<const nex::analysis::TypeRef> args) {
        nex::analysis::TypeTable& types = context_.result.types;
        return types.intern(nex::analysis::TypeData{
            .kind = kind, .arguments = types.list(args), .length = {}, .symbol = {}});
    }

    // The struct declared at that place, in the order written, over the arguments.
    [[nodiscard]] nex::analysis::TypeRef struct_at(std::uint32_t index,
                                                   std::span<const nex::analysis::TypeRef> args) {
        nex::analysis::TypeTable& types = context_.result.types;
        const auto symbol = context_.queries.declared(nex::names::ModuleId{.index = 0},
                                                      nex::names::SymbolKind::struct_type,
                                                      nex::StructId{.index = index});
        return types.intern(nex::analysis::TypeData{.kind = TypeKind::structure,
                                                    .arguments = types.list(args),
                                                    .length = {},
                                                    .symbol = symbol});
    }

    [[nodiscard]] bool bearing(nex::analysis::TypeRef type) {
        return nex::analysis::detail::view_bearing(context_, type);
    }

    // Whether the arguments of the type hold a view.
    [[nodiscard]] bool bearing_arguments(nex::analysis::TypeRef type) {
        return nex::analysis::detail::view_bearing(context_,
                                                   context_.result.types.get(type).arguments);
    }

private:
    names_fixture::Checked checked_;
    Context context_;
    nex::analysis::TypeRef u8_;
    nex::analysis::TypeRef view_;
};

TEST(AnalysisConstraints, ViewBearingIsFoundForScalarsViewsAndOptions) {
    ViewShapes shapes;
    ASSERT_EQ(names_fixture::reported(shapes.checked()), std::vector<Reported>{});
    EXPECT_FALSE(shapes.bearing(shapes.u8()));
    EXPECT_TRUE(shapes.bearing(shapes.view()));
    // An Option of one holds one too.
    EXPECT_TRUE(shapes.bearing(shapes.of_kind(TypeKind::option, std::array{shapes.view()})));
}

TEST(AnalysisConstraints, ViewBearingIsFoundOncePerTypeForStructs) {
    ViewShapes shapes;
    ASSERT_EQ(names_fixture::reported(shapes.checked()), std::vector<Reported>{});
    // The view is reported at the field of Holder, and not where Holder is named.
    EXPECT_FALSE(shapes.bearing(shapes.struct_at(0, {})));
    EXPECT_FALSE(shapes.bearing(shapes.struct_at(1, {})));
    EXPECT_FALSE(shapes.bearing(shapes.struct_at(2, std::array{shapes.u8()})));
    const nex::analysis::TypeRef boxed = shapes.struct_at(2, std::array{shapes.view()});
    EXPECT_TRUE(shapes.bearing(boxed));
    EXPECT_TRUE(shapes.bearing_arguments(boxed));
}

}  // namespace
