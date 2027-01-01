// Every Result is handled (slice 5 spec, Results, throw and return; R10), and a Result has no
// members (R11).
#include "analysis_fixture.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_errors;
using names_fixture::Reported;

constexpr std::string_view kDecls{"enum E { bad }\n"
                                  "enum M { a, b }\n"
                                  "enum W { w(Result<u8, E>) }\n"
                                  "struct S { r: Result<u8, E> }\n"
                                  "fn g() -> u8 throws(E) { return 0 }\n"
                                  "fn b() -> bool throws(E) { return true }\n"
                                  "fn hh() -> Result<u8, E> throws(E) { return .ok(0) }\n"
                                  "fn use(r: Result<u8, E>) {}\n"};

// The lines of a body, and those of them that have a diagnostic, counted from 0, in order.
struct Row {
    std::vector<std::string_view> lines;
    std::vector<std::size_t> reported;
};

[[nodiscard]] std::uint64_t lines_of(std::string_view text) {
    return static_cast<std::uint64_t>(std::ranges::count(text, '\n'));
}

[[nodiscard]] std::vector<Reported> unhandled_at(const std::vector<std::uint64_t>& lines) {
    std::vector<Reported> all;
    all.reserve(lines.size());
    for (const std::uint64_t line : lines) {
        all.push_back({.code = "NX0501", .module = "main", .line = line});
    }
    return all;
}

// Each row is the body of a function with the parameters c: bool and m: M, after the declarations.
void expect_rows(const std::vector<Row>& rows, std::string_view form = "") {
    for (const Row& row : rows) {
        std::string body;
        for (const std::string_view line : row.lines) {
            body += std::format("{}\n", line);
        }
        SCOPED_TRACE(body);
        const std::uint64_t first = lines_of(kDecls) + 2;
        std::vector<std::uint64_t> expected;
        expected.reserve(row.reported.size());
        for (const std::size_t line : row.reported) {
            expected.push_back(first + line);
        }
        EXPECT_EQ(
            type_errors(std::format("{}fn f(c: bool, m: M) {}{{\n{}}}\n", kDecls, form, body)),
            unhandled_at(expected));
    }
}

// The diagnostics of functions that follow the declarations, each named by its line in `text`,
// counted from 0.
void expect_functions(std::string_view text, const std::vector<std::uint64_t>& reported) {
    SCOPED_TRACE(text);
    std::vector<std::uint64_t> expected;
    expected.reserve(reported.size());
    for (const std::uint64_t line : reported) {
        expected.push_back(lines_of(kDecls) + 1 + line);
    }
    EXPECT_EQ(type_errors(std::format("{}{}\n", kDecls, text)), unhandled_at(expected));
}

// ----- The table of the brief -----

TEST(AnalysisHandling, AResultIsHandledOnEveryPath) {
    expect_rows({
        {.lines = {"g()"}, .reported = {0}},
        {.lines = {"let r = g()"}, .reported = {0}},
        {.lines = {"let r = g()", "if c { _ = r }"}, .reported = {0}},
        {.lines = {"let r = g()", "for i in 0..1 { _ = r }"}, .reported = {0}},
        {.lines = {"let r = g()", "let s = r"}, .reported = {1}},
    });
}

TEST(AnalysisHandling, AnUnhandledResultThatIsAssignedOverIsReportedAtTheAssignment) {
    expect_rows({
        {.lines = {"var r = g()", "r = g()", "_ = r"}, .reported = {1}},
        {.lines = {"var r = g()", "_ = r", "for i in 0..2 {", "r = g()", "}", "_ = r"},
         .reported = {3}},
        {.lines = {"var r = g()", "for i in 0..2 {", "r = g()", "_ = r", "}"}, .reported = {2}},
        {.lines = {"var r = g()", "_ = r", "for i in 0..2 {", "r = g()", "_ = r", "}"},
         .reported = {}},
    });
}

TEST(AnalysisHandling, ReturnAndTheRightOfAnOperatorAreChecked) {
    expect_rows({
        {.lines = {"let r = g()", "return"}, .reported = {0}},
        {.lines = {"let r = b()", "_ = c && (r catch false)"}, .reported = {0}},
    });
}

TEST(AnalysisHandling, AMemberOfAResultIsItsOneReport) {
    expect_rows({
        {.lines = {"let r = g()", "_ = r.value"}, .reported = {1}},
    });
}

