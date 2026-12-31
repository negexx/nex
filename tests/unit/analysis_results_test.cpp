// throws, ?, throw, catch and the return forms (slice 5 spec, Results, throw and return; R9).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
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

constexpr std::string_view kDecls{"enum E { bad, worse(u8) }\n"
                                  "enum F { other }\n"
                                  "fn g() -> u8 throws(E) { return 0 }\n"
                                  "fn v() throws(E) {}\n"};

struct Row {
    std::string_view function;
    std::string_view code;  // empty: clean
};

// The codes of the diagnostics of each row, which is a whole function after the declarations.
void expect_rows(const std::vector<Row>& rows, std::string_view declarations = kDecls) {
    for (const Row& row : rows) {
        SCOPED_TRACE(row.function);
        std::vector<std::string> codes;
        for (const Reported& reported :
             type_errors(std::format("{}{}\n", declarations, row.function))) {
            codes.push_back(reported.code);
        }
        const std::vector<std::string> expected =
            row.code.empty() ? std::vector<std::string>{}
                             : std::vector<std::string>{std::string{row.code}};
        EXPECT_EQ(codes, expected);
    }
}

[[nodiscard]] std::vector<Reported> one_in_main(std::string code, std::uint64_t line) {
    return {{.code = std::move(code), .module = "main", .line = line}};
}

[[nodiscard]] Typed checked_main(std::string text) {
    return type_check({{.path = "main", .text = std::move(text)}});
}

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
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

// The types of the bindings of the catch expressions of the first module, spelled.
[[nodiscard]] std::vector<std::string> caught_types(const Typed& typed) {
    std::vector<std::string> all;
    for (const auto& [site, type] : typed.analysis.modules.front().bindings.entries()) {
        if (std::holds_alternative<nex::ExprId>(site)) {
            all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
        }
    }
    return all;
}

// ----- The table of the brief -----

TEST(AnalysisResults, PropagationAndThrowNeedAFallibleFunction) {
    expect_rows({{.function = "fn f() -> u8 { return g()? }", .code = "NX0502"},
                 {.function = "fn f() -> u8 { throw .bad }", .code = "NX0503"},
                 {.function = "fn f() throws(F) { _ = g()? }", .code = "NX0502"},
                 {.function = "fn f() {\nlet x: u8 = 0\n_ = x?\n}", .code = "NX0502"}});
}

TEST(AnalysisResults, AThrownCaseIsOfTheErrorType) {
    expect_rows({{.function = "fn f() throws(E) { throw .no_such_case }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw .bad(true) }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw F.other }", .code = "NX0503"}});
}

TEST(AnalysisResults, AReturnMatchesTheForm) {
    expect_rows(
        {{.function = "fn f() -> u8 throws(E) { return g() }", .code = "NX0504"},
         {.function = "fn f() -> u8 { return }", .code = "NX0504"},
         {.function = "fn f(c: bool) -> u8 { if c { return 1 } }", .code = "NX0504"},
         {.function = "fn f() -> u8 { for i in 0..1 { return 1 } }", .code = "NX0504"},
         {.function = "fn f(c: bool) -> u8 { if c { return 1 } else { return 2 } }", .code = ""},
         {.function = "fn f() throws(E) { v()? }", .code = ""},
         {.function = "fn f() -> Result<u8, E> { return .ok(1) }", .code = ""},
         {.function = "fn f() -> u8 throws(E) { throw .worse(1) }", .code = ""}});
}

TEST(AnalysisResults, AFallbackHasTheSuccessType) {
    expect_rows({{.function = "fn f() { let x: u8 = g() catch 1 }", .code = ""},
                 {.function = "fn f() { let x: u8 = g() catch true }", .code = "NX0401"},
                 {.function = "fn f() throws(F) { let x: u8 = g() catch |e| { throw .other } }",
                  .code = ""},
                 {.function = "fn f() throws(F) { let x: u8 = g() catch { return } }", .code = ""},
                 {.function = "fn f() throws(F) { v() catch { print(1) } }", .code = ""},
                 {.function = "fn f() { let x: u8 = g() catch { print(1) } }", .code = "NX0401"},
                 {.function = "fn f() { _ = 1 catch 2 }", .code = "NX0401"}});
}

