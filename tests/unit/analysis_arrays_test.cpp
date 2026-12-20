// Arrays, views and indexing (slice 5 spec, Views, arrays and indexing): array literals, the places
// where a view is formed, indexes, ranges and get.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::codes_in_body;
using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::HandoffReason;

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

[[nodiscard]] std::vector<Reported> one_in_main(std::string code, std::uint64_t line) {
    return {{.code = std::move(code), .module = "main", .line = line}};
}

// "<source of the expression>: <type>" for every expression of the first module that records a view
// formed from it, in ExprId order.
[[nodiscard]] std::vector<std::string> converted(const Typed& typed) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const auto text = typed.checked.map.text(tree.file()).value_or(std::string_view{});
    std::vector<std::string> all;
    std::uint32_t index = 0;
    for (const std::optional<nex::analysis::ExprInfo>& info :
         typed.analysis.modules.front().expressions) {
        const nex::ExprId expr{.index = index++};
        if (info && info->converted) {
            const nex::Span at = tree.span(tree.expr(expr).span);
            all.push_back(std::format(
                "{}: {}", text.substr(at.begin, at.end - at.begin),
                typed.analysis.types.spell(*info->converted, typed.checked.resolution)));
        }
    }
    return all;
}

// The types of the expressions that are written as `source`, spelled.
[[nodiscard]] std::vector<std::string> types_of(const Typed& typed, std::string_view source) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const auto text = typed.checked.map.text(tree.file()).value_or(std::string_view{});
    std::vector<std::string> all;
    std::uint32_t index = 0;
    for (const std::optional<nex::analysis::ExprInfo>& info :
         typed.analysis.modules.front().expressions) {
        const nex::ExprId expr{.index = index++};
        const nex::Span at = tree.span(tree.expr(expr).span);
        if (info && text.substr(at.begin, at.end - at.begin) == source) {
            all.push_back(typed.analysis.types.spell(info->type, typed.checked.resolution));
        }
    }
    return all;
}

constexpr std::string_view kViews{"struct Point { x: u8, y: u8 }\n"
                                  "enum E { bad, worse }\n"
                                  "fn take_view(v: View<u8>) {}\n"
                                  "fn edit_view(edit v: ViewMut<u8>) {}\n"
                                  "fn owned(take v: View<u8>) {}\n"};

TEST(AnalysisArrays, TheTableOfTheBrief) {
    expect_rows(
        {
            {.statements = "let a: [u8; 3] = [1, 2, 3]\nlet v: View<u8> = a\ntake_view(a)\n"
                           "_ = a[0]\n_ = a[1..]\n_ = a[^4..]",
             .code = ""},
            {.statements = "var a: [u8; 3] = [1, 2, 3]\nedit_view(a)", .code = ""},
            {.statements = "let xs = []", .code = "NX0405"},
            {.statements = "let a: [u8; 2] = [1, 2, 3]", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nowned(a)", .code = "NX0401"},
            {.statements = "var a: [u8; 1] = [1]\nlet w: ViewMut<u8> = a\ntake_view(w)",
             .code = "NX0401"},
            {.statements = "let a: [u8; 3] = [1, 2, 3]\n_ = a[3]", .code = "NX0406"},
            {.statements = "let a: [u8; 3] = [1, 2, 3]\n_ = a[1..4]", .code = "NX0406"},
            {.statements = "let a: [u8; 3] = [1, 2, 3]\n_ = a[2..1]", .code = "NX0406"},
            {.statements = "let a: [u8; 3] = [1, 2, 3]\nlet i: u8 = 0\n_ = a[i]", .code = "NX0406"},
            {.statements = "let s = \"ab\"\n_ = s[0]", .code = "NX0404"},
            {.statements = "let s = \"ab\"\nlet t: str = s[0..1]", .code = ""},
            {.statements = "let a: [u8; 2] = [1, 2]\nlet b: [u8; 3] = [..a, 3]", .code = ""},
            {.statements = "let a: [u8; 2] = [1, 2]\nlet o: Option<u8> = a.get(0)", .code = ""},
            {.statements = "let a: [u8; 2] = [1, 2]\nlet v: View<u8> = a\n_ = [..v]",
             .code = "NX0401"},
        },
        kViews);
}

TEST(AnalysisArrays, AMissingMemberIsReportedOnce) {
    EXPECT_EQ(type_errors("struct Point { x: u8, y: u8 }\n"
                          "fn f() {\n"
                          "    let a: [Point; 1] = [Point { x: 1, y: 2 }]\n"
                          "    _ = a[0].z\n"
                          "    _ = a[0].z\n"
                          "}\n"),
              one_in_main("NX0301", 4));
}

TEST(AnalysisArrays, APrivateFieldFromAnotherModuleIsNX0302) {
    const Typed typed = type_check(
        {{.path = "lib",
          .text = "pub struct S { pub a: u8, b: u8 }\n"
                  "pub fn all() -> [S; 1] {\n    return [S { a: 1, b: 2 }]\n}\n"},
         {.path = "main", .text = "import lib.{all}\nfn f() {\n    _ = all()[0].b\n}\n"}});
    EXPECT_EQ(reported(typed), one_in_main("NX0302", 3));
}

// ----- get -----

TEST(AnalysisArrays, GetNeedsACopyElement) {
    EXPECT_EQ(type_errors("fn g(v: View<String>) {\n"
                          "    _ = v.get(0)\n"
                          "}\n"),
              one_in_main("NX0401", 2));
}

TEST(AnalysisArrays, TheCopyTypesOfTheReference) {
    constexpr std::string_view kDeclarations{"struct Point { x: u8 }\n"
                                             "enum E { bad, worse }\n"
                                             "enum Full { none, one(u8) }\n"};
    for (const std::string_view element :
         {"u8", "bool", "f32", "str", "View<String>", "E", "Option<u8>", "Option<Option<str>>",
          "Result<u8, E>", "Result<void, E>"}) {
        SCOPED_TRACE(element);
        EXPECT_EQ(type_errors(std::format("{}fn g(v: View<{}>) {{\n    _ = v.get(0)\n}}\n",
                                          kDeclarations, element)),
                  std::vector<Reported>{});
    }
    for (const std::string_view element :
         {"String", "Point", "Full", "Buffer<u8>", "[u8; 1]", "ViewMut<u8>", "Option<String>",
          "Option<Option<Point>>", "Result<u8, Point>", "Result<String, E>"}) {
        SCOPED_TRACE(element);
        EXPECT_EQ(type_errors(std::format("{}fn g(v: View<{}>) {{\n    _ = v.get(0)\n}}\n",
                                          kDeclarations, element)),
                  one_in_main("NX0401", 5));
    }
}

TEST(AnalysisArrays, GetOfATypeParameterIsLeftToSlice6) {
    const Typed typed =
        type_check({{.path = "main", .text = "fn g<T>(v: View<T>) {\n    _ = v.get(0)\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    ASSERT_EQ(typed.analysis.handoffs.size(), 1U);
    EXPECT_EQ(typed.analysis.handoffs.front().reason, HandoffReason::generic_operation);
}

// ----- Where a view is formed -----

TEST(AnalysisArrays, ConvertedTypesAreRecorded) {
    const Typed argument = type_check({{.path = "main",
                                        .text = "fn take_view(v: View<u8>) {}\n"
                                                "fn f(a: [u8; 3]) {\n"
                                                "    take_view(a)\n"
                                                "}\n"}});
    EXPECT_EQ(reported(argument), std::vector<Reported>{});
    EXPECT_EQ(converted(argument), (std::vector<std::string>{"a: View<u8>"}));

    const Typed sites = type_check({{.path = "main",
                                     .text = "fn take_view(v: View<u8>) {}\n"
                                             "fn edit_view(edit v: ViewMut<u8>) {}\n"
                                             "fn first(a: [u8; 1]) -> View<u8> {\n    return a\n}\n"
                                             "fn second(b: Buffer<u8>) -> View<u8> => b\n"
                                             "fn f(c: [u8; 2], edit d: Buffer<u8>) {\n"
                                             "    let v: View<u8> = c\n"
                                             "    var w: ViewMut<u8> = d\n"
                                             "    take_view((c))\n"
                                             "    edit_view(d)\n"
                                             "    take_view([1, 2])\n"
                                             "    take_view(v)\n"
                                             "}\n"}});
    EXPECT_EQ(reported(sites), std::vector<Reported>{});
    EXPECT_EQ(converted(sites), (std::vector<std::string>{
                                    "a: View<u8>", "b: View<u8>", "c: View<u8>", "d: ViewMut<u8>",
                                    "(c): View<u8>", "d: ViewMut<u8>", "[1, 2]: View<u8>"}));
}

TEST(AnalysisArrays, AGenericCallRecordsTheViewThatItsParameterTakes) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn id<T>(x: T) -> T { return x }\n"
                                             "fn of<T>(v: View<T>) {}\n"
                                             "fn take_view(v: View<u8>) {}\n"
                                             "fn f(a: [u8; 2], b: Buffer<u16>) {\n"
                                             "    of(a)\n"
                                             "    of(b)\n"
                                             "    of([1])\n"
                                             "    take_view(id(a))\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(converted(typed), (std::vector<std::string>{"a: View<u8>", "b: View<u16>",
                                                          "[1]: View<i64>", "id(a): View<u8>"}));
}