TEST(AnalysisHandling, EveryWayToHandleAResult) {
    expect_rows({
        {.lines = {"let r = g()", "_ = r"}, .reported = {}},
        {.lines = {"let r = g()", "use(r)"}, .reported = {}},
        {.lines = {"let r = g()", "_ = r catch 0"}, .reported = {}},
        {.lines = {"let r = g()", "if c { _ = r } else { _ = r }"}, .reported = {}},
        {.lines = {"let r = g()", "_ = match r { .ok(x) => x, .err(_) => 0 }"}, .reported = {}},
    });
}

TEST(AnalysisHandling, APathThatLeavesByPropagationChecksNothing) {
    expect_rows(
        {
            {.lines = {"let r = g()", "_ = g()?", "_ = r"}, .reported = {}},
            {.lines = {"let r = g()", "throw .bad"}, .reported = {}},
            {.lines = {"let r = g()", "if c { throw .bad }", "_ = r"}, .reported = {}},
            {.lines = {"let r = g()", "_ = r?"}, .reported = {}},
        },
        "throws(E) ");
}

TEST(AnalysisHandling, AnUnhandledTakeParameterIsReportedAtTheBrace) {
    EXPECT_EQ(type_errors("fn f(take r: Result<u8, E>) {\n}\nenum E { bad }\n"), unhandled_at({2}));
    // It is no signature error, so the other bodies are checked.
    const std::vector<Reported> both = type_errors(
        "fn f(take r: Result<u8, E>) {\n}\nfn h() {\nlet x: u8 = true\n}\nenum E { bad }\n");
    EXPECT_EQ(both, (std::vector<Reported>{{.code = "NX0501", .module = "main", .line = 2},
                                           {.code = "NX0401", .module = "main", .line = 4}}));
}

TEST(AnalysisHandling, AReadParameterNeedsNoHandling) {
    expect_functions("fn f(r: Result<u8, E>) {}\nfn h(edit r: Result<u8, E>) {}", {});
}

TEST(AnalysisHandling, AMoveCarriedRoundTheLoop) {
    expect_rows({
        {.lines = {"var a = g()", "_ = a", "var b = g()", "_ = b", "for i in 0..3 {", "a = b",
                   "b = g()", "}", "_ = a", "_ = b"},
         .reported = {5}},
    });
}

TEST(AnalysisHandling, NestedLoopsSettle) {
    constexpr std::size_t kNests = 200;
    std::vector<std::string_view> lines{"var r = g()", "_ = r"};
    lines.insert(lines.end(), kNests, "for i in 0..2 {");
    lines.emplace_back("r = g()");
    lines.insert(lines.end(), kNests, "}");
    lines.emplace_back("_ = r");
    expect_rows({{.lines = std::move(lines), .reported = {2 + kNests}}});
}

// ----- What hands the duty on, and what handles it -----

TEST(AnalysisHandling, AStoredResultIsHandled) {
    expect_rows({
        {.lines = {"let r = g()", "_ = S { r: r }"}, .reported = {}},
        {.lines = {"let r = g()", "_ = [r]"}, .reported = {}},
        {.lines = {"let r = g()", "_ = W.w(r)"}, .reported = {}},
        {.lines = {"let r = g()", "let o = Option.some(r)"}, .reported = {}},
        {.lines = {"var s = S { r: g() }", "s.r = g()", "let r = g()", "s.r = r"}, .reported = {}},
        {.lines = {"var all = [g(), g()]", "all[0] = g()"}, .reported = {}},
        {.lines = {"let r = g()", "let n = print(match r { .ok(x) => x, .err(_) => 0 })"},
         .reported = {}},
    });
}

