// The operators of the checker (slice 5 spec, Conversions and operators, R3): arithmetic,
// comparisons, logical and unary operators, compound assignment, numeric conversions, conditions
// and the bounds of a for.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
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
using nex::analysis::HandoffReason;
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

// The types of the bindings of the first module that a statement makes, spelled, in StmtId order.
[[nodiscard]] std::vector<std::string> binding_types(const Typed& typed) {
    std::vector<std::string> all;
    for (const auto& [site, type] : typed.analysis.modules.front().bindings) {
        if (std::holds_alternative<nex::StmtId>(site)) {
            all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
        }
    }
    return all;
}

[[nodiscard]] std::vector<HandoffReason> handoff_reasons(const Typed& typed) {
    std::vector<HandoffReason> all;
    all.reserve(typed.analysis.handoffs.size());
    for (const nex::analysis::Handoff& handoff : typed.analysis.handoffs) {
        all.push_back(handoff.reason);
    }
    return all;
}

TEST(AnalysisOperators, OperatorsAndConversions) {
    expect_rows({
        {.statements = "let a: u8 = 1\nlet n: usize = 2\n_ = a < n", .code = "NX0401"},
        {.statements = "var a: u8 = 1\na += 1.5", .code = "NX0401"},
        {.statements = "let a: u8 = 1\n_ = u32(a) + 1\n_ = usize(a)\n_ = u8(a)", .code = ""},
        {.statements = "let a: u32 = 1\n_ = u8(a)", .code = "NX0403"},
        {.statements = "let a: i8 = 1\n_ = u16(a)", .code = "NX0403"},
        {.statements = "let a: u8 = 1\n_ = f64(a)", .code = "NX0403"},
        {.statements = "_ = u8(true)", .code = "NX0403"},
        {.statements = "let n: u8 = 1\nif n {\n}", .code = "NX0404"},
        {.statements = R"(_ = "a" == "b")", .code = "NX0404"},
        {.statements = "_ = true < false", .code = "NX0404"},
        {.statements = "let a: u8 = 1\n_ = -a", .code = "NX0404"},
        {.statements = "_ = !1", .code = "NX0404"},
        {.statements = "_ = true == false", .code = ""},
        {.statements = "_ = 1 < 2", .code = ""},
        {.statements = "let c: u8 = 0\n_ = 0 == c\n_ = c == 0", .code = ""},
        {.statements = "for i in 0..3 {\n    let k: usize = i\n}", .code = ""},
        {.statements = "let n: u8 = 1\nlet m: usize = 2\nfor i in n..m {\n}", .code = "NX0401"},
    });
}

TEST(AnalysisOperators, TheOperandDomains) {
    expect_rows(
        {
            {.statements = "let a: u8 = 1\n_ = a + a - a * a / a % a", .code = ""},
            {.statements = "let a: f32 = 1.0\n_ = a + 1.0 < a", .code = ""},
            {.statements = "_ = 1.5 == 2.5", .code = ""},
            {.statements = "_ = true + false", .code = "NX0404"},
            {.statements = R"(_ = "a" + "b")", .code = "NX0404"},
            {.statements = "_ = point() == point()", .code = "NX0404"},
            {.statements = "let e: E = byte_e()\n_ = e == e", .code = "NX0404"},
            {.statements = "let e: E = byte_e()\n_ = e != byte_e()", .code = "NX0404"},
            {.statements = "let a: u8 = 1\nlet b: i8 = 1\n_ = a == b", .code = "NX0401"},
            {.statements = "let a: f32 = 1.0\nlet b: f64 = 1.0\n_ = a * b", .code = "NX0401"},
            {.statements = "let a: u8 = 1\n_ = a == true", .code = "NX0401"},
            {.statements = "let a: u8 = 1\n_ = a < 1.5", .code = "NX0401"},
            {.statements = "let a: f64 = 1.0\n_ = 1 + a", .code = "NX0401"},
            {.statements = "let a: u8 = 1\n_ = a + 256", .code = "NX0403"},
            {.statements = "let a: u8 = 1\n_ = -1 + a", .code = "NX0403"},
        },
        "struct Point { x: u8, y: u8 }\n"
        "enum E { bad, worse(u8) }\n"
        "fn point() -> Point { return point() }\n"
        "fn byte_e() -> E { return .bad }\n");
}