TEST(AnalysisArrays, AViewFromAViewMutBindingIsNotReportedHere) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn edit_view(edit v: ViewMut<u8>) {}\n"
                                             "fn f(s: str, v: View<u8>, edit w: ViewMut<u8>) {\n"
                                             "    edit_view(s)\n"
                                             "    edit_view(v)\n"
                                             "    let x: ViewMut<u8> = v\n"
                                             "    edit_view(w)\n"
                                             "    _ = w[1..]\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(converted(typed),
              (std::vector<std::string>{"s: ViewMut<u8>", "v: ViewMut<u8>", "v: ViewMut<u8>"}));
    EXPECT_EQ(types_of(typed, "w[1..]"), (std::vector<std::string>{"ViewMut<u8>"}));
}

TEST(AnalysisArrays, NoViewIsFormedAnywhereElse) {
    constexpr std::string_view kDeclarations{"struct Holder { v: View<u8> }\n"
                                             "fn take_view(v: View<u8>) {}\n"
                                             "fn read_mut(v: ViewMut<u8>) {}\n"
                                             "fn edit_shared(edit v: View<u8>) {}\n"
                                             "fn take_mut(take v: ViewMut<u8>) {}\n"
                                             "fn take_other(v: View<u16>) {}\n"};
    expect_rows(
        {
            {.statements = "let a: [u8; 1] = [1]\nvar v: View<u8> = a\nv = a", .code = "NX0401"},
            {.statements = "var v: View<u8> = \"\".bytes()\nv = [1]", .code = "NX0401"},
            {.statements = "const v: View<u8> = [1]", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\n_ = Holder { v: a }", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet o: Option<View<u8>> = .some(a)",
             .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet xs: [View<u8>; 1] = [a]", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nread_mut(a)", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nedit_shared(a)", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\ntake_mut(a)", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\ntake_other(a)", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet v: View<u16> = a", .code = "NX0401"},
            {.statements = "var a: [u8; 1] = [1]\nlet w: ViewMut<u8> = a\nlet v: View<u8> = w",
             .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet s: str = a", .code = "NX0401"},
            {.statements = "let v: View<u8> = [1, 2]\ntake_view([])\ntake_view(((v)))", .code = ""},
        },
        kDeclarations);
}

TEST(AnalysisArrays, AReturnedValueFormsAViewAndATakeParameterOfABuiltInDoesNot) {
    EXPECT_EQ(type_errors("fn a(x: [u8; 2]) -> View<u8> { return x }\n"
                          "fn b(edit x: Buffer<u8>) -> ViewMut<u8> => x\n"
                          "fn c(x: View<u8>) -> ViewMut<u8> { return x }\n"
                          "fn d() -> View<u8> { return [] }\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn a(x: [u8; 2]) -> View<u16> {\n    return x\n}\n"),
              one_in_main("NX0504", 2));
    EXPECT_EQ(type_errors("fn g(edit b: Buffer<View<u8>>, a: [u8; 1]) {\n"
                          "    b.push_reserved(a)\n"
                          "}\n"),
              one_in_main("NX0401", 2));
}

TEST(AnalysisArrays, AViewParameterOfAGenericFunctionTakesAnOwnerOnlyAtAReadOrEditParameter) {
    constexpr std::string_view kDeclarations{"fn read_it<T>(v: View<T>) {}\n"
                                             "fn edit_it<T>(edit v: ViewMut<T>) {}\n"
                                             "fn take_it<T>(take v: View<T>) {}\n"
                                             "fn read_mut<T>(v: ViewMut<T>) {}\n"
                                             "fn mixed<T>(a: View<T>, take b: View<T>) {}\n"};
    expect_rows(
        {
            {.statements = "var a: [u8; 1] = [1]\nread_it(a)\nedit_it(a)", .code = ""},
            {.statements = "let a: [u8; 1] = [1]\ntake_it(a)", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nread_mut(a)", .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nmixed(a, a)", .code = "NX0401"},
        },
        kDeclarations);
}

// One T from a view and an array is the same mistake in either order (NX0602 is slice 6's).
TEST(AnalysisArrays, OneTypeParameterFromAViewAndAnArrayIsAMismatchInEitherOrder) {
    constexpr std::string_view kDeclarations{"fn both<T>(a: T, b: T) {}\n"};
    expect_rows(
        {
            {.statements = "let a: [u8; 1] = [1]\nlet v: View<u8> = a\nboth(v, a)",
             .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet v: View<u8> = a\nboth(a, v)",
             .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet v: View<u8> = a\nboth(v, [1])",
             .code = "NX0401"},
            {.statements = "let a: [u8; 1] = [1]\nlet v: View<u8> = a\nboth([1], v)",
             .code = "NX0401"},
        },
        kDeclarations);
}

// ----- Array literals -----

TEST(AnalysisArrays, TheTypeOfALiteralComesFromTheElementThatHasOne) {
    constexpr std::string_view kDeclarations{"enum E { bad, worse }\n"
                                             "fn id<T>(x: T) -> T { return x }\n"
                                             "fn pair<T>(x: T) -> [T; 2] { return pair(x) }\n"};
    expect_rows(
        {
            {.statements = "let a: u8 = 1\nlet xs = [a, a]\nlet y: [u8; 2] = xs", .code = ""},
            {.statements = "let a: u8 = 1\nlet xs = [1, a]\nlet y: [u8; 2] = xs", .code = ""},
            {.statements = "let a: u8 = 1\nlet b: u16 = 1\n_ = [a, b]", .code = "NX0401"},
            {.statements = "let a: u8 = 1\n_ = [a, 300]", .code = "NX0403"},
            {.statements = "_ = [1, 2]", .code = ""},
            {.statements = "_ = [1, 2.5]", .code = "NX0401"},
            // Literals of literals take their type from one of them.
            {.statements = "_ = [[1], [2]]", .code = ""},
            {.statements = "_ = [[[1]], [[2]]]", .code = ""},
            {.statements = "_ = [..[[1]], ..[[2]]]", .code = ""},
            {.statements = "_ = [[1], [18446744073709551615]]", .code = ""},
            {.statements = "_ = [[1], [2, 3]]", .code = "NX0401"},
            {.statements = "_ = [[1], [2.5]]", .code = "NX0401"},
            {.statements = "_ = [[], [1]]", .code = "NX0401"},
            {.statements = "_ = [[], []]", .code = "NX0405"},
            {.statements = "_ = [18446744073709551615, 1]", .code = ""},
            {.statements = "let x: [u8; 2] = [1, 300]", .code = "NX0403"},
            {.statements = "let x: u8 = [1]", .code = "NX0401"},
            {.statements = "print([1])", .code = "NX0401"},
            {.statements = "let done = [true, false]", .code = ""},
            {.statements = "let xs = [1, 2]", .code = "NX0405"},
            {.statements = "let xs = [[1]]", .code = "NX0405"},
            {.statements = "let xs = [[]]", .code = "NX0405"},
            {.statements = "_ = []", .code = "NX0405"},
            {.statements = "let x: u8 = []", .code = "NX0405"},
            {.statements = "_ = [.bad]", .code = "NX0405"},
            {.statements = "_ = [.bad, .bad]", .code = "NX0405"},
            {.statements = "_ = [E.bad, .worse]", .code = ""},
            {.statements = "_ = [.worse, E.bad]", .code = ""},
            {.statements = "let x: [E; 2] = [.bad, .worse]", .code = ""},
            {.statements = "_ = bool([])", .code = "NX0405"},
            {.statements = "_ = id([])", .code = "NX0405"},
            {.statements = "let y: [u8; 2] = id([1, 2])", .code = ""},
            {.statements = "let y = id([1, 2])", .code = "NX0405"},
            {.statements = "let a: u8 = 1\nlet y: [u8; 2] = id([a, a])", .code = ""},
            {.statements = "let y: [u8; 2] = id([1, 2])\nlet z: [u8; 3] = id([..y, 3])",
             .code = ""},
            {.statements = "let y: [u8; 2] = id([1, 2])\nlet z: [u16; 3] = id([..y, 3])",
             .code = "NX0401"},
            {.statements = "let v: View<u8> = id([1, 2])", .code = ""},
            {.statements = "let y: [u8; 3] = [..pair(1), 2]", .code = ""},
            {.statements = "let y: [u8; 2] = id(pair(1))", .code = ""},
        },
        kDeclarations);
}

TEST(AnalysisArrays, ASpreadTakesAFixedArray) {
    constexpr std::string_view kDeclarations{"fn g(b: Buffer<u8>) {}\n"};
    expect_rows(
        {
            {.statements = "let a: [u8; 2] = [1, 2]\nlet b: [u8; 4] = [..a, ..a]", .code = ""},
            {.statements = "let a: [u8; 2] = [1, 2]\nlet b: [u8; 3] = [..a, ..a]",
             .code = "NX0401"},
            {.statements = "let a: [u8; 2] = [1, 2]\nlet b: [u16; 2] = [..a]", .code = "NX0401"},
            {.statements = "let b: [u8; 3] = [..[1, 2], 3]", .code = ""},
            {.statements = "_ = [..[1, 2], 3]", .code = ""},
            {.statements = "let a: [u16; 1] = [1]\nlet b: [u16; 2] = [0, ..a]", .code = ""},
            {.statements = "_ = [..1]", .code = "NX0401"},
            {.statements = "_ = [..\"ab\"]", .code = "NX0401"},
            {.statements = "_ = [..[]]", .code = "NX0405"},
            {.statements = "let a: [u8; 1] = [..[], 1]", .code = ""},
        },
        kDeclarations);
    EXPECT_EQ(type_errors("fn f(b: Buffer<u8>) {\n    _ = [..b]\n}\n"), one_in_main("NX0401", 2));
}

TEST(AnalysisArrays, ALiteralRecordsItsLength) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn f(a: [u8; 2]) {\n"
                                             "    _ = [..a, 3, ..a]\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, "[..a, 3, ..a]"), (std::vector<std::string>{"[u8; 5]"}));
}

TEST(AnalysisArrays, ALengthThatDoesNotFitIsNX0702) {
    EXPECT_EQ(type_errors("fn f(a: [u8; 18446744073709551615]) {\n"
                          "    _ = [..a, 1]\n"
                          "}\n"),
              one_in_main("NX0702", 2));
}

TEST(AnalysisArrays, AnUntypedArrayConstantSaysNothingAtItsUses) {
    EXPECT_EQ(type_errors("const table = [1, 2]\n"
                          "fn f(i: usize) {\n"
                          "    let a: [u8; 2] = table\n"
                          "    let b: u8 = table[i]\n"
                          "}\n"),
              std::vector<Reported>{});
}

// ----- Indexes and ranges -----

TEST(AnalysisArrays, ConstantBoundsOfAFixedArrayAreChecked) {
    constexpr std::string_view kDeclarations{};
    const std::string_view prelude{"let a: [u8; 3] = [1, 2, 3]\nlet v: View<u8> = a\n"};
    for (const auto& [statement, code] : std::vector<Row>{
             {.statements = "_ = a[2]", .code = ""},
             {.statements = "_ = a[(3)]", .code = "NX0406"},
             {.statements = "_ = a[0..3]", .code = ""},
             {.statements = "_ = a[3..]", .code = ""},
             {.statements = "_ = a[4..]", .code = "NX0406"},
             {.statements = "_ = a[..4]", .code = "NX0406"},
             {.statements = "_ = a[..]", .code = ""},
             {.statements = "_ = a[5..4]", .code = "NX0406"},
             {.statements = "_ = a[^0]", .code = ""},
             {.statements = "_ = a[^9..2]", .code = ""},
             {.statements = "_ = a[3..^9]", .code = ""},
             {.statements = "_ = a[-1]", .code = "NX0403"},
             {.statements = "_ = a[1.5]", .code = "NX0406"},
             {.statements = "_ = a[true]", .code = "NX0406"},
             {.statements = "_ = a[..true]", .code = "NX0406"},
             {.statements = "_ = a[^true]", .code = "NX0406"},
             {.statements = "let i: usize = 0\n_ = a[i]\n_ = a[i + 9]\n_ = a[2..i]", .code = ""},
             {.statements = "_ = v[9]\n_ = v[3..1]", .code = ""},
             {.statements = "let b: [u8; 1] = [1]\n_ = [b, b][2]", .code = "NX0406"},
         }) {
        SCOPED_TRACE(statement);
        const std::vector<std::string> expected =
            code.empty() ? std::vector<std::string>{} : std::vector<std::string>{std::string{code}};
        EXPECT_EQ(codes_in_body(kDeclarations, std::format("{}{}", prelude, statement)), expected);
    }
}

TEST(AnalysisArrays, OnlyWhatHasElementsIsIndexed) {
    constexpr std::string_view kDeclarations{"struct Point { x: u8 }\n"
                                             "fn nothing() {}\n"};
    expect_rows(
        {
            {.statements = "let x: u8 = 1\n_ = x[0]", .code = "NX0404"},
            {.statements = "let x: u8 = 1\n_ = x[1..]", .code = "NX0404"},
            {.statements = "_ = Point { x: 1 }[0]", .code = "NX0404"},
            {.statements = "_ = nothing()[0]", .code = "NX0404"},
            {.statements = "let o: Option<u8> = .none\n_ = o[0]", .code = "NX0404"},
            {.statements = "let s = \"ab\"\nlet t: str = s[..]", .code = ""},
            {.statements = "let s = \"ab\"\nlet i: u8 = 0\n_ = s[i..]", .code = "NX0406"},
            {.statements = "let s = \"ab\"\nlet i: u8 = 0\n_ = s[i]", .code = "NX0404"},
        },
        kDeclarations);
}

TEST(AnalysisArrays, TheTypeOfAnIndexAndOfARange) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "fn f(a: [u8; 3], b: Buffer<u16>, v: View<u32>, edit w: ViewMut<u64>, s: str) {\n"
                  "    _ = a[0]\n    _ = a[1..]\n    _ = b[0]\n    _ = b[1..]\n"
                  "    _ = v[0]\n    _ = v[1..]\n    _ = w[0]\n    _ = w[1..]\n"
                  "    _ = s[1..]\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    for (const auto& [source, type] :
         std::vector<Row>{{.statements = "a[0]", .code = "u8"},
                          {.statements = "a[1..]", .code = "View<u8>"},
                          {.statements = "b[0]", .code = "u16"},
                          {.statements = "b[1..]", .code = "View<u16>"},
                          {.statements = "v[0]", .code = "u32"},
                          {.statements = "v[1..]", .code = "View<u32>"},
                          {.statements = "w[0]", .code = "u64"},
                          {.statements = "w[1..]", .code = "ViewMut<u64>"},
                          {.statements = "s[1..]", .code = "str"}}) {
        SCOPED_TRACE(source);
        EXPECT_EQ(types_of(typed, source), (std::vector<std::string>{std::string{type}}));
    }
}

