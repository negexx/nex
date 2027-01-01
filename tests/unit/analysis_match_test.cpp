// match, its patterns, its arms and exhaustiveness (slice 5 spec, Calls, literals and patterns; R6
// and R7).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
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

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;

constexpr std::string_view kDecls{"enum C { a, b, c(u8) }\n"
                                  "enum E { bad }\n"};

struct Row {
    std::string_view statements;
    std::string_view code;  // empty: clean
};

// The codes of the diagnostics of each row, as the body of a function with the parameters of the
// brief.
void expect_rows(const std::vector<Row>& rows, std::string_view declarations = kDecls) {
    for (const Row& row : rows) {
        SCOPED_TRACE(row.statements);
        const std::vector<Reported> errors = type_errors(std::format(
            "{}fn f(x: C, o: Option<C>, n: u8) {{\n{}\n}}\n", declarations, row.statements));
        std::vector<std::string> codes;
        codes.reserve(errors.size());
        for (const Reported& reported : errors) {
            codes.push_back(reported.code);
        }
        const std::vector<std::string> expected =
            row.code.empty() ? std::vector<std::string>{}
                             : std::vector<std::string>{std::string{row.code}};
        EXPECT_EQ(codes, expected);
    }
}

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

[[nodiscard]] std::vector<Reported> one_in_main(std::string code, std::uint64_t line) {
    return {{.code = std::move(code), .module = "main", .line = line}};
}

[[nodiscard]] Typed checked_main(std::string text) {
    return type_check({{.path = "main", .text = std::move(text)}});
}

// The names of the cases that the patterns of the first module name, in PatternId order.
[[nodiscard]] std::vector<std::string> pattern_cases(const Typed& typed) {
    std::vector<std::string> all;
    for (const std::optional<nex::analysis::Target>& target :
         typed.analysis.modules.front().patterns) {
        if (!target) {
            continue;
        }
        EXPECT_EQ(target->kind, nex::analysis::TargetKind::enum_case);
        all.push_back(
            target->symbol
                ? std::string{nex::names::symbol(typed.checked.resolution, *target->symbol).name}
                : std::string{target->builtin_member});
    }
    return all;
}

// The types of the expressions of the first module that are written as `source`, spelled.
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

// "<source>: <type>" for every expression of the first module that records a view formed from it.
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

// The types of the pattern bindings of the first module, spelled, in PatternId order.
[[nodiscard]] std::vector<std::string> binding_types(const Typed& typed) {
    std::vector<std::string> all;
    for (const auto& [site, type] : typed.analysis.modules.front().bindings.entries()) {
        if (std::holds_alternative<nex::PatternId>(site)) {
            all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
        }
    }
    return all;
}

// The names name0, name1 and so on, separated by commas.
[[nodiscard]] std::string numbered(std::string_view name, std::size_t count) {
    std::string text;
    for (std::size_t at = 0; at < count; ++at) {
        std::format_to(std::back_inserter(text), "{}{}{}", at == 0 ? "" : ", ", name, at);
    }
    return text;
}

// The line of an expression of the first module.
[[nodiscard]] std::uint64_t line_of(const Typed& typed, std::uint32_t expr) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const nex::Span at = tree.span(tree.expr(nex::ExprId{.index = expr}).span);
    return typed.checked.map.locate(at.file, at.begin).value_or(nex::LineColumn{}).line;
}

// One arm for each of the cases c0, c1 and so on.
[[nodiscard]] std::string arms(std::size_t count) {
    std::string text;
    for (std::size_t at = 0; at < count; ++at) {
        std::format_to(std::back_inserter(text), "        .c{} => 1,\n", at);
    }
    return text;
}

// ----- The table of the brief -----

TEST(AnalysisMatch, AnUncoveredCaseIsNX0402) {
    expect_rows({
        {.statements = "_ = match x { .a => 1, .b => 2 }", .code = "NX0402"},
        {.statements = "_ = match o { .some(.a) => 1, .some(.b) => 2, .none => 0 }",
         .code = "NX0402"},
    });
}

TEST(AnalysisMatch, ACoveringMatchIsClean) {
    expect_rows({
        {.statements = "_ = match x { .a => 1, .b => 2, .c(v) => v }", .code = ""},
        {.statements = "_ = match x { C.a => 1, _ => 2 }", .code = ""},
        {.statements = "_ = match o { .some(.a) => 1, .some(y) => 2, .none => 0 }", .code = ""},
    });
}

TEST(AnalysisMatch, ACaseThatDoesNotExistIsNX0301) {
    expect_rows({{.statements = "_ = match x { .d => 1, _ => 2 }", .code = "NX0301"}});
}

TEST(AnalysisMatch, AWrongPatternOrArmIsNX0401) {
    expect_rows({
        {.statements = "_ = match x { .c => 1, _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match x { .a(v) => 1, _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match n { _ => 1 }", .code = "NX0401"},
        {.statements = "_ = match x { .a => 1, _ => true }", .code = "NX0401"},
        {.statements = "_ = match x { E.bad => 1, _ => 2 }", .code = "NX0401"},
    });
}

TEST(AnalysisMatch, TheReportsSitAtTheMatchAndAtTheArm) {
    EXPECT_EQ(type_errors(std::format("{}fn f(x: C) {{\n    _ = match x {{\n        .a => 1,\n"
                                      "        .b => 2,\n    }}\n}}\n",
                                      kDecls)),
              one_in_main("NX0402", 4));
    EXPECT_EQ(type_errors(std::format("{}fn f(x: C) {{\n    _ = match x {{\n        .a => 1,\n"
                                      "        .d => 2,\n        _ => 3,\n    }}\n}}\n",
                                      kDecls)),
              one_in_main("NX0301", 6));
}