// Literals and untyped constants take one type together: the expected one where they can, else
// i64, or u64 when one does not fit (R1), and f64 for floats.
TEST(AnalysisOperators, LiteralOperandsHaveOneType) {
    expect_rows(
        {
            {.statements = "let x: u8 = 1 + 2", .code = ""},
            {.statements = "let x: u8 = 200 + 300", .code = "NX0403"},
            {.statements = "let x: f32 = 1.0 + 2.0", .code = ""},
            {.statements = "let x: f64 = 1 + 2", .code = "NX0401"},
            {.statements = "let x: bool = 1 + 2", .code = "NX0401"},
            {.statements = "_ = 1 + 1.5", .code = "NX0401"},
            {.statements = "let x: u8 = 1 + 1.5", .code = "NX0401"},
            {.statements = "_ = 1 < 18446744073709551615", .code = ""},
            {.statements = "_ = 18446744073709551615 > 1", .code = ""},
            {.statements = "_ = 1 + (2 * 18446744073709551615)", .code = ""},
            {.statements = "_ = wide == 1", .code = ""},
            {.statements = "_ = 1 == -9223372036854775808", .code = ""},
            {.statements = "_ = -1 < 18446744073709551615", .code = "NX0403"},
            {.statements = "let a: u8 = limit + 1", .code = ""},
            {.statements = "let a: u8 = 1\n_ = a + limit * 2", .code = ""},
            {.statements = "let x = limit * 2", .code = "NX0405"},
            {.statements = "const n = 2 * 3\nlet a: u8 = n\nlet b: i64 = n", .code = ""},
            {.statements = "const n = -(2 * 3)\nlet a: i8 = n", .code = ""},
            {.statements = "const half = 1.0 / 2.0\nlet a: f32 = half", .code = ""},
            {.statements = "const n = 1 < 2\nlet b: bool = n", .code = ""},
        },
        "const limit = 10\nconst wide = 18446744073709551615\n");
}

TEST(AnalysisOperators, UnaryOperators) {
    expect_rows({
        {.statements = "let a: i8 = 1\n_ = -a\n_ = - -a", .code = ""},
        {.statements = "let a: isize = 1\n_ = -(a + 1)", .code = ""},
        {.statements = "let a: f64 = 1.0\n_ = -a", .code = ""},
        {.statements = "let a: usize = 1\n_ = -a", .code = "NX0404"},
        {.statements = "let x: u8 = -(1 + 2)", .code = "NX0404"},
        {.statements = "_ = -true", .code = "NX0404"},
        {.statements = "_ = -\"a\"", .code = "NX0404"},
        {.statements = "_ = !true\n_ = !(1 < 2)", .code = ""},
        {.statements = "let a: u8 = 1\n_ = !a", .code = "NX0404"},
        {.statements = "let x: u8 = !true", .code = "NX0401"},
    });
}

TEST(AnalysisOperators, LogicalOperatorsAndConditionsTakeBooleans) {
    expect_rows({
        {.statements = "_ = true && false || 1 == 2", .code = ""},
        {.statements = "if 1 < 2 {\n} else if !false {\n}", .code = ""},
        {.statements = "_ = true && 1", .code = "NX0404"},
        {.statements = "let a: u8 = 1\n_ = a || true", .code = "NX0404"},
        {.statements = "if 1 {\n}", .code = "NX0404"},
        {.statements = "if false {\n} else if byte() {\n}", .code = "NX0404"},
    });
    // At the first line of the operand or the condition, not at the operator.
    EXPECT_EQ(type_errors("fn f(a: u8) {\n"
                          "    _ = true &&\n"
                          "        a\n"
                          "}\n"),
              one_in_main("NX0404", 3));
    EXPECT_EQ(type_errors("fn f(a: u8) {\n"
                          "    if (a +\n"
                          "        a) {\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0404", 2));
}

TEST(AnalysisOperators, CompoundAssignmentFollowsItsOperator) {
    expect_rows({
        {.statements = "var a: u8 = 1\na += 1\na -= a\na *= 2\na /= 2\na %= 2", .code = ""},
        {.statements = "var a: f64 = 1.0\na += 1.5", .code = ""},
        {.statements = "var a: u8 = 1\nlet b: u16 = 1\na += b", .code = "NX0401"},
        {.statements = "var a: u8 = 1\na -= 256", .code = "NX0403"},
        {.statements = "var a = true\na *= false", .code = "NX0404"},
        {.statements = "var a = \"a\"\na /= \"b\"", .code = "NX0404"},
        {.statements = "var a: u8 = 1\na %= true", .code = "NX0404"},
    });
}