TEST(AnalysisArrays, ALiteralThatIsIndexedTakesWhatIsExpectedOfTheElement) {
    constexpr std::string_view kDeclarations{"fn take_view(v: View<u8>) {}\n"};
    expect_rows(
        {
            {.statements = "let x: u8 = [1, 2, 3][1]", .code = ""},
            {.statements = "let i: usize = 0\nlet x: u8 = [1, 2, 3][i]", .code = ""},
            {.statements = "let a: u8 = 1\n_ = [1, 2][0] == a", .code = ""},
            {.statements = "take_view([1, 2, 3][..2])", .code = ""},
            {.statements = "let x = [1, 2][0]", .code = "NX0405"},
            {.statements = "let x: u8 = [1, 300][0]", .code = "NX0403"},
            // Elements that have a type of their own are asked for nothing, so one mistake is one
            // diagnostic.
            {.statements = "let a: u16 = 1\nlet x: u8 = [a, a][0]", .code = "NX0401"},
            {.statements = "let a: u16 = 1\ntake_view([a, a][..1])", .code = "NX0401"},
        },
        kDeclarations);
}

TEST(AnalysisArrays, AnElementIsAssignedAsItsType) {
    expect_rows(
        {
            {.statements = "var a: [u8; 3] = [1, 2, 3]\na[0] = 4\na[1] += 1", .code = ""},
            {.statements = "var a: [u8; 3] = [1, 2, 3]\na[0] = true", .code = "NX0401"},
        },
        "");
}

