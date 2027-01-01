// Methods of an enum body (ADR 0039) through every stage: names, the interface text, the checker,
// the ownership check, the lowering and the exports. Each expected value is worked out by hand.
#include "analysis/analysis.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "lower_fixture.hpp"
#include "names/render.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using Diagnostics = std::vector<Reported>;
using Strings = std::vector<std::string>;

[[nodiscard]] Reported in_main(std::string code, std::uint64_t line) {
    return Reported{.code = std::move(code), .module = "main", .line = line};
}

[[nodiscard]] Diagnostics name_errors(std::string text) {
    return names_fixture::reported(
        names_fixture::check({{.path = "main", .text = std::move(text)}}));
}

[[nodiscard]] std::string run_f(std::string text) {
    return lower_fixture::result_of(std::move(text), "main.f", {});
}

TEST(EnumMethods, AMethodNamedLikeACaseIsADuplicate) {
    EXPECT_EQ(name_errors("enum E {\n    a,\n    b,\n    fn b() {}\n}\n"),
              Diagnostics{in_main("NX0303", 4)});
    EXPECT_EQ(name_errors("enum E {\n    a,\n    fn g() {}\n    fn g() {}\n}\n"),
              Diagnostics{in_main("NX0303", 4)});
}

TEST(EnumMethods, NamesInABodyAreResolved) {
    EXPECT_EQ(name_errors("enum E {\n    a,\n    fn g() {\n        missing()\n    }\n}\n"),
              Diagnostics{in_main("NX0301", 4)});
    // A case is not in scope by its bare name.
    EXPECT_EQ(name_errors("enum E {\n    a,\n    fn g() {\n        let x = a\n    }\n}\n"),
              Diagnostics{in_main("NX0301", 4)});
}

TEST(EnumMethods, NamesInASignatureAreResolved) {
    EXPECT_EQ(name_errors("enum E {\n    a,\n    fn g(x: Missing) {}\n}\n"),
              Diagnostics{in_main("NX0301", 3)});
}

TEST(EnumMethods, TheInterfaceTextListsThePublicMethodsAndEveryConformance) {
    const names_fixture::Checked checked =
        names_fixture::check({{.path = "main",
                               .text = "interface A { fn one() -> u8 }\n"
                                       "interface B { fn two() -> u8 }\n"
                                       "pub enum E: A + B {\n"
                                       "    a,\n"
                                       "    pub fn one() -> u8 { return 1 }\n"
                                       "    pub fn two() -> u8 { return 2 }\n"
                                       "    fn hidden() {}\n"
                                       "}\n"}});
    ASSERT_EQ(names_fixture::reported(checked), Diagnostics{});
    EXPECT_EQ(nex::names::render_interface(checked.map, checked.package, checked.resolution),
              "module main\n"
              "  pub enum E: main.A + main.B\n"
              "    a\n"
              "    pub fn one() -> u8\n"
              "    pub fn two() -> u8\n");
}

TEST(EnumMethods, ATypeErrorInABodyIsReported) {
    EXPECT_EQ(type_errors("enum E {\n    a,\n    fn g() -> u8 {\n        return true\n    }\n}\n"),
              Diagnostics{in_main("NX0504", 4)});
}

TEST(EnumMethods, ACaseNameDoesNotNameAStaticFunction) {
    EXPECT_EQ(type_errors("enum E {\n    a,\n    static fn make() -> E { return .a }\n}\n"
                          "fn f() {\n    let x: E = .make()\n}\n"),
              Diagnostics{in_main("NX0301", 6)});
}

TEST(EnumMethods, AGenericEnumHasMethodsAndItsInstancesAreListed) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "enum M<T> {\n"
                                             "    full(T),\n"
                                             "    empty,\n"
                                             "    fn is_empty() -> bool {\n"
                                             "        return match self {\n"
                                             "            .full(_) => false,\n"
                                             "            .empty => true,\n"
                                             "        }\n"
                                             "    }\n"
                                             "}\n"
                                             "fn f() -> bool {\n"
                                             "    let m: M<u8> = .empty\n"
                                             "    return m.is_empty()\n"
                                             "}\n"}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(nex::analysis::render_instances(typed.analysis, typed.checked.resolution),
              "method main.M<u8>.is_empty\ntype main.M<u8>\n");
}

TEST(EnumMethods, AStaticMethodIsCalledThroughAnAliasOfAGenericEnum) {
    EXPECT_EQ(type_errors("enum M<T> {\n"
                          "    full(T),\n"
                          "    empty,\n"
                          "    static fn of(take x: T) -> M<T> { return .full(x) }\n"
                          "}\n"
                          "type Small = M<u8>\n"
                          "fn f() {\n"
                          "    let m = Small.of(3)\n"
                          "}\n"),
              Diagnostics{});
}