TEST(AnalysisHandling, TheDutyMovesWithTheValue) {
    expect_rows({
        {.lines = {"let r = g()", "let s = (r)"}, .reported = {1}},
        {.lines = {"let r = g()", "let s = (r)", "_ = s"}, .reported = {}},
        {.lines = {"var s = g()", "_ = s", "let r = g()", "s = r", "_ = s"}, .reported = {}},
        {.lines = {"var s = g()", "_ = s", "let r = g()", "s = r"}, .reported = {0}},
        {.lines = {"var r = g()", "r = r", "_ = r"}, .reported = {}},
        {.lines = {"let r = g()", "let s = match m { .a => r, .b => r }", "_ = s"}, .reported = {}},
        {.lines = {"let r = g()", "let s = match m { .a => r, .b => r }"}, .reported = {1}},
        // One path does not move it.
        {.lines = {"let r = g()", "let s = match m { .a => r, .b => g() }", "_ = s"},
         .reported = {0}},
        {.lines = {"let r = g()", "let s = match m { .a => r, .b => g() }"}, .reported = {0, 1}},
        {.lines = {"let r = g()", "let s = hh() catch r", "_ = s"}, .reported = {0}},
        {.lines = {"let r = g()", "let s = hh() catch r"}, .reported = {0, 1}},
        {.lines = {"let s = hh() catch g()"}, .reported = {0}},
        // A copy of what has no duty has none, and a value from elsewhere has one.
        {.lines = {"let r = g()", "_ = r", "let s = r"}, .reported = {}},
        {.lines = {"let x = S { r: g() }", "let s = x.r"}, .reported = {1}},
        {.lines = {"let s: Result<u8, E> = .ok(0)"}, .reported = {0}},
    });
    expect_functions("fn f(r: Result<u8, E>) {\nlet s = r\n}", {1});
}

TEST(AnalysisHandling, AStatementThatDropsAResultIsReportedThere) {
    expect_rows({
        {.lines = {"match m { .a => g(), .b => g() }"}, .reported = {0}},
        {.lines = {"match m { .a => g(), .b => .ok(0) }"}, .reported = {0}},
        {.lines = {"let r = g()", "match m { .a => r, .b => r }"}, .reported = {1}},
        {.lines = {"match m {", ".a => {", "g()", "}", ".b => {}", "}"}, .reported = {2}},
        {.lines = {"hh()"}, .reported = {0}},
    });
}

TEST(AnalysisHandling, ABindingIsCheckedWhereItsScopeEnds) {
    expect_rows({
        {.lines = {"if c {", "let r = g()", "}"}, .reported = {1}},
        {.lines = {"for i in 0..2 {", "let r = g()", "}"}, .reported = {1}},
        {.lines = {"for i in 0..2 {", "let r = g()", "_ = r", "}"}, .reported = {}},
        {.lines = {"match m {", ".a => {", "let r = g()", "}", ".b => {}", "}"}, .reported = {2}},
        {.lines = {"if c {", "} else if c {", "let r = g()", "}"}, .reported = {2}},
    });
}

TEST(AnalysisHandling, EveryPathThatContinuesIsJoined) {
    expect_rows({
        {.lines = {"let r = g()", "if c { _ = r } else if c { _ = r } else { _ = r }"},
         .reported = {}},
        {.lines = {"let r = g()", "if c { _ = r } else if c { _ = r }"}, .reported = {0}},
        {.lines = {"let r = g()", "if c { _ = r } else if c { return } else { _ = r }"},
         .reported = {0}},
        {.lines = {"let r = g()", "if c { _ = r } else if b() catch false { _ = r }", "_ = r"},
         .reported = {}},
        {.lines = {"let r = b()", "if r catch false { } else if c { }"}, .reported = {}},
        {.lines = {"let r = b()", "if c { } else if r catch false { }"}, .reported = {0}},
        {.lines = {"let r = b()", "_ = c || (r catch false)", "_ = r"}, .reported = {}},
        // A body that only takes a result may run no times.
        {.lines = {"let r = g()", "if c { for i in 0..1 { _ = r } } else { _ = r }"},
         .reported = {0}},
        {.lines = {"let r = g()", "for i in 0..1 { _ = r }", "_ = r"}, .reported = {}},
        {.lines = {"var r = g()", "_ = r", "for i in 0..1 { r = g()\nreturn }"}, .reported = {0}},
        {.lines = {"let r = g()", "match m { .a => { _ = r }, .b => { _ = r } }"}, .reported = {}},
        {.lines = {"let r = g()", "match m { .a => { _ = r }, .b => {} }"}, .reported = {0}},
        {.lines = {"let r = g()", "let x = g() catch r.value"}, .reported = {1}},
        {.lines = {"let r = g()", "let x = g() catch (r catch 0)"}, .reported = {0}},
    });
}