TEST(AnalysisArrays, WhatIsNotKnownIsNotReported) {
    // An index or a spread of a type parameter or of what depends on one.
    const Typed typed = type_check(
        {{.path = "main", .text = "fn g<T>(x: T) {\n    _ = x[0]\n    _ = x[1..]\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(typed.analysis.handoffs.size(), 2U);
    // A type that is already wrong says nothing more.
    EXPECT_EQ(type_errors("struct Missing {}\n"
                          "fn f() {\n"
                          "    let a: Missing<u8> = [1]\n"
                          "    _ = a[true]\n"
                          "    _ = [..a, 1]\n"
                          "    let v: View<u8> = a\n"
                          "}\n"),
              one_in_main("NX0401", 3));
}

// Every expression that is reached has an ExprInfo, spread elements and bounds included.
TEST(AnalysisArrays, EveryPartHasItsType) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn f(a: View<u8>, s: str, n: u8) {\n"
                                             "    _ = [..n, 1, ..s, []]\n"
                                             "    _ = s[n]\n"
                                             "    _ = n[n..n]\n"
                                             "    _ = a[^1..(2)]\n"
                                             "}\n"}});
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const auto& expressions = typed.analysis.modules.front().expressions;
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        SCOPED_TRACE(index);
        EXPECT_TRUE(expressions[index].has_value());
    }
}

constexpr std::string_view kHints{"fn take_view(v: View<u8>) {}\n"
                                  "fn owned(take v: View<u8>) {}\n"
                                  "fn id<T>(x: T) -> T { return x }\n"
                                  "fn first<T>(v: View<T>) -> T { return first(v) }\n"
                                  "fn pair<T>(x: T, y: T) -> T { return x }\n"
                                  "fn make<T>() -> T { return make() }\n"
                                  "struct Box<T> { v: T }\n"
                                  "fn open<T>(b: Box<T>) -> T { return open(b) }\n"};

// An index of a literal, and a spread, ask for elements of an array of any length. The literals
// below them take what is asked of the elements, and each array has its own length.
TEST(AnalysisArrays, WhatAnIndexOrASpreadAsksForReachesNestedLiterals) {
    expect_rows(
        {
            {.statements = "let x: u8 = [[1, 2], [3, 4]][0][1]", .code = ""},
            // The elements still agree with one another: their lengths differ here.
            {.statements = "let x: u8 = [[], [[1]]][1][0][0]", .code = "NX0401"},
            {.statements = "let x: u8 = [..[[], [[1]]][1]][0][0]", .code = "NX0401"},
            {.statements = "let x: u8 = [[[1]]][0][0][0]", .code = ""},
            {.statements = "let z: [u8; 3] = [..[[1, 2]][0], 3]", .code = ""},
            {.statements = "take_view([[1, 2]][0][..])", .code = ""},
            {.statements = "take_view([[1, 2], [3, 4]][0])", .code = ""},
            {.statements = "take_view([[1, 2][..]][0])", .code = ""},
            {.statements = "let v: View<u8> = [[1, 2]][0]", .code = ""},
            {.statements = "let x: u8 = first([[1, 2]])[0]", .code = ""},
            {.statements = "_ = [..first([[1, 2]])]", .code = ""},
            {.statements = "let z: [u8; 2] = [..id([1, 2])]", .code = ""},
            {.statements = "let x: u8 = pair([[1]], [[2]])[0][0]", .code = ""},
            {.statements = "let z: [u8; 2] = [..make(), 1]", .code = ""},
            {.statements = "let x: u8 = pair([[1]], [[2, 3]])[0][0]", .code = "NX0401"},
            {.statements = "let x: u8 = [[1], [2, 3]][0][0]", .code = "NX0401"},
            {.statements = "let z: [u8; 3] = [..[[1, 2]][0], 3, 4]", .code = "NX0401"},
            {.statements = "owned([[1, 2]][0])", .code = "NX0401"},
            {.statements = "let a: u16 = 1\nlet x: u8 = [[a]][0][0]", .code = "NX0401"},
            {.statements = "let x: u8 = [[1, 300]][0][0]", .code = "NX0403"},
            {.statements = "let x: u8 = [1, 2][0][0]", .code = "NX0404"},
            {.statements = "let x: u8 = [][0][0]", .code = "NX0405"},
            {.statements = "let x: u8 = [[]][0][0]", .code = "NX0406"},
        },
        kHints);
}

// Neither an array of any length nor a parameter of first, which is all that declares a T here.
void expect_converted_has_none(const std::string& converted) {
    EXPECT_FALSE(converted.contains("; _]"));
    EXPECT_FALSE(converted.contains("<T>"));
}

// No message names an array of any length, and no expression has one.
void expect_no_array_of_any_length(const Typed& typed) {
    const auto spelled = [&typed](nex::analysis::TypeRef type) {
        return typed.analysis.types.spell(type, typed.checked.resolution);
    };
    for (const nex::Diagnostic& diagnostic : typed.analysis.diagnostics) {
        EXPECT_FALSE(diagnostic.message.contains("; _]")) << diagnostic.message;
    }
    for (const auto& info : typed.analysis.modules.front().expressions) {
        if (!info) {
            continue;
        }
        EXPECT_FALSE(spelled(info->type).contains("; _]")) << spelled(info->type);
        if (info->converted) {
            expect_converted_has_none(spelled(*info->converted));
        }
    }
}

// The array of any length is only asked for: no message names it and no expression has it.
TEST(AnalysisArrays, AnArrayOfAnyLengthIsNeverATypeOfTheProgram) {
    constexpr std::array kStatements{
        "let x: u8 = [[1, 2], [3, 4]][0][1]",
        "let z: [u8; 3] = [..[[1, 2]][0], 3, 4]",
        "let z: [u8; 2] = [..make(), 1]",
        "_ = [..make(), 1]",
        "let z: [u8; 2] = [..id(make())]",
        "let x: u8 = first([[1, 2]])[0]",
        "let z: [u8; 1] = [..open(Box { v: [1] })]",
        "let x: u8 = [true][0][0]",
        "let x: u8 = [.none][0][0]",
        "let x: u8 = [id(.none)][0][0]",
        "let x: u8 = first(true)[0]",
        "let z: [u8; 2] = [..first([make()])]",
    };
    for (const std::string_view statements : kStatements) {
        SCOPED_TRACE(statements);
        const Typed typed = type_check(
            {{.path = "main", .text = std::format("{}fn g() {{\n{}\n}}\n", kHints, statements)}});
        expect_no_array_of_any_length(typed);
    }
}