// ----- What the patterns record -----

TEST(AnalysisMatch, CasePatternsRecordTheirCase) {
    const Typed typed = checked_main(std::format(
        "{}fn f(o: Option<C>) {{\n    _ = match o {{ .some(.c(v)) => v, _ => 0 }}\n}}\n", kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    // In PatternId order: the parser makes a payload pattern before the pattern that holds it.
    EXPECT_EQ(pattern_cases(typed), (std::vector<std::string>{"c", "some"}));
    EXPECT_EQ(binding_types(typed), std::vector<std::string>{"u8"});
    EXPECT_EQ(types_of(typed, "v"), std::vector<std::string>{"u8"});
}

TEST(AnalysisMatch, BindingsTakeTheTypeOfTheirPosition) {
    const Typed typed =
        checked_main(std::format("{}fn f(o: Option<Result<u16, E>>) {{\n    _ = match o {{\n"
                                 "        .some(.ok(v)) => v,\n        .some(other) => 0,\n"
                                 "        all => 1,\n    }}\n}}\n",
                                 kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(binding_types(typed),
              (std::vector<std::string>{"u16", "Result<u16, E>", "Option<Result<u16, E>>"}));
}

// A member of a binding is looked up with the type of the binding, wherever the match stands.
TEST(AnalysisMatch, AMemberOfABindingIsResolved) {
    constexpr std::string_view kDeclarations{"struct P { n: u8\n    fn twice() -> u8 { return 2 }\n"
                                             "    fn maybe() -> Option<u8> { return .none }\n"
                                             "}\n"
                                             "enum C { one(P), none }\n"};
    constexpr std::string_view kNested{
        "_ = match x { .one(p) => match p.maybe() { .some(v) => v, _ => p.n }, "
        ".none => 0 } + n"};
    constexpr std::array<std::string_view, 5> kStatements{
        "_ = match x { .one(p) => p.n, .none => 0 }",
        "let y = match x { .one(p) => p.twice(), .none => 0 }\n    let z: u8 = y",
        "_ = n == match x { .one(p) => p.twice(), .none => 0 }",
        "_ = match x { .one(p) => p.twice(), .none => 0 } + n",
        kNested,
    };
    for (const std::string_view statements : kStatements) {
        SCOPED_TRACE(statements);
        EXPECT_EQ(type_errors(std::format("{}fn f(x: C, n: u8) {{\n    {}\n}}\n", kDeclarations,
                                          statements)),
                  std::vector<Reported>{});
    }
    EXPECT_EQ(type_errors(std::format("{}fn f(x: C) {{\n    _ = match x {{ .one(p) => p.zzz(), "
                                      "_ => 0 }}\n}}\n",
                                      kDeclarations)),
              one_in_main("NX0301", 7));
}

// ----- Arms -----

TEST(AnalysisMatch, ArmsTakeTheExpectedType) {
    const Typed typed = checked_main(std::format(
        "{}fn f(x: C) {{\n    let r: u8 = match x {{ .a => 1, _ => 2 }}\n}}\n", kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, "1"), std::vector<std::string>{"u8"});
    EXPECT_EQ(types_of(typed, "2"), std::vector<std::string>{"u8"});
    EXPECT_EQ(types_of(typed, "match x { .a => 1, _ => 2 }"), std::vector<std::string>{"u8"});
}

// The arm that has a type of its own is typed first, whatever its place.
TEST(AnalysisMatch, ArmsOfOneTypeInEitherOrder) {
    expect_rows({
        {.statements = "let r: u8 = match x { .a => 1, _ => n }", .code = ""},
        {.statements = "let r = match x { .a => 1, _ => n }\n    let s: u8 = r", .code = ""},
        {.statements = "let r = match x { .a => .a, _ => x }", .code = ""},
        {.statements = "_ = n == match x { .a => 1, _ => 2 }", .code = ""},
        {.statements = "_ = match x { .a => 1, .b => 2, _ => 3 }", .code = ""},
        {.statements = "let r = match x { .a => 1, _ => 2 }", .code = "NX0405"},
        {.statements = "let r = match x { .a => .a, _ => .b }", .code = "NX0405"},
        {.statements = "let r = match x { .a => [1], _ => [2] }", .code = "NX0405"},
        {.statements = "_ = match x { .a => [1], _ => [2] }", .code = ""},
        {.statements = "_ = match x { .a => [1], _ => match o { _ => [2] } }", .code = ""},
        {.statements = "_ = match x { .a => match o { _ => [1] }, _ => match o { _ => [2] } }",
         .code = ""},
        {.statements = "_ = [match x { _ => [1] }, match x { _ => [2] }]", .code = ""},
        {.statements = "_ = match x { .a => 1, _ => 2.5 }", .code = "NX0401"},
    });
}

TEST(AnalysisMatch, ABlockArmIsVoid) {
    expect_rows({
        {.statements = "match x { .a => { print(1) }, _ => print(2) }", .code = ""},
        {.statements = "match x { .a => { return }, _ => { } }", .code = ""},
        {.statements = "match x { .a => 1, _ => { } }", .code = "NX0401"},
        {.statements = "match x { .a => { }, _ => n }", .code = "NX0401"},
        {.statements = "let r: u8 = match x { .a => { }, _ => 1 }", .code = "NX0401"},
        {.statements = "match x { .a => { let y: u8 = true }, _ => { } }", .code = "NX0401"},
    });
}

TEST(AnalysisMatch, EveryPartOfAnArmHasItsType) {
    const Typed typed =
        checked_main(std::format("{}fn f(x: C) {{\n    match x {{\n"
                                 "        .c(v) => {{ let w = v + 1 }},\n        _ => print(2),\n"
                                 "    }}\n}}\n",
                                 kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, "x"), std::vector<std::string>{"C"});
    EXPECT_EQ(types_of(typed, "v + 1"), std::vector<std::string>{"u8"});
    EXPECT_EQ(types_of(typed, "1"), std::vector<std::string>{"u8"});
    EXPECT_EQ(types_of(typed, "{ let w = v + 1 }"), std::vector<std::string>{"void"});
    EXPECT_EQ(types_of(typed, "print(2)"), std::vector<std::string>{"void"});
    EXPECT_EQ(types_of(typed, "2"), std::vector<std::string>{"i64"});
}

// ----- The scrutinee -----

TEST(AnalysisMatch, TheScrutineeIsAnEnumAnOptionOrAResult) {
    expect_rows({
        {.statements = "_ = match 1 { _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match \"a\" { s => 2 }", .code = "NX0401"},
        {.statements = "_ = match n { .a => 1, _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match .a { _ => 2 }", .code = "NX0405"},
        {.statements = "_ = match Option.some(n) { .some(v) => v, .none => 0 }", .code = ""},
        {.statements = "_ = match Option.some(n) { .some(v) => v }", .code = "NX0402"},
        {.statements = "match x { }", .code = "NX0402"},
    });
}

TEST(AnalysisMatch, AnErrorTypeOfTheLibraryIsAnEnumWithNoCaseNamed) {
    EXPECT_EQ(type_errors("fn f(e: AllocError) {\n    _ = match e { _ => 1 }\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn f(e: AllocError) {\n    _ = match e { other => 1 }\n}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("fn f(e: AllocError) {\n    _ = match e { .oops => 1, _ => 2 }\n}\n"),
              one_in_main("NX0301", 2));
    EXPECT_EQ(type_errors("fn f(e: AllocError) {\n    match e { }\n}\n"), one_in_main("NX0402", 2));
}

// ----- Cases by path -----

TEST(AnalysisMatch, APathNamesACaseOfTheScrutinee) {
    expect_rows({
        {.statements = "_ = match o { Option.some(C.a) => 1, Option.none => 2, _ => 3 }",
         .code = ""},
        {.statements = "_ = match o { Option.some(v) => 1, Option.none => 2 }", .code = ""},
        {.statements = "_ = match o { Result.ok(v) => 1, _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match o { C.a => 1, _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match x { Option.other => 1, _ => 2 }", .code = "NX0301"},
        {.statements = "_ = match x { u8.max => 1, _ => 2 }", .code = "NX0301"},
        {.statements = "_ = match x { .c(.a) => 1, _ => 2 }", .code = "NX0401"},
        {.statements = "_ = match x { .c(.a(.b)) => 1, _ => 2 }", .code = "NX0401"},
    });
}

TEST(AnalysisMatch, AnAliasGivesTheTypeArgumentsOfItsCase) {
    constexpr std::string_view kDeclarations{"enum C { a, b, c(u8) }\n"
                                             "type Small = Option<u8>\n"
                                             "type Cases = Option<C>\n"
                                             "type Again = C\n"};
    expect_rows(
        {
            {.statements = "_ = match o { Cases.some(v) => 1, Cases.none => 2 }", .code = ""},
            {.statements = "_ = match o { Small.some(v) => 1, _ => 2 }", .code = "NX0401"},
            {.statements = "_ = match x { Again.a => 1, _ => 2 }", .code = ""},
        },
        kDeclarations);
}

// ----- Exhaustiveness -----

TEST(AnalysisMatch, ANestedCaseCoversOnlyThatCase) {
    constexpr std::string_view kDeclarations{"enum C { a, b, c(u8) }\n"
                                             "enum D { short_input, bad }\n"
                                             "enum P { pair(C, C), one }\n"};
    expect_rows(
        {
            {.statements = "let r: Option<Result<u8, D>> = .none\n"
                           "_ = match r { .some(.ok(v)) => v, .none => 0 }",
             .code = "NX0402"},
            {.statements = "let r: Option<Result<u8, D>> = .none\n"
                           "_ = match r { .some(.ok(v)) => v, .some(.err(_)) => 1, .none => 0 }",
             .code = ""},
            {.statements = "let p: P = .one\n_ = match p { .pair(.a, _) => 1, "
                           ".pair(_, .a) => 2, .pair(.b, .b) => 3, .pair(.c(v), .b) => v, "
                           ".one => 0 }",
             .code = "NX0402"},
            {.statements = "let p: P = .one\n_ = match p { .pair(.a, _) => 1, "
                           ".pair(_, .a) => 2, .pair(.b, .b) => 3, .pair(.c(v), .b) => v, "
                           ".pair(_, .c(_)) => 4, .one => 0 }",
             .code = ""},
            {.statements = "let r: Result<void, D> = .ok()\n"
                           "_ = match r { .ok() => 0, .err(e) => 1 }",
             .code = ""},
            {.statements = "let r: Result<void, D> = .ok()\n_ = match r { .ok => 0, .err(_) => 1 }",
             .code = ""},
            {.statements = "let r: Result<void, D> = .ok()\n_ = match r { .err(_) => 1 }",
             .code = "NX0402"},
            {.statements = "let r: Result<void, D> = .ok()\n_ = match r { .ok(v) => 1, _ => 2 }",
             .code = "NX0401"},
        },
        kDeclarations);
}

TEST(AnalysisMatch, AnUnreachableArmIsAccepted) {
    expect_rows({
        {.statements = "_ = match x { .a => 1, .a => 2, .b => 3, .c(_) => 4 }", .code = ""},
        {.statements = "_ = match x { _ => 1, .a => 2 }", .code = ""},
    });
}

// ----- Arms that no value reaches -----

constexpr std::string_view kReached{"enum M { a, b }\n"
                                    "enum N { w(M), z }\n"
                                    "fn g() -> u8 throws(M) { return 0 }\n"};

// The diagnostics of one function after the declarations, each at a line of `function` from 0.
void expect_function(std::string_view function, const std::vector<std::string>& codes) {
    SCOPED_TRACE(function);
    std::vector<std::string> found;
    for (const Reported& each : type_errors(std::format("{}{}\n", kReached, function))) {
        found.push_back(each.code);
    }
    EXPECT_EQ(found, codes);
}

// An arm that the arms before it leave no value is on no path to the closing `}`.
TEST(AnalysisMatch, AnArmThatNoValueReachesCompletesNoPath) {
    for (const std::string_view arms : {
             "_ => { return 1 }, .a => {}",
             "other => { return 1 }, .a => {}",
             ".a => { return 1 }, .a => {}, .b => { return 2 }",
             ".a => { return 1 }, .b => { return 2 }, _ => {}",
             ".b => { return 1 }, .a => { return 2 }, other => {}, .a => {}",
         }) {
        expect_function(std::format("fn f(m: M) -> u8 {{ match m {{ {} }} }}", arms), {});
    }
    for (const std::string_view arms : {
             // A case, a payload case by case, and a nested case that a wildcard covered.
             ".w(_) => { return 1 }, .z => { return 2 }, .w(.a) => {}",
             ".w(.a) => { return 1 }, .w(.b) => { return 2 }, .w(n) => {}, .z => { return 3 }",
             ".w(.a) => { return 1 }, .w(_) => { return 2 }, .w(.b) => {}, .z => { return 3 }",
             ".w(.a) => { return 1 }, .w(.a) => {}, .w(.b) => { return 2 }, .z => { return 3 }",
             ".w(.a) => { return 1 }, .z => { return 2 }, _ => { return 3 }, .w(.b) => {}",
         }) {
        expect_function(std::format("fn f(n: N) -> u8 {{ match n {{ {} }} }}", arms), {});
    }
    // An arm that a value reaches counts, also after others of its case.
    expect_function("fn f(m: M) -> u8 { match m { .a => { return 1 }, _ => {} } }", {"NX0504"});
    expect_function("fn f(n: N) -> u8 { match n { .w(.a) => { return 1 }, .w(_) => {}, "
                    ".z => { return 2 } } }",
                    {"NX0504"});
    expect_function("fn f(n: N) -> u8 { match n { .w(.a) => { return 1 }, .z => { return 2 }, "
                    "_ => {} } }",
                    {"NX0504"});
    // A match that is an arm, a value and in parentheses.
    expect_function("fn f(m: M) -> u8 { match m { _ => match m { _ => { return 1 }, "
                    ".a => {} }, .b => {} } }",
                    {});
    expect_function("fn f(m: M) -> u8 { _ = (match m { _ => { return 1 }, .a => {} }) }", {});
}

// Where the match is not judged, every arm is one that may be taken.
TEST(AnalysisMatch, AnArmOfAMatchThatIsNotJudgedCounts) {
    expect_function("fn f<T>(t: T) -> u8 { match t { _ => { return 1 }, .a => {} } }",
                    {"NX0401", "NX0504"});
    expect_function("fn f(m: M) -> u8 { match m { .nope => { return 1 }, _ => { return 2 }, "
                    ".a => {} } }",
                    {"NX0301", "NX0504"});
}

// A `catch` block returns or throws where every arm that may be taken does.
TEST(AnalysisMatch, ACatchBlockNeedsNoArmThatNoValueReaches) {
    expect_function("fn f(m: M) -> u8 {\n"
                    "    let v = g() catch { match m { _ => { return 1 }, .a => {} } }\n"
                    "    return v\n"
                    "}",
                    {});
}

// An arm that no value reaches is on no path of a result, and is checked for itself.
TEST(AnalysisMatch, AnArmThatNoValueReachesDropsNoResult) {
    constexpr std::string_view kTake{"fn f(m: M, take r: Result<u8, M>) {{ {} }}"};
    const auto with = [kTake](std::string_view body) {
        return std::vformat(kTake, std::make_format_args(body));
    };
    for (const std::string_view body : {
             "match m { _ => { _ = r }, .a => {} }",
             "match m { .a => { _ = r }, .b => { _ = r }, _ => {} }",
             "match m { _ => { _ = r }, .a => { return } }",
             "match m { _ => { _ = r }, .a => { let x: u8 = 1\n return } }",
             "match m { _ => { _ = r }, .a => { r = g() } }",
             "var s = g()\n match m { _ => {}, .a => { s = g() } }\n _ = s\n _ = r",
             "match m { _ => { _ = r }, .a => match m { .a => {}, _ => { return } } }",
             "_ = r\n let s = g()\n match m { _ => { _ = s }, .a => { return } }",
         }) {
        expect_function(with(body), {});
    }
    // What the arm that is taken leaves unhandled stays so, whatever a dead one does with it.
    expect_function(with("match m { _ => {}, .a => { _ = r } }"), {"NX0501"});
    expect_function(with("match m { .a => { _ = r }, _ => {}, .b => { _ = r } }"), {"NX0501"});
    // The dead arm after a return in it, a leave of the body after it, and two dead arms.
    expect_function(with("match m { _ => {}, .a => { return }, .b => { return } }"), {"NX0501"});
    // What a dead arm binds or says is checked as ever.
    expect_function(with("_ = r\n match m { _ => {}, .a => { let s = g() } }"), {"NX0501"});
    expect_function(with("_ = r\n match m { _ => {}, .a => { let s = g()\n return } }"),
                    {"NX0501"});
    expect_function(with("_ = r\n match m { _ => {}, .a => { g() } }"), {"NX0501"});
    expect_function(with("_ = r\n match m { _ => {}, .a => { let x: u8 = true } }"), {"NX0401"});
    // A result that the dead arm moves out of the outer binding is bound there, and unhandled.
    expect_function(with("match m { _ => { _ = r }, .a => { let s = r } }"), {"NX0501"});
    expect_function(with("match m { _ => { _ = r }, .a => { let s = r\n _ = s } }"), {});
}

TEST(AnalysisMatch, ManyArmsAreJudgedInLinearTime) {
    constexpr std::size_t kArms = 100'000;
    std::string repeated;
    for (std::size_t at = 0; at < kArms; ++at) {
        repeated += "        .a => {},\n";
    }
    expect_function(
        std::format("fn f(m: M) -> u8 {{\n    match m {{\n        _ => {{ return 1 }},\n"
                    "{}    }}\n}}",
                    repeated),
        {});
    // Each case named once, and a catch-all that none of them leaves a value.
    constexpr std::size_t kCases = 50'000;
    std::string named;
    for (std::size_t at = 0; at < kCases; ++at) {
        std::format_to(std::back_inserter(named), "        .c{} => {{ return }},\n", at);
    }
    EXPECT_EQ(
        type_errors(std::format("enum B {{ {} }}\nfn f(x: B, take r: Result<u8, B>) {{\n    _ = r\n"
                                "    match x {{\n{}        _ => {{ let s: u8 = 1 }}\n    }}\n}}\n",
                                numbered("c", kCases), named)),
        std::vector<Reported>{});
}

// ----- Generic types -----

// A type parameter has no cases, whatever its constraints: NX0401.
TEST(AnalysisMatch, WhatDependsOnATypeParameterIsChecked) {
    const Typed typed = checked_main("fn f<T>(x: Option<T>, y: T) {\n"
                                     "    match x { .some(v) => { }, .none => { } }\n"
                                     "    match x { .some(.a) => { }, .none => { } }\n"
                                     "    match y { _ => { } }\n"
                                     "}\n");
    EXPECT_EQ(reported(typed),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 3},
                                     {.code = "NX0401", .module = "main", .line = 4}}));
}

TEST(AnalysisMatch, AGenericEnumIsCheckedForItsCases) {
    constexpr std::string_view kDeclarations{"enum Box<T> { full(T), empty }\n"};
    const Typed typed = checked_main(
        std::format("{}fn f(b: Box<u8>) {{\n    _ = match b {{ .full(v) => 1, .empty => 0 }}\n}}\n",
                    kDeclarations));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(binding_types(typed), std::vector<std::string>{"u8"});
    EXPECT_EQ(
        type_errors(std::format("{}fn f(b: Box<u8>) {{\n    _ = match b {{ .full(v) => 1 }}\n}}\n",
                                kDeclarations)),
        one_in_main("NX0402", 3));
}

// ----- Views -----

constexpr std::string_view kViews{"enum C { a, b, c(u8) }\n"
                                  "fn take_view(v: View<u8>) {}\n"
                                  "fn edit_view(edit v: ViewMut<u8>) {}\n"
                                  "fn first<T>(v: View<T>) -> Option<T> { return .none }\n"
                                  "fn same<T>(x: T, y: T) {}\n"
                                  "fn fill<T>(edit v: ViewMut<T>) {}\n"};

[[nodiscard]] Typed viewed(std::string_view statements) {
    return checked_main(
        std::format("{}fn f(x: C, p: [u8; 1], q: [u8; 2]) {{\n{}\n}}\n", kViews, statements));
}

TEST(AnalysisMatch, AnArmFormsTheViewOfItsSite) {
    for (const std::string_view statements :
         {"let v: View<u8> = match x { .a => p, _ => q }", "take_view(match x { .a => p, _ => q })",
          "take_view((match x { .a => (p), _ => q }))", "first(match x { .a => p, _ => q })",
          "let v: View<u8> = match x { .a => match x { .b => p, _ => q }, _ => q }"}) {
        SCOPED_TRACE(statements);
        const Typed typed = viewed(statements);
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
        const std::vector<std::string> all = converted(typed);
        EXPECT_EQ(all.size(), statements.contains(".b => p") ? 3U : 2U);
        EXPECT_TRUE(std::ranges::all_of(
            all, [](const std::string& each) { return each.ends_with(": View<u8>"); }));
    }
}

TEST(AnalysisMatch, AReturnedArmFormsAView) {
    const Typed typed = checked_main("fn f(x: Option<u8>, p: View<u8>) -> View<u8> {\n"
                                     "    let q: [u8; 2] = [1, 2]\n"
                                     "    return match x { .some(v) => q, .none => p }\n"
                                     "}\n");
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(converted(typed), std::vector<std::string>{"q: View<u8>"});
}

TEST(AnalysisMatch, AnArmOfNoSiteFormsNoView) {
    EXPECT_EQ(viewed("var a = p\nvar b = q\nedit_view(match x { .a => a, _ => b })")
                  .analysis.diagnostics.size(),
              0U);
    for (const std::string_view statements :
         {"let o: Option<View<u8>> = .some(match x { .a => p, _ => p })",
          "let v = match x { .a => p, _ => q }", "same(p, match x { .a => p, _ => q })"}) {
        SCOPED_TRACE(statements);
        const Typed typed = viewed(statements);
        ASSERT_FALSE(typed.analysis.diagnostics.empty());
        EXPECT_EQ(reported(typed).front().code, "NX0401");
        EXPECT_EQ(converted(typed), std::vector<std::string>{});
    }
}

// A generic view parameter has nothing to ask of the match: each arm still forms the view.
TEST(AnalysisMatch, AnArmOfAGenericViewParameterFormsItsView) {
    struct Case {
        std::string_view statements;
        std::vector<std::string> converted;
    };

    const std::vector<Case> cases{
        {.statements = "var a = p\nvar b = q\nfill(match x { .a => a, _ => b })",
         .converted = {"a: ViewMut<u8>", "b: ViewMut<u8>"}},
        // The first p is the initializer of v, and the second the arm.
        {.statements = "let v: View<u8> = p\nfirst(match x { .a => p, _ => v })",
         .converted = {"p: View<u8>", "p: View<u8>"}},
        {.statements = "let v: View<u8> = p\nfirst(match x { .a => v, _ => p })",
         .converted = {"p: View<u8>", "p: View<u8>"}},
    };
    for (const Case& each : cases) {
        SCOPED_TRACE(each.statements);
        const Typed typed = viewed(each.statements);
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
        EXPECT_EQ(converted(typed), each.converted);
    }
    EXPECT_EQ(viewed("first(match x { .a => [1], _ => [2, 3] })").analysis.diagnostics.size(), 0U);
    EXPECT_EQ(viewed("take_view(match x { .a => [1], _ => [2, 3] })").analysis.diagnostics.size(),
              0U);
}

// The view of a generic view parameter is what every arm is asked for, so only the arm that cannot
// be it is reported, as where the parameter is not generic.
TEST(AnalysisMatch, OnlyTheArmThatCannotBeTheViewIsReported) {
    for (const std::string_view statements :
         {"var a = p\nlet m: ViewMut<u8> = a\nfirst(match x { .a => m, _ => p })",
          "var a = p\nlet m: ViewMut<u8> = a\ntake_view(match x { .a => m, _ => p })",
          "first(match x { .a => \"s\", _ => p })", "take_view(match x { .a => \"s\", _ => p })"}) {
        SCOPED_TRACE(statements);
        // At the last statement, which follows kViews and the header of f.
        const auto line = static_cast<std::uint32_t>(std::ranges::count(kViews, '\n') + 2 +
                                                     std::ranges::count(statements, '\n'));
        EXPECT_EQ(reported(viewed(statements)), one_in_main("NX0401", line));
    }
}

// ----- The limit -----

TEST(AnalysisMatch, AHugeMatchHitsTheLimit) {
    const std::string text = std::format("enum B {{ {} }}\nfn f(x: B) {{\n    _ = match x {{\n"
                                         "{}    }}\n}}\n",
                                         numbered("c", 20), arms(20));
    nex::analysis::Options options;
    options.match_work_limit = 10;
    EXPECT_EQ(reported(type_check({{.path = "main", .text = text}}, options)),
              one_in_main("NX0408", 3));
    options.match_work_limit = 20;
    EXPECT_EQ(reported(type_check({{.path = "main", .text = text}}, options)),
              std::vector<Reported>{});
}

TEST(AnalysisMatch, AWideMatchIsLinear) {
    constexpr std::size_t kCases = 10'000;
    EXPECT_EQ(type_errors(std::format("enum B {{ {} }}\nfn f(x: B) {{\n    _ = match x {{\n"
                                      "{}    }}\n}}\n",
                                      numbered("c", kCases), arms(kCases))),
              std::vector<Reported>{});
}

// A match on p(A, B), where A and B have the cases a0 and on and b0 and on, with these arms.
[[nodiscard]] std::string pairs_match(std::size_t cases, const std::string& match_arms) {
    return std::format("enum A {{ {} }}\nenum B {{ {} }}\nenum P {{ p(A, B) }}\n"
                       "fn f(x: P) {{\n    _ = match x {{\n{}    }}\n}}\n",
                       numbered("a", cases), numbered("b", cases), match_arms);
}

// An arm .p(.a<at>, second) for each at, or .p(first, .b<at>).
[[nodiscard]] std::string arms_of_a(std::size_t cases, std::string_view second) {
    std::string text;
    for (std::size_t at = 0; at < cases; ++at) {
        std::format_to(std::back_inserter(text), "        .p(.a{}, {}) => 1,\n", at, second);
    }
    return text;
}

[[nodiscard]] std::string arms_of_b(std::size_t first_case, std::size_t cases) {
    std::string text;
    for (std::size_t at = first_case; at < cases; ++at) {
        std::format_to(std::back_inserter(text), "        .p(_, .b{}) => 1,\n", at);
    }
    return text;
}

// A matrix that a row covers already takes no more rows, and they cost no work: the wildcard arms
// would else be 400 rows in each of 400 matrices, over the limit. In either order of the arms.
TEST(AnalysisMatch, ACoveredMatrixCostsNoMoreWork) {
    constexpr std::size_t kCases = 400;
    const std::string named = arms_of_a(kCases, "_");
    const std::string wild = arms_of_b(0, kCases);
    EXPECT_EQ(type_errors(pairs_match(kCases, named + wild)), std::vector<Reported>{});
    EXPECT_EQ(type_errors(pairs_match(kCases, wild + named)), std::vector<Reported>{});
}

// Where no arm covers a case of A alone, each wildcard is placed with every case: past the limit
// that a match has when no option lowers it.
TEST(AnalysisMatch, AMatchWhoseWildcardsReachEveryCaseIsOverTheDefaultLimit) {
    constexpr std::size_t kCases = 400;
    EXPECT_EQ(type_errors(pairs_match(kCases, arms_of_a(kCases, ".b0") + arms_of_b(1, kCases))),
              one_in_main("NX0408", 5));
}

// A wildcard that stands for many payload values, or many cases, is not expanded value by value.
TEST(AnalysisMatch, AWildcardCoversAWidePayloadAtOnce) {
    constexpr std::size_t kValues = 200'000;
    std::string types{"u8"};
    std::string wildcards{"_"};
    for (std::size_t at = 1; at < kValues; ++at) {
        types += ", u8";
        wildcards += ", _";
    }
    EXPECT_EQ(type_errors(std::format("enum B {{ full({}), empty }}\nfn f(x: B) {{\n"
                                      "    _ = match x {{ .full({}) => 1, .empty => 0 }}\n}}\n",
                                      types, wildcards)),
              std::vector<Reported>{});
}

TEST(AnalysisMatch, TheUnreachedArmsAreInTheAnalysis) {
    const Typed typed = checked_main("enum E { a, b }\n"
                                     "fn f(e: E) -> u8 {\n"
                                     "    return match e {\n"
                                     "        _ => 1,\n"
                                     "        .a => 2,\n"
                                     "    }\n"
                                     "}\n");
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    ASSERT_EQ(typed.analysis.unreached_arms.size(), 1U);
    const auto [module, body] = *typed.analysis.unreached_arms.begin();
    EXPECT_EQ(module, 0U);
    // The body of `.a => 2` is the literal 2, on line 5.
    EXPECT_EQ(line_of(typed, body), 5U);
}

// ----- Arms that leave (ADR 0039) -----

constexpr std::string_view kLeaving{"enum C { a, b, c(u8) }\n"
                                    "enum E { bad }\n"
                                    "fn id<T>(take v: T) -> T => id(take v)\n"
                                    "fn g() -> u8 throws(E) { return 0 }\n"
                                    "fn pick<T>(take a: T, take b: T) -> T => pick(take a, take b)\n"
                                    "fn opt<T>(take a: Option<T>, take b: T) -> T => opt(take a, take b)\n"
                                    "fn two<T>(take a: Option<T>, take b: Option<T>) -> u8 => 0\n"};

TEST(AnalysisMatch, AnArmThatLeavesAddsNoType) {
    expect_rows(
        {
            {.statements = "let r: u8 = match x { .a => { return }, _ => 1 }\n_ = r", .code = ""},
            {.statements = "let r = match x { .a => { return }, _ => n }\nlet s: u8 = r",
             .code = ""},
            {.statements = "let r = match x { .a => n, _ => { return } }\nlet s: u8 = r",
             .code = ""},
            {.statements = "let r = match x { .a => { return }, _ => 1 }", .code = "NX0405"},
            {.statements = "let r = match x { .a => { if n == 0 { return } else { return } }, "
                           "_ => n }\nlet s: u8 = r",
             .code = ""},
            {.statements = "let r = match x { .a => { match x { _ => { return }, .a => {} } }, "
                           "_ => n }\nlet s: u8 = r",
             .code = ""},
            {.statements = "let r: u8 = id(match x { .a => { return }, _ => n })\n_ = r",
             .code = ""},
            {.statements = "let r = id(match x { .a => { return }, _ => n })\nlet s: u8 = r",
             .code = ""},
            {.statements = "let r = id(match x { .a => { return }, _ => 1 })", .code = "NX0405"},
            {.statements = "let r: i32 = id(match x { .a => { return }, _ => 1 })\n_ = r",
             .code = ""},
            {.statements = "let r = 1", .code = "NX0405"},
            {.statements = "_ = opt(match x { .a => { return }, _ => .none }, n)", .code = ""},
            {.statements = "_ = two(match x { .a => { return }, _ => .none }, .some(n))",
             .code = ""},
            {.statements = "let r: u8 = g() catch { return }\n_ = r", .code = ""},
            {.statements = "_ = match x { .a => { return }, _ => { return } }", .code = ""},
            {.statements = "_ = id(match x { .a => { return }, _ => { return } })", .code = ""},
        },
        kLeaving);
    EXPECT_EQ(type_errors(std::format("{}fn f(x: C) -> u8 throws(E) {{\n"
                                      "    let r: u8 = match x {{ .a => {{ throw E.bad }}, "
                                      "_ => 1 }}\n    return r\n}}\n",
                                      kLeaving)),
              std::vector<Reported>{});
}

TEST(AnalysisMatch, AMatchWhoseArmsAllLeaveTakesTheExpectedType) {
    expect_rows(
        {
            {.statements = "let r: u8 = match x { .a => { return }, _ => { return } }\n_ = r",
             .code = ""},
        },
        kLeaving);
    EXPECT_EQ(type_errors(std::format("{}fn f(x: C) -> u8 {{\n"
                                      "    return match x {{ .a => {{ return 1 }}, "
                                      "_ => {{ return 2 }} }}\n}}\n",
                                      kLeaving)),
              std::vector<Reported>{});
}

TEST(AnalysisMatch, AnArmThatIsAMatchWhoseArmsAllLeaveAddsNoType) {
    expect_rows(
        {
            {.statements = "let r = match x { .a => match x { _ => { return } }, _ => n }\n"
                           "let s: u8 = r",
             .code = ""},
            {.statements = "let r = match x { _ => n, .a => (match x { .a => { return }, "
                           "_ => match x { _ => { return } } }) }\nlet s: u8 = r",
             .code = ""},
            {.statements = "let r: u8 = match x { .a => match x { _ => { return } }, _ => 1 }\n"
                           "_ = r",
             .code = ""},
            {.statements = "let r = id(match x { .a => match x { _ => { return } }, _ => n })\n"
                           "let s: u8 = r",
             .code = ""},
            {.statements = "_ = match x { .a => match x { .a => {}, _ => { return } }, _ => n }",
             .code = "NX0401"},
        },
        kLeaving);
}

TEST(AnalysisMatch, ABlockThatMayCompleteStillHasNoValue) {
    expect_rows(
        {
            {.statements = "_ = match x { .a => { if n == 0 { return } }, _ => n }",
             .code = "NX0401"},
            {.statements = "_ = match x { .a => { }, _ => n }", .code = "NX0401"},
            {.statements = "let r: u8 = match x { .a => { }, .b => { return }, _ => 1 }\n_ = r",
             .code = "NX0401"},
            {.statements = "_ = id(match x { .a => { }, _ => n })", .code = "NX0401"},
        },
        kLeaving);
}

TEST(AnalysisMatch, TwoErrorsOfOneMatchKeepTheirOrder) {
    EXPECT_EQ(
        type_errors(std::format("{}fn f(x: C) {{\n"
                                "    let r: u8 = match x {{\n"
                                "        .a => true,\n"
                                "        .b => 1,\n"
                                "        .c(_) => {{ let y: u8 = true\n            return }},\n"
                                "    }}\n}}\n",
                                kLeaving)),
        (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 10},
                               {.code = "NX0401", .module = "main", .line = 12}}));
}

