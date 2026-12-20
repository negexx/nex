// The expression engine of the checker (slice 5 spec, Typing rules): literals, names, bindings,
// plain calls, assignment and the value of return, with the tables that it records.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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
using analysis_fixture::kDecls;
using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::TargetKind;

struct Row {
    std::string_view statements;
    std::string_view code;  // empty: clean
};

void expect_rows(const std::vector<Row>& rows, std::string_view declarations = kDecls) {
    for (const Row& row : rows) {
        SCOPED_TRACE(row.statements);
        const std::vector<std::string> expected =
            row.code.empty() ? std::vector<std::string>{}
                             : std::vector<std::string>{std::string{row.code}};
        EXPECT_EQ(codes_in_body(declarations, row.statements), expected);
    }
}

[[nodiscard]] std::vector<Reported> one_in_main(std::string code, std::uint64_t line) {
    return {{.code = std::move(code), .module = "main", .line = line}};
}

// The types of every expression of the first module that has one, spelled, in ExprId order.
[[nodiscard]] std::vector<std::string> expression_types(const Typed& typed) {
    std::vector<std::string> all;
    for (const std::optional<nex::analysis::ExprInfo>& info :
         typed.analysis.modules.front().expressions) {
        if (info) {
            all.push_back(typed.analysis.types.spell(info->type, typed.checked.resolution));
        }
    }
    return all;
}

// The types of the let, var and const statements of the first module, spelled, in StmtId order.
[[nodiscard]] std::vector<std::string> binding_types(const Typed& typed) {
    std::vector<std::string> all;
    for (const auto& [site, type] : typed.analysis.modules.front().bindings) {
        if (std::holds_alternative<nex::StmtId>(site)) {
            all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
        }
    }
    return all;
}

TEST(AnalysisExpressions, BodyStatements) {
    expect_rows({
        {.statements = "let x = 5", .code = "NX0405"},
        {.statements = "let x = 1 + 2", .code = "NX0405"},
        {.statements = "let x: u8 = 256", .code = "NX0403"},
        {.statements = "let x: u8 = -1", .code = "NX0403"},
        {.statements = "let x: f32 = 3.5e38", .code = "NX0403"},
        {.statements = "let x: i8 = -128", .code = ""},
        {.statements = "let x: f32 = 3.4e38", .code = ""},
        {.statements = "let x: u32 = 4_096", .code = ""},
        {.statements = "let done = false", .code = ""},
        {.statements = "let t = \"café\"", .code = ""},
        {.statements = "let x: f64 = 1", .code = "NX0401"},
        {.statements = "let x: u8 = 1.5", .code = "NX0401"},
        {.statements = "let x: u16 = byte()", .code = "NX0401"},
        {.statements = "print(1.5)", .code = "NX0401"},
        {.statements = "assert(1)", .code = "NX0401"},
        {.statements = "_ = byte(1)", .code = "NX0401"},
        {.statements = "let g = byte", .code = "NX0401"},
        {.statements = "print(1)", .code = ""},
        {.statements = "_ = 18446744073709551615", .code = ""},
        {.statements = "let x: u8 = byte()", .code = ""},
        {.statements = "_ = 18446744073709551616", .code = "NX0403"},
        {.statements = "let x: u8 = 0xFF", .code = ""},
        {.statements = "let x: u8 = 0b1111_1111", .code = ""},
        {.statements = "let x: u32 = 0xdead_BEEF", .code = ""},
        {.statements = "let x: u8 = 0x100", .code = "NX0403"},
        {.statements = "let x: u8 = 0b1_0000_0000", .code = "NX0403"},
        {.statements = "let x: Option = .none", .code = "NX0401"},
        {.statements = "var x: u8 = 0\nx = true", .code = "NX0401"},
    });
}