// The view that an argument forms is recorded without a parameter of what is called: neither one of
// the function nor one of the type of the receiver.
TEST(AnalysisArrays, ARecordedViewDoesNotNameAParameterOfTheCallee) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct P<A, B> {\n    a: A,\n    b: B\n}\n"
                                             "struct S<Receiver> {\n"
                                             "    x: Receiver\n"
                                             "    fn m<U>(v: View<P<Receiver, U>>) {}\n"
                                             "}\n"
                                             "fn of<Callee>(v: View<Callee>) {}\n"
                                             "fn make<A>() -> P<A, u8> { return make() }\n"
                                             "fn f(s: S<u16>) {\n"
                                             "    of([])\n"
                                             "    let p = make()\n"
                                             "    s.m([p])\n"
                                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const std::vector<std::string> views = converted(typed);
    EXPECT_EQ(views.size(), 2U);
    for (const std::string& view : views) {
        EXPECT_FALSE(view.contains("Callee") || view.contains("Receiver")) << view;
    }
}

// b.value is left to slice 6, so the arrays of kOpen are of a length that is not known. x is 2 long
// and y is 3, so no length goes with both.
constexpr std::string_view kOpen{"struct B<T> { value: usize }\n"
                                 "const b = B { value: 3 }\n"
                                 "const d = B { value: 4 }\n"
                                 "struct Two<A, C> {\n    a: A,\n    c: C\n}\n"
                                 "enum K { one, two, three }\n"
                                 "enum E { e }\n"
                                 "fn mk() -> [u8; b.value] throws(E) { return mk()? }\n"
                                 "fn same<T>(x: T, y: T, z: T) -> T { return x }\n"
                                 "fn views<T>(x: View<T>, y: View<T>, z: View<T>) {}\n"
                                 "fn view<T>(x: View<T>) {}\n"};

// The diagnostics of the statement, in a function of values of open and of known lengths.
[[nodiscard]] std::vector<Reported> with_open_lengths(std::string_view statement) {
    return type_errors(std::format("{}fn f(a: [u8; b.value], c: [u8; d.value], x: [u8; 2], "
                                   "y: [u8; 3], p: [[u8; b.value]; 2], q: [[u8; 2]; 2], "
                                   "r: [[u8; 3]; 2], m: Two<[u8; b.value], [u8; 2]>, "
                                   "n: Two<[u8; 2], [u8; b.value]>, "
                                   "o: Two<[u8; 3], [u8; b.value]>, oa: Option<[u8; b.value]>, "
                                   "ra: Result<[u8; b.value], E>, k: K) {{\n{}\n}}\n",
                                   kOpen, statement));
}

using Check = std::vector<Reported> (*)(std::string_view statement);

// The pattern with its three {} filled with the parts in every order: each is one NX0401.
void expect_one_mismatch_in_every_order(std::string_view pattern,
                                        std::array<std::string_view, 3> parts,
                                        Check check = with_open_lengths) {
    std::ranges::sort(parts);
    for (bool more = true; more; more = std::ranges::next_permutation(parts).found) {
        const std::string statement =
            std::vformat(pattern, std::make_format_args(parts[0], parts[1], parts[2]));
        SCOPED_TRACE(statement);
        const std::vector<Reported> found = check(statement);
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code, "NX0401");
    }
}