TEST(AnalysisMatch, ALeavingArmLetsAViewBeReturned) {
    for (const std::string_view function : {
             "fn f(v: View<u8>, x: C) -> View<u8> {\n"
             "    return match x { .a => { return v }, _ => v }\n}",
             "fn f(v: str, x: C) -> str {\n"
             "    let s = match x { .a => { return v }, _ => v }\n    return s\n}",
             "fn head(v: View<u8>) -> View<u8> => v\n"
             "fn f(x: C) {\n    _ = head(match x { .a => { return }, _ => [1, 2] })\n}",
         }) {
        SCOPED_TRACE(function);
        EXPECT_EQ(type_errors(std::format("{}{}\n", kLeaving, function)), std::vector<Reported>{});
    }
}

// ----- What NX0402 names -----

[[nodiscard]] std::vector<std::string> messages_of(std::string_view program) {
    const Typed typed = checked_main(std::string{program});
    std::vector<std::string> found;
    found.reserve(typed.analysis.diagnostics.size());
    for (const nex::Diagnostic& diagnostic : typed.analysis.diagnostics) {
        found.push_back(diagnostic.message);
    }
    return found;
}

TEST(AnalysisMatch, NX0402NamesAMissingPattern) {
    constexpr std::string_view kMissing{"enum C { a, b, c(u8) }\n"
                                        "enum P { pair(C, C), one }\n"
                                        "enum Z { }\n"};

    struct Missing {
        std::string_view type;
        std::string_view arms;
        std::string_view witness;
    };

    for (const Missing& row : {
             Missing{.type = "C", .arms = ".a => {}, .b => {}", .witness = ".c(_)"},
             Missing{.type = "Option<C>",
                     .arms = ".some(.a) => {}, .some(.b) => {}, .none => {}",
                     .witness = ".some(.c(_))"},
             Missing{.type = "Option<Result<u8, C>>",
                     .arms = ".some(.ok(_)) => {}, .none => {}",
                     .witness = ".some(.err(_))"},
             Missing{.type = "P",
                     .arms = ".pair(.a, _) => {}, .pair(.b, _) => {}, .pair(_, .a) => {}, "
                             ".pair(_, .b) => {}, .one => {}",
                     .witness = ".pair(.c(_), .c(_))"},
             Missing{.type = "P", .arms = ".pair(_, _) => {}", .witness = ".one"},
             Missing{.type = "C", .arms = "", .witness = ".a"},
             Missing{.type = "Option<u8>", .arms = "", .witness = ".some(_)"},
             Missing{.type = "AllocError", .arms = "", .witness = "_"},
         }) {
        SCOPED_TRACE(row.witness);
        EXPECT_EQ(messages_of(std::format("{}fn f(v: {}) {{ match v {{ {} }} }}\n", kMissing,
                                          row.type, row.arms)),
                  std::vector<std::string>{std::format("the `match` on `{}` does not cover `{}`",
                                                       row.type, row.witness)});
    }
    EXPECT_EQ(messages_of("fn f(n: u8) { match n { _ => {} } }\n"),
              std::vector<std::string>{"`match` takes an enum, `Option` or `Result`, not `u8`"});
    EXPECT_EQ(messages_of("fn f(n: bool) { match n { } }\n"),
              std::vector<std::string>{"`match` takes an enum, `Option` or `Result`, not `bool`"});
}