TEST(AnalysisExpressions, TheRangeOfEveryIntegerTypeIsChecked) {
    expect_rows({
        {.statements = "let x: i8 = 127", .code = ""},
        {.statements = "let x: i8 = 128", .code = "NX0403"},
        {.statements = "let x: i8 = -129", .code = "NX0403"},
        {.statements = "let x: u16 = 65536", .code = "NX0403"},
        {.statements = "let x: i32 = -2147483648", .code = ""},
        {.statements = "let x: i64 = -9223372036854775808", .code = ""},
        {.statements = "let x: i64 = 9223372036854775808", .code = "NX0403"},
        {.statements = "let x: usize = 18446744073709551615", .code = ""},
        {.statements = "let x: isize = 9223372036854775808", .code = "NX0403"},
        {.statements = "let x: u64 = -0", .code = ""},
        {.statements = "let x: i8 = -(128)", .code = ""},
        {.statements = "let x: u8 = (((256)))", .code = "NX0403"},
        {.statements = "_ = -9223372036854775808", .code = ""},
        {.statements = "_ = -9223372036854775809", .code = "NX0403"},
    });
}

TEST(AnalysisExpressions, AFloatLiteralIsRejectedOnlyWhenItIsTooLarge) {
    expect_rows({
        {.statements = "let x: f32 = 1e-50", .code = ""},
        {.statements = "let x: f64 = 1e-999", .code = ""},
        {.statements = "let x: f64 = 0.000_1e-400", .code = ""},
        {.statements = "let x: f64 = 0.0e999999", .code = ""},
        {.statements = "let x: f64 = 1e999", .code = "NX0403"},
        {.statements = "let x: f64 = 0.000_1e400", .code = "NX0403"},
        {.statements = "let x: f64 = 1e99999999999999999999", .code = "NX0403"},
        {.statements = "let x: f64 = -1e309", .code = "NX0403"},
        {.statements = "let x: f64 = 3.5e38", .code = ""},
        {.statements = "_ = 1e39", .code = ""},
    });
}

TEST(AnalysisExpressions, AnIntegerBeyondTheCompilerLimitIsNX0702) {
    const std::string digits(2000, '9');
    EXPECT_EQ(codes_in_body(kDecls, "_ = " + digits),
              std::vector<std::string>{std::string{"NX0702"}});
}

TEST(AnalysisExpressions, ALetWithNothingToTakeItsTypeFromIsNX0405) {
    expect_rows({
        {.statements = "let x = 1.5", .code = "NX0405"},
        {.statements = "var x = -1", .code = "NX0405"},
        {.statements = "let x = ((5))", .code = "NX0405"},
        {.statements = "let xs = [1, 2]", .code = "NX0405"},
        {.statements = "const n = 5\nlet x = n", .code = "NX0405"},
        {.statements = "const done = false\nlet x = done", .code = ""},
        {.statements = "let a: u8 = 1\nlet x = a", .code = ""},
        {.statements = "let x = 1 < 2", .code = ""},
        {.statements = "let x = 99999999999999999999999999", .code = "NX0405"},
    });
}

TEST(AnalysisExpressions, ACallOfAPlainFunctionIsChecked) {
    constexpr std::string_view kDeclarations{"struct Point { x: u8 }\n"
                                             "enum E { bad }\n"
                                             "fn two(a: u8, b: bool) -> u8 { return a }\n"
                                             "fn none() {}\n"
                                             "fn fallible() -> u8 throws(E) { return 0 }\n"};
    expect_rows(
        {
            {.statements = "let x: u8 = two(1, true)", .code = ""},
            {.statements = "_ = two(true, true)", .code = "NX0401"},
            {.statements = "_ = two(1, 2)", .code = "NX0401"},
            {.statements = "_ = two(1)", .code = "NX0401"},
            {.statements = "_ = two(1, true, 3)", .code = "NX0401"},
            {.statements = "_ = two(256, true)", .code = "NX0403"},
            {.statements = "none()", .code = ""},
            {.statements = "(none)()", .code = ""},
            {.statements = "let r: Result<u8, E> = fallible()\n_ = r", .code = ""},
            {.statements = "let x: u8 = fallible()", .code = "NX0401"},
            {.statements = "let a: u8 = 1\na()", .code = "NX0401"},
            {.statements = "none()()", .code = "NX0401"},
            {.statements = "_ = Point()", .code = "NX0401"},
            {.statements = "_ = Point", .code = "NX0401"},
            {.statements = "_ = E", .code = "NX0401"},
            {.statements = "let p = print", .code = "NX0401"},
            {.statements = "print(1, 2)", .code = "NX0401"},
            {.statements = "assert()", .code = "NX0401"},
            {.statements = "assert(true)", .code = ""},
            {.statements = "print(\"a\")", .code = ""},
            {.statements = "print(false)", .code = ""},
            {.statements = "print(none())", .code = "NX0401"},
        },
        kDeclarations);
}