TEST(AnalysisResults, OneErrorTypeUnderTwoNamesPropagates) {
    const Typed typed = type_check(
        {{.path = "lib", .text = "pub enum E { bad }\n"},
         {.path = "other", .text = "import lib.{E as B}\npub fn g() throws(B) {}\n"},
         {.path = "main",
          .text = "import lib.{E as A}\nimport other.{g}\nfn f() throws(A) { g()? }\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
}

TEST(AnalysisResults, TheCaughtErrorHasTheErrorType) {
    const Typed typed = checked_main(
        std::format("{}fn f() {{ let x: u8 = g() catch |e| {{ return }} }}\n", kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(caught_types(typed), std::vector<std::string>{"E"});
    EXPECT_EQ(types_of(typed, "g() catch |e| { return }"), std::vector<std::string>{"u8"});
}

TEST(AnalysisResults, ATestBlockAcceptsAnyError) {
    const Typed typed = checked_main(std::format(
        "{}fn h() throws(F) {{}}\ntest \"t\" {{\nlet x = g()?\nv()?\nh()?\nreturn\n}}\n", kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, "g()?"), std::vector<std::string>{"u8"});
    expect_rows({{.function = "test \"t\" { throw .bad }", .code = "NX0503"},
                 {.function = "test \"t\" { return 1 }", .code = "NX0504"}});
}

// ----- Propagation -----

TEST(AnalysisResults, OnlyAResultPropagates) {
    expect_rows({{.function = "fn f(o: Option<u8>) throws(E) { _ = o? }", .code = "NX0502"},
                 {.function = "fn f(a: View<u8>) -> usize throws(E) {\nlet n = a.len?\nreturn n\n}",
                  .code = "NX0502"},
                 {.function = "fn f(r: Result<u8, E>) throws(E) { _ = r? }", .code = ""},
                 {.function = "fn f() throws(E) { _ = g()?? }", .code = "NX0502"}});
}

TEST(AnalysisResults, AnExplicitResultPropagates) {
    expect_rows({{.function = "fn f() -> Result<u8, E> {\n_ = g()?\nreturn .ok(1)\n}", .code = ""},
                 {.function = "fn f() -> Result<u8, F> {\n_ = g()?\nreturn .err(.other)\n}",
                  .code = "NX0502"},
                 {.function = "fn f() -> Result<u8, E> { throw .bad }", .code = "NX0503"}});
}

// ----- Conversion through a `from` case (ADR 0044) -----

constexpr std::string_view kFrom{
    "enum Io { failed }\n"
    "enum Parse { bad(u8) }\n"
    "enum Load { io(from Io), parse(from Parse), other(u16) }\n"
    "enum Top { load(from Load) }\n"
    "enum Plain { io(Io) }\n"
    "enum Boxed<T> { io(from Io), value(T) }\n"
    "fn open() -> u8 throws(Io) { return 0 }\n"
    "fn parse() -> Result<u8, Parse> { return .ok(1) }\n"
    "fn pass<X>(take x: X) -> Result<u8, X> { return .err(x) }\n"
    "fn keep<T, X>(take t: T, take x: X) -> Result<T, X> { return .ok(t) }\n"
    "fn make<X>() -> Result<u8, X> { return make() }\n"};

TEST(AnalysisResults, AnErrorIsWrappedByTheFromCaseThatTakesIt) {
    expect_rows(
        {{.function = "fn f() throws(Load) {\n_ = open()?\n_ = parse()?\n}", .code = ""},
         {.function = "fn f() -> Result<u8, Load> {\n_ = parse()?\nreturn .ok(open()?)\n}",
          .code = ""},
         {.function = "fn f() throws(Boxed<u8>) { _ = open()? }", .code = ""},
         // One step only.
         {.function = "fn f() throws(Top) { _ = open()? }", .code = "NX0502"},
         // A case that is not marked takes nothing.
         {.function = "fn f() throws(Plain) { _ = open()? }", .code = "NX0502"},
         {.function = "fn f(r: Result<u8, u16>) throws(Load) { _ = r? }", .code = "NX0502"},
         // Only ? converts.
         {.function = "fn f(take x: Io) throws(Load) { throw x }", .code = "NX0503"},
         {.function = "fn f(take x: Io) -> Result<u8, Load> { return .err(x) }", .code = "NX0401"},
         // A type parameter matches only itself.
         {.function = "fn f<X>(r: Result<u8, X>) throws(Load) { _ = r? }", .code = "NX0502"},
         {.function = "fn f<X>(r: Result<u8, Io>) throws(X) { _ = r? }", .code = "NX0502"},
         {.function = "fn f<X>(r: Result<u8, X>) throws(X) { _ = r? }", .code = ""}},
        kFrom);
}

// The arguments of a generic operand fix its error, which is then wrapped; an error that they do
// not fix is the one of the function.
TEST(AnalysisResults, AGenericOperandIsWrappedByWhatItsArgumentsFix) {
    expect_rows(
        {{.function = "fn f(take x: Io) throws(Load) {\nlet n: u8 = pass(x)?\n}", .code = ""},
         {.function = "fn f(take x: Io) throws(Load) { _ = pass(x)? }", .code = ""},
         {.function = "fn f(take x: Io) throws(Load) {\nlet n: u64 = keep(1, x)?\n}", .code = ""},
         {.function = "fn f(take x: Io) -> Result<u64, Load> {\nreturn .ok(keep(1, x)?)\n}",
          .code = ""},
         {.function = "fn f() throws(Load) {\nlet n: u8 = make()?\n}", .code = ""},
         {.function = "fn f(x: u16) throws(Load) {\nlet n: u8 = pass(x)?\n}", .code = "NX0502"}},
        kFrom);
}

// The conversion takes the error that is expected from the result, so what only the arguments could
// fix is still to be reported.
TEST(AnalysisResults, AParameterThatNothingFixesIsReportedWhereTheErrorIsWrapped) {
    const std::string decls =
        std::format("{}{}{}{}", kFrom, "fn mk<T, U>() -> T throws(Io) { throw .failed }\n",
                    "fn take_o<T, U>(o: Option<U>) -> T throws(Io) {\n"
                    "throw .failed\n}\n",
                    "fn only<T>() -> T throws(Io) { throw .failed }\n");
    expect_rows(
        {{.function = "fn f() throws(Load) {\nlet x: u8 = mk()?\n}", .code = "NX0405"},
         {.function = "fn f() throws(Load) {\nlet x: u8 = take_o(.none)?\n}", .code = "NX0405"},
         // The expected success alone fixes T.
         {.function = "fn f() throws(Load) {\nlet x: u8 = only()?\n}", .code = ""},
         // The same where the ? is the argument of another generic call.
         {.function = "fn id<V>(take v: V) -> V => v\n"
                      "fn f() throws(Load) {\nlet x: u8 = id(mk()?)\n}",
          .code = "NX0405"},
         // Without a case that takes the error, it is the one mistake.
         {.function = "fn f() throws(Plain) {\nlet x: u8 = mk()?\n}", .code = "NX0502"}},
        decls);
}

TEST(AnalysisResults, AWrappedErrorLeavesTheSuccessAsTheValue) {
    const Typed typed =
        checked_main(std::format("{}fn f() throws(Load) {{\nlet x = open()?\n}}\n", kFrom));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, "open()?"), std::vector<std::string>{"u8"});
}

TEST(AnalysisResults, AnErrorThatNoFromCaseTakesSaysHowToTakeIt) {
    const auto message = [](std::string_view function) {
        const Typed typed = checked_main(std::format("{}{}\n", kFrom, function));
        EXPECT_EQ(typed.analysis.diagnostics.size(), 1U);
        return typed.analysis.diagnostics.empty() ? std::string{}
                                                  : typed.analysis.diagnostics.front().message;
    };
    EXPECT_EQ(message("fn f() throws(Plain) { _ = open()? }"),
              "the error is `Io`, and the function returns `Plain`: no `from` case takes it; mark "
              "a case `(from Io)` in `Plain`, or write `catch |e| { throw .case(e) }`");
    EXPECT_EQ(message("fn f() -> Result<u8, Plain> { return .ok(open()?) }"),
              "the error is `Io`, and the function returns `Plain`: no `from` case takes it; mark "
              "a case `(from Io)` in `Plain`, or write `catch |e| { return .err(.case(e)) }`");
    // What is no enum can have no case.
    EXPECT_EQ(message("fn f(r: Result<u8, Io>) throws(u8) { _ = r? }"),
              "the error is `Io`, and the function returns `u8`");
}

TEST(AnalysisResults, ThePropagatedValueIsTheSuccess) {
    const Typed typed =
        checked_main(std::format("{}fn f() throws(E) {{\nlet x = g()?\nv()?\n}}\n", kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, "g()?"), std::vector<std::string>{"u8"});
    EXPECT_EQ(types_of(typed, "v()?"), std::vector<std::string>{"void"});
}

TEST(AnalysisResults, TheReportIsAtTheQuestionMark) {
    EXPECT_EQ(type_errors(std::format("{}fn f() {{\n_ = g(\n)?\n}}\n", kDecls)),
              one_in_main("NX0502", 7));
}

// A type parameter is no Result: `?` of it is NX0502, as of any type that is not one.
TEST(AnalysisResults, AGenericOperandOfPropagationIsNX0502) {
    const Typed typed = checked_main("fn f<T>(x: T) throws(AllocError) { _ = x? }\n");
    EXPECT_EQ(reported(typed), one_in_main("NX0502", 1));
}

// What is expected of the success reaches a generic call, and what it takes with a literal is
// decided as without ? or catch.
TEST(AnalysisResults, TheExpectedTypeReachesAGenericCall) {
    const std::string_view decls{"enum E { bad }\n"
                                 "fn wrap<T>(take x: T) -> T throws(E) { return x }\n"};
    expect_rows({{.function = "fn f() throws(E) { let x: u8 = wrap(1)? }", .code = ""},
                 {.function = "fn f() throws(E) { let x = wrap(1)? }", .code = "NX0405"},
                 {.function = "fn f() { let x: u8 = wrap(1) catch 2 }", .code = ""},
                 {.function = "fn f() { let x = wrap(1) catch 2 }", .code = "NX0405"},
                 {.function = "fn f(a: u8) { let x = wrap(a) catch 2 }", .code = ""},
                 {.function = "fn f(a: u8) { _ = (wrap(1) catch 2) == a }", .code = ""},
                 {.function = "fn f() { _ = Result.ok(1) catch 2 }", .code = "NX0405"},
                 {.function = "fn f() { _ = .ok(1) catch 2 }", .code = "NX0405"}},
                decls);
}

// ----- throw -----

TEST(AnalysisResults, AWrongThrownValueIsReportedAtTheThrow) {
    const std::string decls = std::format("{}type A = E\nfn e() -> E {{ return .bad }}\n", kDecls);
    expect_rows({{.function = "fn f() throws(E) { throw .worse(true) }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw .worse }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw .worse(1, 2) }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw .worse(true, false) }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw .bad() }", .code = "NX0503"},
                 {.function = "fn f(x: E) throws(E) { throw (x) }", .code = ""},
                 {.function = "fn f() throws(E) { throw E.worse(true) }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw E.no_such_case }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw (E.no_such_case(1)) }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw A.no_such_case }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw F.no_such_case }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw Option.none }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw 1 }", .code = "NX0503"},
                 {.function = "fn f() throws(E) { throw g() }", .code = "NX0503"},
                 {.function = "fn f() throws(F) { throw e() }", .code = "NX0503"},
                 // The literal is the mistake, and it has its own report.
                 {.function = "fn f() throws(E) { throw .worse(300) }", .code = "NX0403"},
                 {.function = "fn f() throws(E) { throw (.bad) }", .code = ""},
                 {.function = "fn f() throws(E) { throw E.bad }", .code = ""},
                 {.function = "fn f() throws(E) { throw A.worse(2) }", .code = ""},
                 {.function = "fn f(x: E) throws(E) { throw x }", .code = ""},
                 {.function = "fn f() throws(E) { throw e() }", .code = ""}},
                decls);
}

// .ok() is the success of a Result of void, so it is a case that is called with no value.
TEST(AnalysisResults, AThrownResultOfVoidIsCalledEmpty) {
    expect_rows(
        {{.function = "fn f() throws(Result<void, E>) { throw .ok() }", .code = ""},
         {.function = "fn f() throws(Result<void, E>) { throw .ok(1) }", .code = "NX0503"}});
}

TEST(AnalysisResults, AThrowWithoutThrowsSaysNothingElse) {
    expect_rows({{.function = "fn f() { throw .no_such_case }", .code = "NX0503"},
                 {.function = "fn f() { throw .bad(true) }", .code = "NX0503"},
                 {.function = "fn f() { throw E.no_such_case }", .code = "NX0503"},
                 {.function = "fn f() { throw F.other }", .code = "NX0503"}});
}

// A mistake inside the payload that is not the payload's type is still found.
TEST(AnalysisResults, ThePayloadOfAWrongThrowIsStillChecked) {
    EXPECT_EQ(type_errors(std::format("{}fn f() {{\nthrow .worse(\n!1)\n}}\n", kDecls)),
              (std::vector<Reported>{{.code = "NX0503", .module = "main", .line = 6},
                                     {.code = "NX0404", .module = "main", .line = 7}}));
}

TEST(AnalysisResults, TheReportIsAtTheThrow) {
    EXPECT_EQ(type_errors(std::format("{}fn f() throws(E) {{\nthrow .worse(\ntrue)\n}}\n", kDecls)),
              one_in_main("NX0503", 6));
}

TEST(AnalysisResults, AThrownCaseIsRecorded) {
    const Typed typed = checked_main(std::format(
        "{}fn f(c: bool) throws(E) {{\nif c {{ throw .worse(1) }}\nthrow .bad\n}}\n", kDecls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(types_of(typed, ".worse(1)"), std::vector<std::string>{"E"});
    EXPECT_EQ(types_of(typed, ".bad"), std::vector<std::string>{"E"});
}

// A value of the generic error type is thrown as it is; a case is not one of it (NX0503).
TEST(AnalysisResults, AThrowOfAGenericErrorTypeIsKept) {
    const Typed typed = checked_main("fn f<X>(take x: X) throws(X) { throw x }\n"
                                     "fn h<X>(x: X) throws(X) { throw .bad }\n");
    EXPECT_EQ(reported(typed), one_in_main("NX0503", 2));
}

// ----- return and the closing brace -----

TEST(AnalysisResults, AFunctionWithoutAResultReturnsNoValue) {
    const std::string decls = std::format("{}fn n() {{}}\n", kDecls);
    expect_rows({{.function = "fn f() { return n() }", .code = "NX0504"},
                 {.function = "fn f() -> void { return n() }", .code = "NX0504"},
                 {.function = "fn f() throws(E) { return v()? }", .code = "NX0504"},
                 {.function = "fn f() throws(E) { return g()? }", .code = "NX0504"},
                 {.function = "fn f() { return 1 }", .code = "NX0504"},
                 {.function = "fn f() { return .bad }", .code = "NX0504"},
                 {.function = "fn f() { return }", .code = ""},
                 {.function = "fn f() throws(E) { return }", .code = ""},
                 {.function = "fn f() => n()", .code = ""},
                 {.function = "fn f() => 1", .code = "NX0504"}},
                decls);
}

TEST(AnalysisResults, AnExplicitResultIsReturnedAsOne) {
    expect_rows({{.function = "fn f() -> Result<u8, E> { return }", .code = "NX0504"},
                 {.function = "fn f() -> Result<u8, E> { return 1 }", .code = "NX0504"},
                 {.function = "fn f() -> Result<u8, E> { return g() }", .code = ""},
                 {.function = "fn f() -> Result<void, E> { return .ok() }", .code = ""},
                 {.function = "fn f() -> Result<void, E> {}", .code = "NX0504"},
                 {.function = "fn f() -> Result<void, E> { return }", .code = "NX0504"}});
}

TEST(AnalysisResults, APathEndsInReturnOrThrow) {
    expect_rows(
        {{.function = "fn f() -> u8 {}", .code = "NX0504"},
         {.function = "fn f() -> u8 {\n{ return 1 }\n}", .code = ""},
         {.function = "fn f(c: bool) -> u8 {\nif c { return 1 }\nreturn 2\n}", .code = ""},
         {.function = "fn f(c: bool) -> u8 {\nif c { return 1 } else if !c { return 2 }\n}",
          .code = "NX0504"},
         {.function = "fn f(c: bool) -> u8 {\nif c { return 1 } else if !c { return 2 } else "
                      "{ return 3 }\n}",
          .code = ""},
         {.function = "fn f(c: bool) -> u8 throws(E) {\nif c { throw .bad } else { return 3 }\n}",
          .code = ""},
         {.function = "fn f(x: E) -> u8 {\nmatch x {\n.bad => { return 1 }\n.worse(n) => "
                      "{ return n }\n}\n}",
          .code = ""},
         {.function = "fn f(x: E) -> u8 {\nmatch x {\n.bad => { return 1 }\n.worse(n) => "
                      "{ print(n) }\n}\n}",
          .code = "NX0504"},
         {.function = "fn f(x: E) -> u8 {\nmatch x {\n.bad => { return 1 }\n.worse(n) => "
                      "match x {\n.bad => { return 2 }\n.worse(m) => { return m }\n}\n}\n}",
          .code = ""},
         {.function = "fn f() -> u8 {\n_ = g() catch { return 1 }\n}", .code = "NX0504"}});
}

// A match ends a path wherever its value goes when the statement is run, if every arm ends one.
TEST(AnalysisResults, AMatchWhoseArmsAllReturnEndsAPath) {
    const std::string_view arms{"match x {\n.bad => { return 1 }\n.worse(n) => { return n }\n}"};
    for (const std::string_view before : {"_ = ", "let y = ", "var y = (", "var y = w()\ny = "}) {
        const std::string_view after = before == "var y = (" ? ")" : "";
        SCOPED_TRACE(before);
        const Typed typed = checked_main(std::format(
            "{}fn w() {{}}\nfn f(x: E) -> u8 {{\n{}{}{}\n}}\n", kDecls, before, arms, after));
        EXPECT_EQ(reported(typed), std::vector<Reported>{});
    }
    expect_rows({{.function = "fn f(x: E) -> u8 {\n_ = match x {\n.bad => { return 1 }\n"
                              ".worse(n) => { print(n) }\n}\n}",
                  .code = "NX0504"},
                 {.function = "fn f(x: E) -> u8 {\n_ = match x {\n.bad => { return 1 }\n"
                              ".worse(n) => match x {\n.bad => { return 2 }\n"
                              ".worse(m) => { return m }\n}\n}\n}",
                  .code = ""}});
}

TEST(AnalysisResults, TheClosingBraceIsReported) {
    EXPECT_EQ(
        type_errors(std::format("{}fn f(c: bool) -> u8 {{\nif c {{\nreturn 1\n}}\n}}\n", kDecls)),
        one_in_main("NX0504", 9));
}

// ----- A returned match -----

// The value of a match whose arms all have one type that the result does not take is the wrong
// value: it is reported once, at the return.
TEST(AnalysisResults, AReturnedMatchOfTheWrongTypeIsReportedAtTheReturn) {
    const std::string_view decls{"enum C { a, b }\n"};
    EXPECT_EQ(type_errors("enum C { a, b }\nfn f(x: C) -> u8 {\nreturn match x {\n"
                          ".a => true,\n.b => false,\n}\n}\n"),
              one_in_main("NX0504", 3));
    expect_rows(
        {{.function = "fn f(x: C) -> u8 { return (match x { .a => true, .b => false }) }",
          .code = "NX0504"},
         {.function = "fn f(x: C) -> u8 => match x { .a => true, .b => false }", .code = "NX0504"},
         {.function = "fn f(x: C) -> u8 { return match x { .a => true, .b => match x {\n"
                      ".a => true, .b => false } } }",
          .code = "NX0504"},
         {.function = "fn f(x: C) -> u8 { return match x { .a => 1, .b => 2 } }", .code = ""},
         // The arms have no one type, which is the mistake of the arm.
         {.function = "fn f(x: C) -> u8 { return match x { .a => 1, .b => false } }",
          .code = "NX0401"},
         {.function = "fn f(x: C, a: [u8; 2], b: [u8; 3]) -> View<u8> from a {\n"
                      "return match x { .a => a, .b => b } }",
          .code = ""},
         {.function = "fn f() -> u8 { return [true] }", .code = "NX0504"},
         // An element of a typed array is checked by itself.
         {.function = "fn f() -> [u8; 1] { return [true] }", .code = "NX0401"}},
        decls);
}

// ----- catch -----

TEST(AnalysisResults, OnlyAResultIsCaught) {
    expect_rows({{.function = "fn f(a: u8) { _ = a catch 1 }", .code = "NX0401"},
                 {.function = "fn f(a: u8) { let x: u8 = a catch |e| e }", .code = "NX0401"},
                 {.function = "fn f(o: Option<u8>) { _ = o catch { return } }", .code = "NX0401"}});
    const Typed typed = checked_main("fn f<T>(x: T) { _ = x catch 1 }\n");
    EXPECT_EQ(reported(typed), one_in_main("NX0401", 1));
}

TEST(AnalysisResults, ACaughtErrorIsInScopeInTheFallback) {
    const std::string decls = std::format("{}fn code(e: E) -> u8 {{ return 1 }}\n", kDecls);
    expect_rows(
        {{.function = "fn f() { let x: u8 = g() catch |e| code(e) }", .code = ""},
         {.function = "fn f() { let x = g() catch |e| match e { .bad => 1, .worse(n) => n } }",
          .code = ""},
         {.function = "fn f() { let x: u8 = g() catch |e| e }", .code = "NX0401"},
         {.function = "fn f() { let x = g() catch g() }", .code = "NX0401"}},
        decls);
}

TEST(AnalysisResults, AVoidSuccessTakesAVoidFallback) {
    expect_rows({{.function = "fn f() { v() catch print(1) }", .code = ""},
                 {.function = "fn f() { v() catch 1 }", .code = "NX0401"},
                 {.function = "fn f() { v() catch |e| { print(e == e) } }", .code = "NX0404"},
                 {.function = "fn f() { v() catch {} }", .code = ""}});
}

TEST(AnalysisResults, ACatchBlockMustLeaveOrHaveNoValue) {
    expect_rows(
        {{.function = "fn f(c: bool) { _ = g() catch { if c { return } else { return } } }",
          .code = ""},
         {.function = "fn f(c: bool) { _ = g() catch { if c { return } } }", .code = "NX0401"},
         {.function = "fn f() { _ = g() catch { for i in 0..1 { return } } }", .code = "NX0401"},
         {.function = "fn f() { _ = g() catch {\n{ return }\n} }", .code = ""},
         {.function = "fn f() { _ = g() catch |e| {\nmatch e {\n.bad => { return }\n"
                      ".worse(n) => { return }\n}\n} }",
          .code = ""}});
    // T is never void, so a block that gives no value is no fallback for a Result of it.
    const Typed typed = checked_main("fn h<T>(r: Result<T, AllocError>) { _ = r catch {} }\n");
    EXPECT_EQ(reported(typed), one_in_main("NX0401", 1));
}

// The fallback is checked against the success type alone, so a wrong one is one report.
TEST(AnalysisResults, AWrongFallbackIsOneReport) {
    expect_rows({{.function = "fn f() { let x: str = g() catch \"\" }", .code = "NX0401"},
                 {.function = "fn f() { let x: str = g() catch 1 }", .code = "NX0401"}});
}

// A catch fallback passes the view site through.
TEST(AnalysisResults, AFallbackFormsItsView) {
    const std::string_view decls{"enum E { bad }\n"
                                 "fn pick(a: View<u8>) -> View<u8> throws(E) { return a }\n"
                                 "fn take(a: View<u8>) {}\n"};
    const Typed typed =
        checked_main(std::format("{}fn f(a: View<u8>, o: [u8; 2]) -> View<u8> from o {{\n"
                                 "let none = pick(a) catch []\n"
                                 "let some = pick(a) catch [1]\n"
                                 "let owned: View<u8> = pick(a) catch o\n"
                                 "take(pick(a) catch o)\n"
                                 "return pick(o) catch o\n"
                                 "}}\n",
                                 decls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(converted(typed),
              (std::vector<std::string>{"[]: View<u8>", "[1]: View<u8>", "o: View<u8>",
                                        "o: View<u8>", "o: View<u8>", "o: View<u8>"}));
}

// An unannotated let or var initializer is a site of a view like an annotated one, and a match arm
// and a catch fallback pass it through. What is no fallback and no arm keeps its own type.
TEST(AnalysisResults, AnUnannotatedInitializerIsASiteOfAView) {
    const std::string_view decls{"enum E { bad }\n"
                                 "enum C { a, b }\n"
                                 "fn pick(a: View<u8>) -> View<u8> throws(E) { return a }\n"};
    const Typed typed =
        checked_main(std::format("{}fn f(c: C, a: View<u8>, o: [u8; 2]) {{\n"
                                 "let none = pick(a) catch []\n"
                                 "var some = (pick(a) catch (o))\n"
                                 "let each = pick(a) catch |e| match e {{ .bad => [] }}\n"
                                 "let arm = match c {{ .a => a, .b => o }}\n"
                                 "let owner = o\n"
                                 "}}\n",
                                 decls));
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(converted(typed), (std::vector<std::string>{"[]: View<u8>", "(o): View<u8>",
                                                          "[]: View<u8>", "o: View<u8>"}));
    expect_rows(
        {{.function = "fn f(a: View<u8>, n: u8) { let x = pick(a) catch [n] }", .code = ""},
         {.function = "fn f(a: View<u8>) { let x = pick(a) catch [-1] }", .code = "NX0403"},
         {.function = "fn f(a: View<u8>) { let x = pick(a) catch [true] }", .code = "NX0401"}},
        decls);
}

// What is no site: a discard, an assignment and a payload.
TEST(AnalysisResults, AFallbackFormsNoViewAwayFromASite) {
    const std::string_view decls{"enum E { bad }\n"
                                 "fn pick(a: View<u8>) -> View<u8> throws(E) { return a }\n"};
    expect_rows(
        {{.function = "fn f(a: View<u8>) { _ = pick(a) catch [] }", .code = "NX0401"},
         {.function = "fn f(a: View<u8>) { var v = a\nv = pick(a) catch [] }", .code = "NX0401"},
         {.function = "fn f(a: View<u8>) { let o: Option<View<u8>> = .some(pick(a) catch []) }",
          .code = "NX0401"},
         {.function = "fn f(a: View<u8>, o: [u8; 2]) { _ = pick(a) catch o }", .code = "NX0401"}},
        decls);
}

// After NX0405 what a generic call gives is a guess, which nothing is checked against.
TEST(AnalysisResults, AGuessedSuccessIsOneReport) {
    const std::string_view decls{"enum E { bad }\n"
                                 "fn wrap<T>(take x: T) -> T throws(E) { return x }\n"};
    expect_rows(
        {{.function = "fn f(a: u8) { let x = wrap(1) catch a }", .code = "NX0405"},
         {.function = "fn f() { let x = wrap(1) catch true }", .code = "NX0405"},
         {.function = "fn f() { var x = (wrap(1) catch {}) }", .code = "NX0405"},
         {.function = "fn f(a: u8) { let x = wrap(1) catch a\nlet y: bool = x }", .code = "NX0405"},
         {.function = "fn f(e: E, a: u8) { let x = match e { .bad => wrap(1) catch a } }",
          .code = "NX0405"},
         // Where nothing is bound, the literal is i64, and that is what the fallback is not.
         {.function = "fn f() { _ = wrap(1) catch true }", .code = "NX0401"}},
        decls);
}

// The new paths, the refused ones included, leave no expression without a type or a target.
TEST(AnalysisResults, EveryPartHasItsType) {
    const Typed typed =
        checked_main(std::format("{}fn a() {{\n"
                                 "throw .worse((1))\n"
                                 "throw ((.no_such_case))(g()?)\n"
                                 "throw (F.other)\n"
                                 "return (g())\n"
                                 "}}\n"
                                 "fn b() throws(E) {{\n"
                                 "throw ((E.worse))(true)\n"
                                 "throw (E.no_such_case)(2)\n"
                                 "return .worse(g()?)\n"
                                 "_ = 1? catch |e| e\n"
                                 "_ = 2 catch {{ print(3) }}\n"
                                 "}}\n"
                                 "fn c(x: E) -> u8 {{\n"
                                 "return match x {{ .bad => true, .worse(n) => false }}\n"
                                 "}}\n",
                                 kDecls));
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const auto text = typed.checked.map.text(tree.file()).value_or(std::string_view{});
    const nex::analysis::ModuleTypes& tables = typed.analysis.modules.front();
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        const nex::Span at = tree.span(tree.expr(nex::ExprId{.index = index}).span);
        EXPECT_TRUE(tables.expressions[index] || tables.targets[index])
            << text.substr(at.begin, at.end - at.begin);
    }
}

}  // namespace