TEST(AnalysisHandling, APathThatReturnsIsCheckedThere) {
    expect_rows({
        {.lines = {"let r = g()", "let x = g() catch { return }", "_ = r"}, .reported = {0}},
        {.lines = {"let r = g()", "for i in 0..2 { return }", "_ = r"}, .reported = {0}},
        {.lines = {"let r = g()", "for i in 0..2 { if c { _ = r\nreturn } }", "_ = r"},
         .reported = {}},
        {.lines = {"let r = g()", "_ = match m { .a => { return }, .b => { return } }"},
         .reported = {0}},
        {.lines = {"let r = g()", "if c {", "_ = r", "return", "} else {", "_ = r", "}"},
         .reported = {}},
        // No path reaches what follows, so nothing is checked there.
        {.lines = {"return", "let r = g()"}, .reported = {}},
        {.lines = {"if c { return } else { return }", "let r = g()"}, .reported = {}},
        {.lines = {"match m { .a => { return }, .b => { return } }", "let r = g()"},
         .reported = {}},
    });
}

TEST(AnalysisHandling, ATakeParameterIsReportedWhereItIsDropped) {
    expect_functions("fn f(take r: Result<u8, E>, c: bool) {\nif c {\nreturn\n}\n_ = r\n}", {2});
    // One result, one report: the first path that drops it.
    expect_functions("fn f(take r: Result<u8, E>, c: bool) {\nif c {\nreturn\n}\n}", {2});
    expect_functions("fn f(take r: Result<u8, E>) {\n_ = r\n}", {});
    expect_functions("fn f(take r: Result<u8, E>) {\nlet s = r\n}", {1});
    expect_functions("fn f(take r: Result<u8, E>) -> u8 =>\n0", {1});
    expect_functions("fn f(take r: Result<u8, E>) -> Result<u8, E> => r", {});
    expect_functions("fn f(take r: Result<u8, E>) throws(E) {\nthrow .bad\n}", {});
    expect_functions("fn f(take r: Result<u8, E>, take s: Result<u8, E>) {\n}", {1, 1});
    expect_functions("struct T { x: u8\nfn m(take r: Result<u8, E>) {\n}\n}", {2});
}

TEST(AnalysisHandling, ATestBlockHandlesItsResults) {
    expect_functions("test \"t\" {\nlet r = g()\n}", {1});
    expect_functions("test \"t\" {\nlet r = g()\nexpect.error(r, .bad)\n}", {});
}

// ----- One body after another -----

// Two bodies with the same names: what one leaves behind is nothing to the next.
TEST(AnalysisHandling, ABodyKeepsNothingOfTheBodyBeforeIt) {
    constexpr std::string_view kHandles{"let r = g()\nvar s = g()\n_ = s\n_ = r\ns = r\n_ = s\n"};
    constexpr std::string_view kDrops{"let r = g()\nvar s = g()\ns = g()\n_ = s\n"};
    // kDrops: s is assigned over on its third line, and r is dropped at its first.
    expect_functions(std::format("fn one() {{\n{}}}\nfn two() {{\n{}}}", kHandles, kDrops),
                     {9, 11});
    expect_functions(std::format("fn two() {{\n{}}}\nfn one() {{\n{}}}", kDrops, kHandles), {1, 3});
}

TEST(AnalysisHandling, AMemberOfAResultIsReportedInEachBody) {
    constexpr std::string_view kReads{"let r = g()\n_ = r.value\n"};
    constexpr std::string_view kHandles{"let r = g()\n_ = r\n"};
    expect_functions(std::format("fn one() {{\n{0}}}\nfn two() {{\n{0}}}", kReads), {2, 6});
    expect_functions(std::format("fn one() {{\n{}}}\nfn two() {{\n{}}}", kReads, kHandles), {2});
    expect_functions(std::format("fn one() {{\n{}}}\nfn two() {{\n{}}}", kHandles, kReads), {6});
}

// The same with loops, branches, arms that no value reaches and members, whatever is kept of them.
TEST(AnalysisHandling, ABodyKeepsNothingOfTheLoopsAndBranchesBeforeIt) {
    constexpr std::string_view kHandles{"var r = g()\nfor i in 0..2 {\nfor k in 0..2 {\n_ = r\n"
                                        "r = g()\n}\n}\n_ = r\n"
                                        "_ = match m {\n_ => 0,\n.a => match g() { _ => 1 }\n}\n"
                                        "if c {\nreturn\n}\n"};
    // Reported: the assignment in the loop, the access of s, and t where a path drops it.
    constexpr std::string_view kDrops{"var r = g()\nfor i in 0..2 {\nr = g()\n}\n_ = r\n"
                                      "let s = g()\n_ = s.value\n"
                                      "let t = g()\nif c {\n_ = t\n}\n"};
    expect_functions(std::format("fn one(c: bool, m: M) {{\n{}}}\nfn two(c: bool, m: M) {{\n{}}}",
                                 kHandles, kDrops),
                     {20, 24, 25});
    expect_functions(std::format("fn two(c: bool, m: M) {{\n{}}}\nfn one(c: bool, m: M) {{\n{}}}",
                                 kDrops, kHandles),
                     {3, 7, 8});
}