TEST(AnalysisExpressions, PrintTakesAPayloadFreeEnum) {
    EXPECT_EQ(type_errors("enum Light { on, off }\n"
                          "fn f(l: Light) {\n"
                          "    print(l)\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("enum E { bad, worse(u8) }\n"
                          "fn f(e: E) {\n"
                          "    print(e)\n"
                          "}\n"),
              one_in_main("NX0401", 3));
}

TEST(AnalysisExpressions, PrintTakesTheErrorEnumsOfTheLibrary) {
    EXPECT_EQ(type_errors("import std.fs.{IoError}\n"
                          "fn f(a: AllocError, i: IoError) {\n"
                          "    print(a)\n"
                          "    print(i)\n"
                          "}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisExpressions, APrintOfAGenericParameterIsNotReported) {
    EXPECT_EQ(type_errors("fn f<T>(x: T) {\n    print(x)\n}\n"), std::vector<Reported>{});
}

TEST(AnalysisExpressions, AnUntypedConstantTakesEachUse) {
    constexpr std::string_view kDeclarations{"const limit = 10\n"
                                             "const half = 0.5\n"
                                             "const other = limit\n"};
    expect_rows(
        {
            {.statements = "let a: u8 = limit", .code = ""},
            {.statements = "let b: i64 = limit", .code = ""},
            {.statements = "let c: f32 = limit", .code = "NX0401"},
            {.statements = "let a: f32 = half", .code = ""},
            {.statements = "let a: u8 = half", .code = "NX0401"},
            {.statements = "let a: u8 = other", .code = ""},
            {.statements = "print(limit)", .code = ""},
            {.statements = "assert(limit)", .code = "NX0401"},
            {.statements = "const n = 3\nlet a: u8 = n\nlet b: u64 = n", .code = ""},
        },
        kDeclarations);
}

TEST(AnalysisExpressions, AConstantOfAnotherModuleIsTypedWhereItIsDeclared) {
    const Typed typed =
        type_check({{.path = "lib", .text = "pub const text = \"a\"\npub const size = 4\n"},
                    {.path = "main",
                     .text = "import lib\n"
                             "import lib.{size as n}\n"
                             "const copy = lib.text\n"
                             "fn f() {\n"
                             "    let a: str = copy\n"
                             "    let b: u8 = n\n"
                             "    let c: u8 = lib.size\n"
                             "    let d: bool = lib.text\n"
                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              one_in_main("NX0401", 8));
}

TEST(AnalysisExpressions, AConstantIsCheckedAgainstItsAnnotation) {
    EXPECT_EQ(type_errors("const a: u8 = 256\n"), one_in_main("NX0403", 1));
    EXPECT_EQ(type_errors("const a: bool = \"b\"\n"), one_in_main("NX0401", 1));
    EXPECT_EQ(type_errors("const a: u8 = 1\nconst b: u16 = a\n"), one_in_main("NX0401", 2));
}

// R12: each cycle is one mistake, and the uses of its constants say nothing more.
TEST(AnalysisExpressions, ACycleOfConstantsIsNX0701Once) {
    EXPECT_EQ(type_errors("const a = b\n"
                          "const b = a\n"
                          "const c = c\n"
                          "fn f() {\n"
                          "    let x: u8 = a\n"
                          "    let y = b\n"
                          "    let z: bool = c\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = 1},
                                     {.code = "NX0701", .module = "main", .line = 3}}));
}

TEST(AnalysisExpressions, ALongChainOfConstantsIsTyped) {
    constexpr std::size_t kLength = 100'000;
    // Each constant names the next one, so the first use walks the whole chain.
    std::string text{"fn f() {\n    let x: bool = c0\n}\n"};
    for (std::size_t at = 0; at + 1 < kLength; ++at) {
        std::format_to(std::back_inserter(text), "const c{} = c{}\n", at, at + 1);
    }
    std::format_to(std::back_inserter(text), "const c{} = 1\n", kLength - 1);
    EXPECT_EQ(type_errors(text), one_in_main("NX0401", 2));
}

TEST(AnalysisExpressions, AWrongReturnValueIsNX0504) {
    EXPECT_EQ(type_errors("fn g() -> u8 {\n    return true\n}\n"), one_in_main("NX0504", 2));
    EXPECT_EQ(type_errors("fn h() {\n    return 1\n}\n"), one_in_main("NX0504", 2));
    EXPECT_EQ(type_errors("fn g() -> bool {\n    return 1\n}\n"), one_in_main("NX0504", 2));
    EXPECT_EQ(type_errors("fn g() -> u8 {\n    return 256\n}\n"), one_in_main("NX0403", 2));
    EXPECT_EQ(type_errors("test \"t\" {\n    return 1\n}\n"), one_in_main("NX0504", 2));
    EXPECT_EQ(type_errors("fn g(a: u8) -> u8 {\n    return a\n}\n"), std::vector<Reported>{});
}

TEST(AnalysisExpressions, AnExpressionBodyIsTheReturnValue) {
    EXPECT_EQ(type_errors("fn g() -> u8 => 1\n"), std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn g() -> u8 => true\n"), one_in_main("NX0504", 1));
}

TEST(AnalysisExpressions, MethodsAndTestsAreChecked) {
    EXPECT_EQ(type_errors("struct S { n: u8\n"
                          "    fn get() -> u8 { return n }\n"
                          "    fn me() -> S { return self }\n"
                          "    fn wrong() -> bool { return n }\n"
                          "}\n"),
              one_in_main("NX0504", 4));
    EXPECT_EQ(type_errors("test \"t\" {\n    assert(1)\n}\n"), one_in_main("NX0401", 2));
    EXPECT_EQ(type_errors("struct S { n: u8 }\n"
                          "interface I { fn get() -> u8 }\n"
                          "impl I for S {\n"
                          "    fn get() -> u8 { return true }\n"
                          "}\n"),
              one_in_main("NX0504", 4));
}

// A field of a generic struct has the type that the instance of the impl gives it.
TEST(AnalysisExpressions, ABareFieldOfAnInstantiatedImplHasTheTypeOfTheInstance) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct P<T> { a: T }\n"
                                             "interface I { fn get() -> u8 }\n"
                                             "impl I for P<u8> {\n"
                                             "    fn get() -> u8 { return a }\n"
                                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    ASSERT_EQ(typed.analysis.handoffs.size(), 1U);  // the impl itself, which is unchecked
    EXPECT_EQ(typed.analysis.handoffs.back().reason,
              nex::analysis::HandoffReason::unchecked_interface);
}

TEST(AnalysisExpressions, BlocksAreWalked) {
    expect_rows({
        {.statements = "if true {\n    let x = 5\n}", .code = "NX0405"},
        {.statements = "if true {\n} else if true {\n} else {\n    let x = 5\n}", .code = "NX0405"},
        {.statements = "for i in 0..3 {\n    let x = 5\n}", .code = "NX0405"},
    });
}

// What is valid stays silent.
TEST(AnalysisExpressions, WhatIsValidIsNotReported) {
    expect_rows({
        {.statements = "let a: u8 = 1\nlet b: u8 = a + a", .code = ""},
        {.statements = "let p = Point { x: 1, y: 2 }\nlet v: u8 = p.x", .code = ""},
        {.statements = "let x: u32 = u32(byte())", .code = ""},
        {.statements = "let e: E = .worse(1)", .code = ""},
        {.statements = "for i in 0..3 {\n    let k: usize = i\n}", .code = ""},
        {.statements = "let a: [u8; 1] = [1]\nlet v: View<u8> = a", .code = ""},
        {.statements = "let x: u8 = fallible()?", .code = "NX0502"},  // f returns no Result
    });
}

TEST(AnalysisExpressions, AnArrayPassedForAViewIsNotAMismatch) {
    EXPECT_EQ(type_errors("fn read_it(v: View<u8>) {}\n"
                          "fn edit_it(edit v: ViewMut<u8>) {}\n"
                          "fn f(a: [u8; 3], edit b: Buffer<u8>) {\n"
                          "    read_it(a)\n"
                          "    read_it(b)\n"
                          "    edit_it(b)\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn read_it(v: View<u16>) {}\n"
                          "fn f(a: [u8; 3]) {\n"
                          "    read_it(a)\n"
                          "}\n"),
              one_in_main("NX0401", 3));
}

TEST(AnalysisExpressions, TheTablesRecordTypesBindingsAndTargets) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn id(x: u8) -> u8 { return x }\n"
                                             "fn f() {\n"
                                             "    let a = id(200)\n"
                                             "}\n"}});
    // x, then 200 and the call: the callee has no type.
    EXPECT_EQ(expression_types(typed), (std::vector<std::string>{"u8", "u8", "u8"}));
    EXPECT_EQ(binding_types(typed), (std::vector<std::string>{"u8"}));
    const nex::analysis::ModuleTypes& module = typed.analysis.modules.front();
    const auto functions = std::ranges::count_if(module.targets, [](const auto& target) {
        return target && target->kind == TargetKind::function;
    });
    EXPECT_EQ(functions, 2);  // the call and its callee
    ASSERT_EQ(module.paths.size(), 2U);
    EXPECT_EQ(module.paths.begin()->second.size(), 1U);
}