TEST(AnalysisArrays, TwoKnownLengthsNeverMeetInAnArrayAfterAnOpenOne) {
    expect_one_mismatch_in_every_order("let z = [{}, {}, {}]", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [{}, {}, {}]", {"p", "q", "r"});
    expect_one_mismatch_in_every_order("let z = [[{}], [{}], [{}]]", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [[{}, a], [{}, a], [{}, a]]", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [..[{}], ..[{}], ..[{}]]", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [..{}, ..{}, ..{}]", {"p", "q", "r"});
    expect_one_mismatch_in_every_order("let z = [{}, {}, {}]", {"m", "n", "o"});
    expect_one_mismatch_in_every_order("let z = [{}, {}, {}]", {"mk() catch y", "x", "a"});
    expect_one_mismatch_in_every_order("let z: [[u8; b.value]; 3] = [{}, {}, {}]", {"a", "x", "y"});
}

TEST(AnalysisArrays, TwoKnownLengthsNeverMeetInTheArmsOfAMatchAfterAnOpenOne) {
    constexpr std::string_view kArms{"let z = match k {{ .one => {}, .two => {}, .three => {} }}"};
    expect_one_mismatch_in_every_order(kArms, {"a", "x", "y"});
    expect_one_mismatch_in_every_order(kArms, {"p", "q", "r"});
    expect_one_mismatch_in_every_order(
        "let z: [u8; b.value] = match k {{ .one => {}, .two => {}, .three => {} }}",
        {"a", "x", "y"});
    expect_one_mismatch_in_every_order("view(match k {{ .one => {}, .two => {}, .three => {} }})",
                                       {"p", "q", "r"});
}

TEST(AnalysisArrays, TwoKnownLengthsNeverBindOneTypeParameterAfterAnOpenOne) {
    expect_one_mismatch_in_every_order("_ = same({}, {}, {})", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("_ = same({}, {}, {})", {"p", "q", "r"});
    expect_one_mismatch_in_every_order("_ = same({}, {}, {})", {"m", "n", "o"});
    expect_one_mismatch_in_every_order("let z: [u8; b.value] = same({}, {}, {})", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("views({}, {}, {})", {"p", "q", "r"});
    expect_one_mismatch_in_every_order("let z = [same(a, {}, a), {}, {}]", {"x", "y", "a"});
}

// Option.some, ok and err take their type from what is expected, and it takes the lengths that
// their values know.
TEST(AnalysisArrays, TwoKnownLengthsNeverMeetInAnOptionOrAResultAfterAnOpenOne) {
    expect_one_mismatch_in_every_order(
        "let z = [Option.some({}), Option.some({}), Option.some({})]", {"a", "x", "y"});
    expect_one_mismatch_in_every_order(
        "let z = [Option.some(Option.some({})), Option.some(Option.some({})), "
        "Option.some(Option.some({}))]",
        {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [oa, .some({}), .some({}), .some({})]",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [ra, .ok({}), .ok({}), .ok({})]", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("let z = [same(oa, .some({}), .some({})), Option.some({})]",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order(
        "let z = match k {{ .one => Option.some({}), .two => Option.some({}), "
        ".three => Option.some({}) }}",
        {"a", "x", "y"});
    expect_one_mismatch_in_every_order(
        "let z: Option<[u8; b.value]> = match k {{ .one => .some({}), .two => .some({}), "
        ".three => .some({}) }}",
        {"a", "x", "y"});
}

// One known length goes with any that are open, in whatever order, and what was open is then of
// that length.
TEST(AnalysisArrays, OneKnownLengthGoesWithTheOpenOnes) {
    for (const std::string_view statement :
         {"let z = [a, c, x]", "let z = [x, a, c]", "let z = [a, x, a, x]", "let z = [a, c, a]",
          "let z = [[a, x], [x, a]]", "let z = [..[a], ..[x], ..[c]]", "let z = [m, n]",
          "let z = match k { .one => a, .two => x, .three => c }", "let z = same(a, x, c)",
          "let z = same(x, c, a)", "views(p, q, p)", "let z = [mk() catch x, x]",
          "let z = [Option.some(a), Option.some(x), oa]", "let z = [ra, .ok(x), .err(E.e)]",
          "let z = [oa, .some(x), .none, .some(c)]"}) {
        SCOPED_TRACE(statement);
        EXPECT_EQ(with_open_lengths(statement), std::vector<Reported>{});
    }
    for (const std::string_view statement :
         {"let z: [u8; 3] = same(a, x, c)", "let z: [u8; 3] = [a, x][0]",
          "let z: [u8; 3] = match k { .one => a, .two => x, .three => c }[0]"}) {
        SCOPED_TRACE(statement);
        const std::vector<Reported> found = with_open_lengths(statement);
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code, "NX0401");
    }
}

// ok() of a Result<void, E> has no value that could know a length of E.
TEST(AnalysisArrays, AnOkWithoutAValueHasNoLengthToGive) {
    const std::vector<Reported> found =
        type_errors(std::format("{}fn takes(r: Result<void, [u8; b.value]>) {{\n"
                                "    match r {{ .ok => {{}}, .err(e) => {{}} }}\n}}\n"
                                "fn f() {{\n    takes(.ok())\n    takes(Result.ok())\n"
                                "    let z: Result<void, [u8; b.value]> = .ok()\n"
                                "    takes(z)\n}}\n",
                                kOpen));
    EXPECT_EQ(found, std::vector<Reported>{});
}

// A variable has one type, so what is assigned to one that is declared without a type agrees.
TEST(AnalysisArrays, TwoKnownLengthsNeverGoIntoOneVariable) {
    expect_one_mismatch_in_every_order("var z = {}\nz = {}\nz = {}", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = {}\nz = {}\nz = {}", {"p", "q", "r"});
    expect_one_mismatch_in_every_order("var z = {}\nz = {}\nz = {}", {"m", "n", "o"});
    expect_one_mismatch_in_every_order("var z = [{}]\nz[0] = {}\nz[0] = {}", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = [[{}]]\nz[0][0] = {}\nz[0] = [{}]",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = [[{}]]\nz = [[{}]]\n(z[0])[0] = {}",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = {}\nz[1] = {}[0]\nz = {}", {"p", "q", "r"});
    expect_one_mismatch_in_every_order("var z = [{}]\n(z)[0] = {}\nz[0..1][0] = {}",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = {}\nif true {{ z = {} }} else {{ z = {} }}",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = {}\nfor i in 0..2 {{ z = {} }}\nz = {}",
                                       {"a", "x", "y"});
    expect_one_mismatch_in_every_order(
        "var z = {}\nmatch k {{ .one => {{ z = {} }}, .two => {{ z = {} }}, .three => {{}} }}",
        {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = {}\nz = {}\nz = mk() catch {}", {"a", "x", "y"});
    expect_one_mismatch_in_every_order("var z = oa\nz = .some({})\nz = .some({})\nz = .some({})",
                                       {"a", "x", "y"});
    // A Result is handled before another is assigned over it.
    expect_one_mismatch_in_every_order(
        "var z = ra\nmatch z {{ .ok(v) => {{}}, .err(e) => {{}} }}\n"
        "z = .ok({})\nmatch z {{ .ok(v) => {{}}, .err(e) => {{}} }}\n"
        "z = .ok({})\nmatch z {{ .ok(v) => {{}}, .err(e) => {{}} }}\n"
        "z = .ok({})\nmatch z {{ .ok(v) => {{}}, .err(e) => {{}} }}",
        {"a", "x", "y"});
    expect_one_mismatch_in_every_order(
        "var z = Option.some({})\nz = Option.some({})\nz = Option.some({})", {"a", "x", "y"});
    // The assignment in the value is seen by the one that holds it.
    for (const std::string_view statement :
         {"var z = a\nz = match k { .one => mk() catch {\nz = y\nreturn\n}, .two => x, "
          ".three => x }",
          "var z = a\nz = mk() catch {\nz = y\nreturn\n}\nz = x",
          "var z = a\nz = [mk() catch {\nz = y\nreturn\n}, x][1]"}) {
        SCOPED_TRACE(statement);
        const std::vector<Reported> found = with_open_lengths(statement);
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code, "NX0401");
    }
}

TEST(AnalysisArrays, AVariableTakesTheLengthThatOneOfItsValuesKnows) {
    for (const std::string_view statement :
         {"var z = a\nz = c\nz = x\nz = a\nz = x", "var z = x\nz = a\nz = c",
          "var z = a\nz = x\nlet w: [u8; 2] = z", "var z = [a, c]\nz[0] = x\nz = [x, x]",
          "var z = p\nz[0] = x\nz = q\nz[1] = a", "var z = oa\nz = .none\nz = .some(x)\nz = oa",
          "var z = m\nz = n\nz = m", "var z = a\nz = []\nz = c",
          // A written type stays as it is: slice 6 checks each value against it.
          "var z: [u8; b.value] = a\nz = x\nz = y",
          "var z: [[u8; b.value]; 1] = [a]\nz[0] = x\nz[0] = y"}) {
        SCOPED_TRACE(statement);
        EXPECT_EQ(with_open_lengths(statement), std::vector<Reported>{});
    }
    for (const std::string_view statement :
         {"var z = a\nz = x\nlet w: [u8; 3] = z", "var z = [a]\nz[0] = x\nlet w: [u8; 3] = z[0]",
          "var z = a\nz = []\nz = x"}) {
        SCOPED_TRACE(statement);
        const std::vector<Reported> found = with_open_lengths(statement);
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code, "NX0401");
    }
}

TEST(AnalysisArrays, ADeclaredFieldOfAnOpenLengthStaysAsItIs) {
    const std::vector<Reported> found =
        type_errors(std::format("{}struct H {{ h: [u8; b.value] }}\n"
                                "fn f(a: [u8; b.value], x: [u8; 2], y: [u8; 3]) {{\n"
                                "    var s = H {{ h: a }}\n    s.h = x\n    s.h = y\n}}\n",
                                kOpen));
    EXPECT_EQ(found, std::vector<Reported>{});
}

// h is left to slice 6 and nothing is known of it, and neither is w.m's parameter. x is [u8; 2] and
// y is [u8; 3]. A field of a generic struct is left to slice 6 too, and what it really is makes a
// program valid or not: g.a is [u8; 2], g.c is u8, o.a is Option<u8>, r.a is a Result and s.a is
// View<u8>.
constexpr std::string_view kHanded{"enum P<T> { p(T), q }\n"
                                   "struct W<R> {\n    r: R\n    fn m(v: R) {}\n}\n"
                                   "struct G<R> {\n    r: R\n"
                                   "    fn at(i: usize) -> R { return self.r }\n}\n"
                                   "enum F { f }\n"
                                   "enum Q<T> { some(T), none }\n"
                                   "fn id<T>(x: T) -> T { return x }\n"
                                   "fn opt<T>(t: T) -> Option<T> { return .some(t) }\n"
                                   "fn mv<T>(t: T) -> View<T> { return mv(t) }\n"
                                   "fn two() -> [u8; 2] throws(E) { return [1, 2] }\n"
                                   "const arr = [1, 2]\n"
                                   "const num = 3\n"};

[[nodiscard]] std::vector<Reported> with_handed_off(std::string_view statement) {
    return type_errors(std::format("{}{}fn f(x: [u8; 2], y: [u8; 3], v: View<u8>, "
                                   "s: Two<View<u8>, u8>, w: W<u8>, k: K, byte: u8, "
                                   "half: f32, ob: Option<u8>, g: Two<[u8; 2], u8>, "
                                   "o: Two<Option<u8>, u8>, r: Two<Result<[u8; 2], E>, u8>, "
                                   "b: Two<bool, u8>, flag: bool, q: Two<Q<[u8; 2]>, u8>, "
                                   "qv: Q<[u8; 2]>, gs: [G<u8>; 2], gg: G<u8>) {{\n"
                                   "let h = P.p(x)\n{}\n}}\n",
                                   kOpen, kHanded, statement));
}

// The statement with each handed-off field replaced by a value of the type that it really has.
[[nodiscard]] std::string with_real_types(std::string statement) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kReal{{{"g.a", "x"},
                                                                                  {"g.c", "byte"},
                                                                                  {"o.a", "ob"},
                                                                                  {"s.a", "v"},
                                                                                  {"b.a", "flag"},
                                                                                  {"q.a", "qv"}}};
    for (const auto& [field, value] : kReal) {
        for (std::size_t at = statement.find(field); at != std::string::npos;
             at = statement.find(field, at)) {
            statement.replace(at, field.size(), value);
        }
    }
    return statement;
}

// Neither the statement nor what it is with the real types has a diagnostic.
void expect_valid(std::string_view statement) {
    SCOPED_TRACE(statement);
    EXPECT_EQ(with_handed_off(with_real_types(std::string{statement})), std::vector<Reported>{});
    EXPECT_EQ(with_handed_off(statement), std::vector<Reported>{});
}

// Three arms of three lengths, and three arms that are all [u8; 2].
constexpr std::string_view kLiterals{
    "match k { .one => [1, 2], .two => [3, 4], .three => [5, 6] }"};

TEST(AnalysisArrays, AHandedOffElementDoesNotStopTheOthersFromBeingCompared) {
    const auto rejected = [](std::string_view pattern, std::array<std::string_view, 3> parts) {
        expect_one_mismatch_in_every_order(pattern, parts, with_handed_off);
    };
    rejected("let z = [{}, {}, {}]", {"h", "x", "y"});
    rejected("let z = [{}, {}, {}]", {"h", "1", "true"});
    rejected("let z = [{}, {}, {}]", {"h", "true", "-(1 + 2)"});
    rejected("let z = [{}, {}, {}]", {"h", "1", "2.0"});
    rejected("let z = [{}, {}, {}]", {"h", "half", "1"});
    rejected("let z = [{}, {}, {}]", {"h", "\"a\"", "x"});
    rejected("let z = [{}, {}, {}]", {"h", "k", "1"});
    rejected("let z = [{}, {}, {}]", {"h", "[1]", "[2, 3]"});
    rejected("let z = [{}, {}, {}]", {"h", "[]", "y"});
    rejected("let z = [[{}], [{}], [{}]]", {"h", "x", "y"});
    rejected("let z = [{}, {}, {}]", {"h", "[x]", "[y]"});
    rejected("let z = [..[{}], {}, {}]", {"h", "x", "y"});
    rejected("let z = [..{}, {}, {}]", {"h", "x", "y"});
    rejected("let z = [{}, ..[{}], {}]", {"h", "x", "y"});
    rejected("let z = [..{}, ..{}, {}]", {"h", "[x]", "y"});
    rejected("let z = [{}, {}, {}]", {"s.a", "x", "y"});
    rejected("w.m([{}, {}, {}])", {"h", "x", "y"});
    // The parameter is what is left to slice 6.
    rejected("w.m([{}, {}, {}])", {"h", "1", "true"});
}

// Where no view can be formed: no arm is an initializer, a returned value or an argument.
TEST(AnalysisArrays, AHandedOffArmDoesNotStopTheOthersFromBeingCompared) {
    const auto rejected = [](std::string_view pattern, std::array<std::string_view, 3> parts) {
        expect_one_mismatch_in_every_order(pattern, parts, with_handed_off);
    };
    constexpr std::string_view kArms{"_ = match k {{ .one => {}, .two => {}, .three => {} }}"};
    rejected(kArms, {"h", "x", "y"});
    rejected(kArms, {"[h]", "[x]", "[y]"});
    rejected(kArms, {"h", "1", "true"});
    rejected(kArms, {"h", "\"a\"", "x"});
    rejected("let z = [match k {{ .one => {}, .two => {}, .three => {} }}]", {"h", "x", "y"});
    rejected("w.m(match k {{ .one => {}, .two => {}, .three => {} }})", {"h", "1", "true"});
}

// At a view site a value that can be viewed and one that cannot are never of one type.
TEST(AnalysisArrays, AHandedOffArmOfAViewSiteStillSetsAViewAgainstAValue) {
    const auto rejected = [](std::string_view pattern, std::array<std::string_view, 3> parts) {
        expect_one_mismatch_in_every_order(pattern, parts, with_handed_off);
    };
    constexpr std::string_view kBound{"let z = match k {{ .one => {}, .two => {}, .three => {} }}"};
    rejected(kBound, {"h", "x", "true"});
    rejected(kBound, {"h", "1", "x"});
    rejected(kBound, {"h", "v", "k"});
    rejected(kBound, {"h", "[x]", "byte"});
    rejected("w.m(match k {{ .one => {}, .two => {}, .three => {} }})", {"h", "x", "true"});
}

TEST(AnalysisArrays, AHandedOffPartDoesNotStopTwoArgumentsFromBeingCompared) {
    expect_one_mismatch_in_every_order("_ = same([{}], [{}], [{}])", {"h", "x", "y"},
                                       with_handed_off);
}

TEST(AnalysisArrays, AHandedOffVariableIsGivenOneType) {
    const auto rejected = [](std::string_view pattern, std::array<std::string_view, 3> parts) {
        expect_one_mismatch_in_every_order(pattern, parts, with_handed_off);
    };
    rejected("var z = h\nz = {}\nz = {}\nz = {}", {"h", "x", "y"});
    rejected("var z = h\nz = {}\nz = {}\nz = {}", {"h", "1", "true"});
    rejected("var z = [h]\nz[0] = {}\nz[0] = {}\nz[0] = {}", {"h", "x", "y"});
    rejected("var z = [h]\nz = [{}]\nz = [{}]\nz = [{}]", {"h", "x", "y"});
    rejected("var z = h\nz[0] = {}\nz[0] = {}\nz[0] = {}", {"h", "x", "y"});
}

// Each of these is valid for the types that its values really have.
TEST(AnalysisArrays, WhatTheTypesOfHandedOffValuesAllowIsAccepted) {
    for (const std::string_view statement : {
             "let z = [g.a, x, x]",
             "let z = [g.c, 1, byte, 2]",
             "let z = [g.c, 200 - 199, num]",
             "let z = [g.c, num + 1, arr[0]]",
             "let z = [g.a, g.a, x]",
             "let z = [v, s.a]",
             "let z = [s.a, v]",
             "let z = [o.a, Option.some(1), ob]",
             "let z = [o.a, ob, .none, .some(byte), Option.some(g.c)]",
             "let z = [g.a, [x][0], x]",
             "_ = same([g.c], [byte], [1])",
             "_ = same([g.a], [x], [x])",
             "var z = g.c\nz = 1\nz = byte\nz += 2\nz += num\nz -= g.c",
             "var z = o.a\nz = Option.some(1)\nz = ob\nz = .none",
             "var z = g.a\nz = x\nz = g.a\nz = x",
             "var z = [g.a, x]\nz[0] = x\nz[1] = g.a",
             "var z = [g.c, byte]\nz[0] += 1\nz[1] = 2",
             // A generic function forms a view from each argument of a view parameter.
             "views(g.a, x, y)",
             // A match whose handed-off arm may give a view forms it from each of the others.
             "let z = match k { .one => s.a, .two => x, .three => y }",
             "var z = match k { .one => s.a, .two => x, .three => y }",
             "views(s.a, match k { .one => s.a, .two => x, .three => y }, y)",
             "_ = same(1, g.c, 2)",
             // Negation and the logical operators are no arithmetic.
             "let z = [b.a, !b.a, b.a && true, flag]",
             // A case of another enum is no Option, whatever its name is.
             "let z = [q.a, Q.none, Q.some(x)]",
             "let z = [q.a, Q.some(x), qv]",
             // The value of an err() is the error, not the success.
             "let z = [r.a, Result.ok(x), Result.err(E.e)]",
             "let z = [r.a, .ok(x), .err(E.e)]",
             // Arithmetic on values that are left to slice 6 gives no i64.
             "let z = [g.c, g.c + g.c, byte]",
             "let z = [g.c, 1, g.c + g.c]",
             "let z = [q.a, Q.none, .some(x), qv]",
             // A method that takes one value is no case that holds it.
             "let z = [gs[0].at(0), byte]",
             "let z = [(gg).at(0), byte]",
             "var z = gs[0].at(0)\nz = byte",
             "var z = g.c\nz = gs[0].at(0)\nz = byte",
             "_ = match k { .one => g.c, .two => gs[0].at(0), .three => byte }",
             "_ = same(g.c, gs[0].at(0), byte)",
             "let z = [(mv(g.c)).get(0), o.a]",
             "var z = [mv(g.c).get(0)]\nz[0] = o.a",
             "let z = [[gs[0].at(0)], [byte]]",
             "let z = [Option.some(gs[0].at(0)), Option.some(byte)]",
         }) {
        expect_valid(statement);
    }
}

// An array that is made of literals is no number, however it is made.
TEST(AnalysisArrays, AnArrayMadeOfLiteralsIsNoNumber) {
    for (const std::string_view array :
         {"M", "(M)", "id(M)", "[M, x][0]", "[[1, 2], [3, 4]][0]", "[M][0]", "two() catch M",
          "match k { .one => arr, .two => arr, .three => arr }", "Two { a: M, c: byte }.a"}) {
        for (const std::string_view pattern :
             {"let z = [g.a, {}, x]", "let z = [x, {}, g.a]", "let z = [{}, g.a, x]",
              "_ = match k {{ .one => g.a, .two => {}, .three => x }}",
              "_ = match k {{ .one => {}, .two => g.a, .three => x }}",
              "var z = g.a\nz = {}\nz = x", "var z = [g.a]\nz[0] = {}\nz[0] = x",
              "_ = same(g.a, {}, [1, 2])", "let z = [[g.a], [{}], [x]]"}) {
            std::string value{array};
            if (const std::size_t at = value.find('M'); at != std::string::npos) {
                value.replace(at, 1, kLiterals);
            }
            expect_valid(std::vformat(pattern, std::make_format_args(value)));
        }
    }
    // Neither is an element of such an array, or what a match or a call of literals gives.
    for (const std::string_view statement :
         {"let z = [g.c, arr[0], byte]", "let z = [g.c, [1, 2][0] + 1, byte]",
          "let z = [g.c, match k { .one => 1, .two => 2, .three => 3 }, byte]",
          "let z = [g.c, id(1), byte]",
          "let z = match k { .one => s.a, .two => x, .three => [[1, 2], [3, 4]][0] }"}) {
        expect_valid(statement);
    }
    // A literal, a negation, arithmetic and a constant of a number are numbers.
    for (const std::string_view number :
         {"1", "(1)", "-1", "1 + 2", "num", "-num", "arr[0] + 1", "2.0"}) {
        SCOPED_TRACE(number);
        const std::vector<Reported> found =
            with_handed_off(std::format("let z = [g.c, {}, true]", number));
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code, "NX0401");
    }
}

// A match at a view site whose type is partly left to slice 6 asks its arms for that view.
TEST(AnalysisArrays, ANestedMatchAtAViewSiteFormsViews) {
    constexpr std::string_view kInner{"match k { .one => x, .two => y, .three => x }"};
    for (const std::string_view pattern :
         {"let z = match k {{ .one => mv(g.c), .two => {}, .three => y }}",
          "var z = match k {{ .one => mv(g.c), .two => ({}), .three => y }}",
          "let z = match k {{ .one => mv(g.c), .two => match k {{ .one => {}, .two => y, "
          ".three => x }}, .three => y }}",
          "views(mv(g.c), {}, y)"}) {
        expect_valid(std::vformat(pattern, std::make_format_args(kInner)));
    }
}

// What a value says of the parts that its own type leaves open is compared too.
TEST(AnalysisArrays, WhatAValueSaysOfAHandedOffPartIsCompared) {
    const auto rejected = [](std::string_view pattern, std::array<std::string_view, 3> parts) {
        expect_one_mismatch_in_every_order(pattern, parts, with_handed_off);
    };
    rejected("let z = [{}, {}, {}]",
             {"g.a", "match k { .one => g.a, .two => x, .three => g.a }", "y"});
    rejected("let z = [{}, {}, {}]", {"[g.a, x]", "[g.a, y]", "[g.a, g.a]"});
    rejected("let z = [{}, {}, {}]", {"g.a", "Option.some(x)", "Option.some(y)"});
    rejected("let z = [{}, {}, {}]",
             {"g.a", "Option.some(Option.some(x))", "Option.some(Option.some(y))"});
    rejected("var z = Option.some(g.a)\nz = {}\nz = {}\nz = {}",
             {"Option.some(x)", "Option.some(y)", "Option.some(g.a)"});
    rejected("let z = [{}, {}, {}]", {"[g.a, g.a]", "..[[g.a, x]]", "[g.a, y]"});
    // A dot case of what is known to be an Option says what it holds.
    rejected("let z = [{}, {}, {}]", {"opt(g.a)", ".some([x])", ".some([y])"});
    rejected("let z = [{}, {}, {}]", {"r.a", "Result.ok(x)", "Result.ok(y)"});
    rejected("let z = [{}, {}, {}]", {"r.a", "Result.err(x)", "Result.err(y)"});
    // Arguments that are reported are not compared again.
    const std::vector<Reported> found = with_handed_off("_ = same(x, true, g.a)");
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front().code, "NX0401");
}

// A case written with a dot is of an enum, an Option or a Result, so of no type beside an array or
// a scalar. Where the other stands first, the case has no expected type (NX0405).
// Each order of the parts, in an array and in the arms of a match, is one report: NX0401, or NX0405
// where the dot case leads.
void expect_one_dot_case_report_in_every_order(std::array<std::string_view, 3> parts) {
    std::ranges::sort(parts);
    for (bool more = true; more; more = std::ranges::next_permutation(parts).found) {
        for (const std::string_view pattern :
             {"let z = [{}, {}, {}]", "_ = match k {{ .one => {}, .two => {}, .three => {} }}",
              "let z = match k {{ .one => {}, .two => {}, .three => {} }}"}) {
            const std::string statement =
                std::vformat(pattern, std::make_format_args(parts[0], parts[1], parts[2]));
            SCOPED_TRACE(statement);
            const std::vector<Reported> found = with_handed_off(statement);
            ASSERT_EQ(found.size(), 1U);
            EXPECT_TRUE(found.front().code == "NX0401" || found.front().code == "NX0405");
        }
    }
}

TEST(AnalysisArrays, ACaseWrittenWithADotIsNoArray) {
    expect_one_dot_case_report_in_every_order({"g.a", ".some(x)", "x"});
    expect_one_dot_case_report_in_every_order({"g.a", ".none", "x"});
    expect_one_dot_case_report_in_every_order({"g.a", ".some(x)", "true"});
    expect_one_dot_case_report_in_every_order({"g.a", ".ok(x)", "1"});
    expect_valid("let z = [o.a, .some(1), ob]");
    expect_valid("let z = [o.a, .none, .some(g.c)]");
}

// The variable's type is what the values of its initializer say of it too.
TEST(AnalysisArrays, AnAssignmentIsComparedWithWhatTheInitializerSays) {
    for (const std::string_view statement :
         {"var z = [g.a, x]\nz[0] = y", "var z = [g.a, x]\nz = [y, y]",
          "var z = [[g.a], [x]]\nz[0][0] = y", "var z = Option.some(x)\nz = Option.some(y)",
          "var z = [g.a, [x][0]]\nz[1] = y"}) {
        SCOPED_TRACE(statement);
        const std::vector<Reported> found = with_handed_off(statement);
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code, "NX0401");
    }
}

TEST(AnalysisArrays, ACompoundAssignmentGivesAValueOfTheVariablesType) {
    for (const std::string_view statement :
         {"var z = g.c\nz = true\nz += 1", "var z = g.c\nz += 1\nz = true",
          "var z = g.c\nz += byte\nz = x", "var z = g.c\nz = x\nz -= byte",
          "var z = [g.c]\nz[0] = true\nz[0] += 1", "var z = g.c\nz = 1\nz += true"}) {
        SCOPED_TRACE(statement);
        EXPECT_EQ(with_handed_off(statement).size(), 1U);
    }
    // One that is reported is not compared again.
    const auto found = with_handed_off("var z = [g.a]\nz += x");
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front().code, "NX0404");
    // A part that is deeper than what the initializer says there is takes nothing from it. Slice 6
    // refuses the index into a bool.
    EXPECT_TRUE(with_handed_off("var z = [b.a, flag]\nz[0][0] = 5").empty());
}

}  // namespace