TEST(EnumMethods, AnEnumSatisfiesInterfacesWithItsOwnMethods) {
    constexpr std::string_view kInterfaces{"interface A { fn one() -> u8 }\n"
                                           "interface B { fn two() -> u8 }\n"
                                           "fn use_both<T: A + B>(x: T) -> u8 {\n"
                                           "    return x.one() + x.two()\n"
                                           "}\n"};
    EXPECT_EQ(type_errors(std::string{kInterfaces} +
                          "enum E: A + B {\n"
                          "    a,\n"
                          "    fn one() -> u8 { return 1 }\n"
                          "    fn two() -> u8 { return 2 }\n"
                          "}\n"
                          "fn f() -> u8 {\n    let e: E = .a\n    return use_both(e)\n}\n"),
              Diagnostics{});
    // The second interface of the list is checked as the first is.
    EXPECT_EQ(type_errors(std::string{kInterfaces} + "enum E: A + B {\n"
                                                     "    a,\n"
                                                     "    fn one() -> u8 { return 1 }\n"
                                                     "}\n"),
              Diagnostics{in_main("NX0603", 6)});
    EXPECT_EQ(type_errors(std::string{kInterfaces} + "struct S: A + B {\n"
                                                     "    fn two() -> u8 { return 2 }\n"
                                                     "}\n"),
              Diagnostics{in_main("NX0603", 6)});
    EXPECT_EQ(type_errors(std::string{kInterfaces} + "enum E: A + A {\n"
                                                     "    a,\n"
                                                     "    fn one() -> u8 { return 1 }\n"
                                                     "}\n"),
              Diagnostics{in_main("NX0303", 6)});
}

TEST(EnumMethods, AnArrayLengthInASignatureIsEvaluated) {
    EXPECT_EQ(type_errors("const kN: usize = 1 + 1\n"
                          "enum E {\n"
                          "    a,\n"
                          "    fn g(x: [u8; kN]) -> u8 { return x[1] }\n"
                          "}\n"
                          "fn f() {\n"
                          "    let e: E = .a\n"
                          "    _ = e.g([1, 2])\n"
                          "    _ = e.g([1, 2, 3])\n"
                          "}\n"),
              Diagnostics{in_main("NX0401", 9)});
}

// A constant that is typed by what a static method gives needs the lengths of its signature
// first. The struct is the oracle.
TEST(EnumMethods, AConstantThatCallsAMethodIsSaidAsForAStruct) {
    constexpr std::string_view kRest{"    static fn make() -> [u8; kN] { return [1, 2] }\n"
                                     "}\n"
                                     "const kX = T.make()\n"};
    const Diagnostics of_struct = type_errors(
        std::string{"const kN: usize = 1 + 1\nstruct T {\n    v: u8\n"} + std::string{kRest});
    const Diagnostics of_enum =
        type_errors(std::string{"const kN: usize = 1 + 1\nenum T {\n    v\n"} + std::string{kRest});
    EXPECT_FALSE(of_struct.empty());
    EXPECT_EQ(of_enum, of_struct);
}

TEST(EnumMethods, TheViewRulesApplyToASignature) {
    EXPECT_EQ(type_errors("enum E {\n    a,\n    fn g(w: ViewMut<u8>) {}\n}\n"),
              Diagnostics{in_main("NX0208", 3)});
}

TEST(EnumMethods, OwnershipIsCheckedInABody) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn consume(take b: Vec<u8>) {}\n"
                                             "enum E {\n"
                                             "    a,\n"
                                             "    fn g(take b: Vec<u8>) {\n"
                                             "        consume(take b)\n"
                                             "        consume(take b)\n"
                                             "    }\n"
                                             "}\n"}});
    ASSERT_EQ(typed.analysis.diagnostics.size(), 0U);
    const auto found = nex::analysis::ownership::check(typed.checked.map, typed.checked.package,
                                                       typed.checked.resolution, typed.analysis,
                                                       nex::kNoDiagnosticLimit);
    ASSERT_TRUE(found.has_value()) << found.error();
    EXPECT_EQ(names_fixture::reported_of(typed.checked, *found), Diagnostics{in_main("NX0203", 6)});
}

TEST(EnumMethods, MethodsAreLoweredAndRun) {
    EXPECT_EQ(run_f("enum E {\n"
                    "    a,\n"
                    "    b(u8),\n"
                    "    fn value() -> u8 {\n"
                    "        return match self {\n"
                    "            .a => 1,\n"
                    "            .b(n) => n,\n"
                    "        }\n"
                    "    }\n"
                    "    static fn make() -> E { return .b(40) }\n"
                    "}\n"
                    "fn f() -> u8 {\n"
                    "    let x: E = .a\n"
                    "    return E.make().value() + x.value()\n"
                    "}\n"),
              "41");
}

TEST(EnumMethods, AnExportOnAMethodIsRejected) {
    const lower_fixture::Made made = lower_fixture::made({{.path = "lib",
                                                           .text = "pub enum E {\n"
                                                                   "    a,\n"
                                                                   "    @export(C)\n"
                                                                   "    pub fn g() {}\n"
                                                                   "}\n"}},
                                                         {.for_build = true});
    const Strings reports = lower_fixture::reports(made);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_TRUE(reports.front().starts_with("NX1004 '@export(C)'")) << reports.front();
}

}  // namespace