TEST(AnalysisOperators, TheLineIsTheOperatorsNotACommentsLine) {
    EXPECT_EQ(type_errors("fn f(a: u8, b: usize) {\n"
                          "    _ = (a // +\n"
                          "        +\n"
                          "        b)\n"
                          "}\n"),
              one_in_main("NX0401", 3));
    EXPECT_EQ(type_errors("fn f(a: str) {\n"
                          "    _ = (a // == ==\n"
                          "        // ==\n"
                          "        ==\n"
                          "        a)\n"
                          "}\n"),
              one_in_main("NX0404", 4));
    EXPECT_EQ(type_errors("fn f() {\n"
                          "    var a: u8 = 1\n"
                          "    a += // +=\n"
                          "        1.5\n"
                          "}\n"),
              one_in_main("NX0401", 3));
}

[[nodiscard]] constexpr bool in_conversion_table(std::string_view source,
                                                 std::string_view target) noexcept {
    // The table of the reference, Integer types and conversions.
    constexpr std::array<std::array<std::string_view, 2>, 26> kTable{{
        {"u8", "u16"},    {"u8", "u32"},   {"u16", "u32"},   {"u8", "u64"},    {"u16", "u64"},
        {"u32", "u64"},   {"u8", "usize"}, {"u16", "usize"}, {"u32", "usize"}, {"i8", "i16"},
        {"u8", "i16"},    {"i8", "i32"},   {"i16", "i32"},   {"u8", "i32"},    {"u16", "i32"},
        {"i8", "i64"},    {"i16", "i64"},  {"i32", "i64"},   {"u8", "i64"},    {"u16", "i64"},
        {"u32", "i64"},   {"i8", "isize"}, {"i16", "isize"}, {"i32", "isize"}, {"u8", "isize"},
        {"u16", "isize"},
    }};
    return std::ranges::contains(kTable, std::array<std::string_view, 2>{source, target});
}

TEST(AnalysisOperators, EveryConversionBetweenScalars) {
    constexpr std::array<std::string_view, 13> kScalars{"bool",  "i8",  "i16", "i32", "i64",
                                                        "u8",    "u16", "u32", "u64", "isize",
                                                        "usize", "f32", "f64"};
    for (const std::string_view source : kScalars) {
        for (const std::string_view target : kScalars) {
            const std::string text =
                std::format("fn f(a: {}) {{\n    _ = {}(a)\n}}\n", source, target);
            SCOPED_TRACE(text);
            const bool accepted = source == target || in_conversion_table(source, target);
            EXPECT_EQ(type_errors(text),
                      accepted ? std::vector<Reported>{} : one_in_main("NX0403", 2));
        }
    }
}

TEST(AnalysisOperators, AConversionTypesItsArgument) {
    expect_rows(
        {
            {.statements = "_ = u8(255)\n_ = i64(-1)\n_ = f32(1.5)\n_ = u16(200 + 100)",
             .code = ""},
            {.statements = "_ = u8(256)", .code = "NX0403"},
            {.statements = "_ = u8(-1)", .code = "NX0403"},
            {.statements = "_ = u8(1.5)", .code = "NX0403"},
            {.statements = "_ = f64(1)", .code = "NX0403"},
            {.statements = "_ = Count(byte())\n_ = Count(1)", .code = ""},
            {.statements = "let a: u64 = 1\n_ = Count(a)", .code = "NX0403"},
            {.statements = "let a: u8 = 1\nlet b: u32 = u32(a + 1)", .code = ""},
            {.statements = "_ = u8()", .code = "NX0403"},
            {.statements = "_ = u8(1, 2)", .code = "NX0403"},
            {.statements = "let a: u16 = u32(byte())", .code = "NX0401"},
            {.statements = "let a = \"a\"\n_ = str(a)", .code = "NX0401"},
        },
        "type Count = u32\nfn byte() -> u8 { return 0 }\n");
    const Typed typed =
        type_check({{.path = "main", .text = "fn f(a: u8) {\n    let x = usize(a)\n}\n"}});
    const nex::analysis::ModuleTypes& module = typed.analysis.modules.front();
    const auto conversions = std::ranges::count_if(module.targets, [&](const auto& target) {
        return target && target->kind == TargetKind::conversion &&
               typed.analysis.types.spell(target->type, typed.checked.resolution) == "usize";
    });
    EXPECT_EQ(conversions, 2);  // the call and its callee
    EXPECT_EQ(binding_types(typed), (std::vector<std::string>{"usize"}));
}