// The identity T(x) holds for bool as for every scalar, through an alias too. Nothing else
// converts to bool.
TEST(AnalysisExpressions, ABoolConvertsOnlyFromABool) {
    constexpr std::string_view kDeclarations{"type Flag = bool\n"};
    expect_rows(
        {
            {.statements = "let a = true\nlet x: bool = bool(a)", .code = ""},
            {.statements = "let x: bool = Flag(true)", .code = ""},
            {.statements = "let x: bool = (bool)((false))", .code = ""},
            {.statements = "let a: u8 = 1\n_ = bool(a)", .code = "NX0403"},
            {.statements = "_ = bool(1)", .code = "NX0403"},
            {.statements = "_ = Flag(1)", .code = "NX0403"},
            {.statements = "_ = bool()", .code = "NX0403"},
            {.statements = "_ = bool(true, false)", .code = "NX0403"},
            {.statements = "let x: u8 = bool(true)", .code = "NX0401"},
        },
        kDeclarations);
    // The call and its callee name the conversion, and the callee has no type.
    const Typed typed =
        type_check({{.path = "main", .text = "fn f(a: bool) {\n    let x = bool(a)\n}\n"}});
    const nex::analysis::ModuleTypes& module = typed.analysis.modules.front();
    const auto conversions = std::ranges::count_if(module.targets, [&](const auto& target) {
        return target && target->kind == TargetKind::conversion &&
               typed.analysis.types.spell(target->type, typed.checked.resolution) == "bool";
    });
    EXPECT_EQ(conversions, 2);
    EXPECT_EQ(expression_types(typed), (std::vector<std::string>{"bool", "bool"}));
    EXPECT_EQ(binding_types(typed), (std::vector<std::string>{"bool"}));
}