// A very wide payload is cut off, and the text stays short.
TEST(AnalysisMatch, TheMissingPatternOfAWidePayloadIsCutShort) {
    std::string types = "u8";
    for (int at = 1; at < 10'000; ++at) {
        types += ", u8";
    }
    const std::vector<std::string> messages = messages_of(std::format(
        "enum W {{ wide({}), other }}\nfn f(v: W) {{ match v {{ .other => {{}} }} }}\n", types));
    ASSERT_EQ(messages.size(), 1U);
    EXPECT_TRUE(messages.front().starts_with("the `match` on `W` does not cover `.wide(_, _, "))
        << messages.front();
    EXPECT_TRUE(messages.front().ends_with("...`")) << messages.front();
    EXPECT_LT(messages.front().size(), 200U);
}

// A bare name as a whole arm of `match take` or `match edit` is NX0409 (ADR 0056, question 4).
// Under a plain match it is a binding still.
TEST(AnalysisMatch, ABareNameAsAWholeArmOfAMatchWithAModeIsNX0409) {
    expect_rows({
        {.statements = "match take x { whole => {} }", .code = "NX0409"},
        {.statements = "match take x { .a => {}, whole => {} }", .code = "NX0409"},
        {.statements = "match take x { .c(n) => {}, _ => {} }", .code = ""},
        {.statements = "match edit x { whole => {} }", .code = "NX0409"},
        {.statements = "match edit x { .a => {}, whole => {} }", .code = "NX0409"},
        {.statements = "match edit x { .c(n) => {}, _ => {} }", .code = ""},
        {.statements = "match x { whole => {} }", .code = ""},
    });
}

}  // namespace