TEST(AnalysisOperators, TheBoundsOfAForHaveOneIntegerType) {
    expect_rows(
        {
            {.statements = "for i in 0..byte() {\n    let k: u8 = i\n}", .code = ""},
            {.statements = "for i in byte()..10 {\n    let k: u8 = i\n}", .code = ""},
            {.statements = "for _ in 0..18446744073709551615 {\n}", .code = ""},
            {.statements = "for i in limit..limit + 1 {\n    let k: usize = i\n}", .code = ""},
            {.statements = "for i in 0..byte() {\n    let k: usize = i\n}", .code = "NX0401"},
            {.statements = "for i in byte()..256 {\n}", .code = "NX0403"},
            {.statements = "for i in -1..3 {\n}", .code = "NX0403"},
            {.statements = "for _ in 0.0..1.0 {\n}", .code = "NX0401"},
            {.statements = "for i in \"a\"..\"b\" {\n}", .code = "NX0401"},
            {.statements = "for i in 0..true {\n}", .code = "NX0401"},
            // A bound that has no type leaves the counter without one.
            {.statements = "let s = \"ab\"\nfor i in 0..s.nope {\n    let k: str = i\n}",
             .code = "NX0301"},
        },
        "const limit = 3\nstruct Point { x: u8, y: u8 }\nfn byte() -> u8 { return 0 }\n");
    // Different types are reported at the second bound, a bound that is no integer at that bound.
    EXPECT_EQ(type_errors("fn f(n: u8, m: usize) {\n"
                          "    for i in n..\n"
                          "        m {\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0401", 3));
    EXPECT_EQ(type_errors("fn f(n: usize) {\n"
                          "    for i in 1.5..\n"
                          "        n {\n"
                          "    }\n"
                          "}\n"),
              one_in_main("NX0401", 2));
    const Typed typed = type_check(
        {{.path = "main",
          .text = "fn f(n: u16) {\n    for i in 0..n {\n    }\n    for _ in 0..3 {\n    }\n}\n"}});
    EXPECT_EQ(binding_types(typed), (std::vector<std::string>{"u16", "usize"}));
}

// What has no type, since it was reported, causes no second diagnostic.
TEST(AnalysisOperators, AnUnknownOperandIsSilent) {
    expect_rows({
        {.statements = "let s = \"ab\"\n_ = s.nope + \"a\"\n_ = -s.nope\n_ = !s.nope",
         .code = "NX0301"},
        {.statements = "let s = \"ab\"\nvar x = s.nope\nx += 1\nif x {\n}", .code = "NX0301"},
        {.statements = "let s = \"ab\"\n_ = u8(s.nope)\n_ = true && s.nope == 1", .code = "NX0301"},
        {.statements = "_ = (true + 1) < \"a\"", .code = "NX0404"},
        {.statements = "_ = (1 + 1.5) * true", .code = "NX0401"},
    });
    // The cycles are one mistake each (R12), and nothing else says them.
    EXPECT_EQ(type_errors("const a = a + 1\n"
                          "const b = c * 2\n"
                          "const c = -b\n"
                          "fn f() {\n"
                          "    let x: u8 = a + b + c\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = 1},
                                     {.code = "NX0701", .module = "main", .line = 2}}));
}

// An operation on a generic parameter that no constraint justifies is NX0404, one for each line
// that has one (`var c = a` has none).
TEST(AnalysisOperators, AnOperationOnAGenericParameterIsNX0404) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn f<T>(a: T, b: T) {\n"
                                             "    _ = a < b\n"
                                             "    _ = a + 1\n"
                                             "    _ = -a\n"
                                             "    _ = !a\n"
                                             "    _ = a && true\n"
                                             "    if a {\n"
                                             "    }\n"
                                             "    _ = u8(a)\n"
                                             "    for i in a..b {\n"
                                             "    }\n"
                                             "    var c = a\n"
                                             "    c += b\n"
                                             "}\n"}});
    std::vector<Reported> expected;
    for (const std::uint64_t line : {2U, 3U, 4U, 5U, 6U, 7U, 9U, 10U, 13U}) {
        expected.push_back({.code = "NX0404", .module = "main", .line = line});
    }
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics), expected);
    EXPECT_TRUE(handoff_reasons(typed).empty());
}

}  // namespace