// TypeTable::spell expands a shared graph into a tree, so its output is bounded.
TEST(AnalysisExpressions, ASpelledTypeInAMessageIsBounded) {
    std::string text{"type A0 = Result<u8, u8>\n"};
    for (int at = 1; at < 40; ++at) {
        std::format_to(std::back_inserter(text), "type A{} = Result<A{}, A{}>\n", at, at - 1,
                       at - 1);
    }
    text += "fn f(a: A39) {\n    let x: u8 = a\n}\n";
    const Typed typed = type_check({{.path = "main", .text = text}});
    ASSERT_EQ(typed.analysis.diagnostics.size(), 1U);
    const std::string& message = typed.analysis.diagnostics.front().message;
    EXPECT_LE(message.size(), nex::analysis::kMaxSpelledLength + 64);
    EXPECT_NE(message.find("..."), std::string::npos);
}

TEST(AnalysisExpressions, ADeepSumIsChecked) {
    constexpr std::size_t kTerms = 100'000;
    std::string sum{"1"};
    for (std::size_t at = 1; at < kTerms; ++at) {
        sum += " + 1";
    }
    EXPECT_EQ(codes_in_body(kDecls, "let x: u64 = " + sum), std::vector<std::string>{});
    EXPECT_EQ(codes_in_body(kDecls, "let x = " + sum),
              std::vector<std::string>{std::string{"NX0405"}});
}

}  // namespace