// The blocks inside a block come before the bindings that follow them, and names are found all the
// same.
TEST(AnalysisHandling, BindingsBeforeInAndAfterNestedBlocks) {
    expect_rows({
        {.lines = {"let a = g()", "if c {", "let b = g()", "_ = b", "}", "let d = g()", "if c {",
                   "let e = g()", "}", "_ = d", "_ = a"},
         .reported = {7}},
        {.lines = {"let r = g()", "if c {", "let r = g()", "}", "_ = r"}, .reported = {2}},
        {.lines = {"let r = g()", "match m {", ".a => {", "_ = r", "}", ".b => {", "let t = r", "}",
                   "}", "let s = g()", "_ = s"},
         .reported = {6}},
    });
}

// ----- A member of a Result (R11) -----

TEST(AnalysisHandling, AResultHasNoMember) {
    expect_rows({
        {.lines = {"_ = g().value"}, .reported = {0}},
        {.lines = {"_ = g().unwrap()"}, .reported = {0}},
        {.lines = {"let x = S { r: g() }", "_ = x.r.value"}, .reported = {1}},
        {.lines = {"let r = g()", "_ = (r).value"}, .reported = {1}},
        {.lines = {"let r = g()", "_ = r.value", "_ = r.other"}, .reported = {1}},
        {.lines = {"let r = g()", "r.value = 1"}, .reported = {1}},
        {.lines = {"let r = g()", "_ = r.unwrap()"}, .reported = {1}},
        {.lines = {"let r = g()", "if c { _ = r.value }"}, .reported = {1}},
        {.lines = {"let r = g()", "_ = r", "_ = r.value"}, .reported = {2}},
        // The second result of the var is its own.
        {.lines = {"var r = g()", "_ = r.value", "r = g()"}, .reported = {0, 1}},
        // An access is reported once for each result that it may reach, and stands for it.
        {.lines = {"var r = g()", "_ = r.value", "r = g()", "_ = r.value"}, .reported = {1, 3}},
        {.lines = {"var r = g()", "_ = r.value", "r = g()", "_ = r.value", "_ = r"},
         .reported = {1, 3}},
        {.lines = {"var r = g()", "_ = r.value", "_ = r.value", "r.value = 1"}, .reported = {1}},
        {.lines = {"var r = g()", "if c { _ = r.value }", "r = g()", "_ = r.value"},
         .reported = {1, 3}},
        {.lines = {"var r = g()", "r = g()", "_ = r.value"}, .reported = {1, 2}},
        {.lines = {"var r = g()", "_ = r", "_ = r.value", "_ = r.value"}, .reported = {2}},
        // Also one that was handled before the access.
        {.lines = {"var r = g()", "_ = r.value", "r = g()", "_ = r", "_ = r.value"},
         .reported = {1, 4}},
        {.lines = {"var r = g()", "_ = r", "_ = r.value", "r = g()", "_ = r", "_ = r.value",
                   "_ = r.value"},
         .reported = {2, 5}},
        {.lines = {"var r = g()", "for i in 0..2 {", "_ = r.value", "}"}, .reported = {2}},
        {.lines = {"var r = g()", "_ = r", "for i in 0..2 {", "_ = r.value", "r = g()", "_ = r",
                   "}"},
         .reported = {3}},
        {.lines = {"var r = g()", "_ = r.value", "for i in 0..2 {", "_ = r.value", "r = g()",
                   "_ = r.value", "}"},
         .reported = {1, 3}},
        {.lines = {"var r = g()", "_ = r.value", "if c { r = g() } else { r = g() }", "_ = r.value",
                   "_ = r.value"},
         .reported = {1, 3}},
    });
    expect_functions("fn f(r: Result<u8, E>) {\n_ = r.value\n_ = r.value\n}", {1});
    expect_functions("struct D {\nx: u8 = g().value\n}", {1});
}

// ----- What is not reported -----

// One search of what reaches a variable serves all the accesses of it.
TEST(AnalysisHandling, ManyAccessesOfManyResultsAreLinear) {
    constexpr std::size_t kCount = 50'000;
    std::string body{"var r = g()\n"};
    for (std::size_t at = 0; at < kCount; ++at) {
        body += "if c { r = g() }\n";
    }
    for (std::size_t at = 0; at < kCount; ++at) {
        body += "_ = r.value\n";
    }
    EXPECT_EQ(type_errors(std::format("{}fn f(c: bool) {{\n{}}}\n", kDecls, body)),
              unhandled_at({lines_of(kDecls) + 3 + kCount}));
}

TEST(AnalysisHandling, AMemberOfAResultInAConstantIsReported) {
    const std::string typed =
        std::format("{}const R: Result<u8, E> = .ok(1)\nconst X: u8 = R.value\n", kDecls);
    const std::string inferred = std::format(
        "{}const R: Result<u8, E> = .ok(1)\nfn f() {{\n_ = X\n}}\nconst X = R.value\n", kDecls);
    EXPECT_EQ(type_errors(typed), unhandled_at({lines_of(kDecls) + 2}));
    EXPECT_EQ(type_errors(inferred), unhandled_at({lines_of(kDecls) + 5}));
}

TEST(AnalysisHandling, AResultThatIsNotKnownIsNotReported) {
    // The one diagnostic is that of the mistake.
    EXPECT_EQ(type_errors(std::format("{}fn f() {{\nlet r: Result<u8, E> = 1\n}}\n", kDecls)),
              (std::vector<Reported>{
                  {.code = "NX0401", .module = "main", .line = lines_of(kDecls) + 2}}));
    EXPECT_EQ(
        type_errors(std::format("{}fn f(c: bool) {{\nlet r: Result<u8, E> = .nope\n}}\n", kDecls)),
        (std::vector<Reported>{
            {.code = "NX0301", .module = "main", .line = lines_of(kDecls) + 2}}));
    expect_functions("struct B<T> { item: T }\nfn f(x: B<u8>) {\nlet r = x.item\n}", {});
}

// An arm owns a Result that it takes by `match take` or out of a temporary, and it is handled like
// that of a let (ADR 0056, question 3). An arm that binds nothing of it, and one of a plain match
// on a place, reports nothing.
TEST(AnalysisHandling, AResultPayloadThatAnArmOwnsIsHandled) {
    constexpr std::string_view kForm{"-> void throws(E) "};
    expect_rows(
        {
            {.lines = {"var w = W.w(g())", "match take w {", "    .w(r) => {}", "}"},
             .reported = {2}},
            {.lines = {"match W.w(g()) {", "    .w(r) => {}", "}"}, .reported = {1}},
            {.lines = {"match W.w(g()) {", "    .w(r) => { _ = r }", "}"}, .reported = {}},
            {.lines = {"match W.w(g()) {", "    .w(r) => use(r),", "}"}, .reported = {}},
            {.lines = {"match W.w(g()) {", "    .w(r) => { if c { _ = r } }", "}"},
             .reported = {1}},
            {.lines = {"match W.w(g()) {", "    .w(r) => { _ = r? }", "}"}, .reported = {}},
            {.lines = {"match W.w(g()) {", "    .w(_) => {}", "}"}, .reported = {}},
            {.lines = {"let x = match W.w(g()) {", "    .w(r) => r,", "}", "_ = x"},
             .reported = {}},
            {.lines = {"var w = W.w(g())", "match w {", "    .w(r) => {}", "}"}, .reported = {}},
        },
        kForm);
}

}  // namespace

// ADR 0055, question 4: the value that replace leaves in a local is a new result, and the one that
// it gives is an owned value as any other.
TEST(AnalysisHandling, ReplaceLeavesANewResultInALocal) {
    expect_rows({
        {.lines = {"var r = g()", "_ = replace(edit r, g())"}, .reported = {0}},
        {.lines = {"var r = g()", "_ = replace(edit r, g())", "use(r)"}, .reported = {}},
        {.lines = {"var r = g()", "let old = replace(edit r, g())", "use(r)"}, .reported = {1}},
        {.lines = {"var r = g()", "let old = replace(edit r, g())", "use(r)", "use(old)"},
         .reported = {}},
        {.lines = {"var r = g()", "replace(edit r, g())", "use(r)"}, .reported = {1}},
        {.lines = {"var r = g()", "let s = g()", "_ = replace(edit r, s)", "use(r)"},
         .reported = {}},
    });
    expect_functions("fn f(take p: Result<u8, E>) { _ = replace(edit p, g()) }", {0});
    expect_functions("fn f(edit p: Result<u8, E>) { _ = replace(edit p, g()) }", {});
}
