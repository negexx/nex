// Views in declarations and written types (slice 8, ADR 0017, ADR 0019 and ADR 0022): NX0208 where
// a view may not be, and NX0206 for a ViewMut result without an edit origin. Each rejection stands
// beside the nearest form that is accepted.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;

constexpr std::string_view kTypes{"struct Owner { data: Buffer<u8> }\n"
                                  "struct Pair<A, B> { a: A, b: B }\n"
                                  "struct Tag<T> { n: u8 }\n"
                                  "enum Flat { a, b }\n"};
constexpr std::uint64_t kTypeLines = 4;

// A text after kTypes, and what it reports: the lines count from its own first one.
struct Case {
    std::string_view text;
    std::vector<Reported> expected;
};

void expect_cases(const std::vector<Case>& cases) {
    for (const auto& [text, expected] : cases) {
        std::vector<Reported> found = type_errors(std::format("{}{}", kTypes, text));
        for (Reported& reported : found) {
            reported.line -= kTypeLines;
        }
        EXPECT_EQ(found, expected) << text;
    }
}

[[nodiscard]] std::vector<Reported> one(std::string code, std::uint64_t line = 1) {
    return {{.code = std::move(code), .module = "main", .line = line}};
}

TEST(AnalysisViewHeaders, AnEditParameterHoldsNoView) {
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = "fn f(edit s: View<u8>) {}", .expected = held},
        {.text = "fn f(edit s: str) {}", .expected = held},
        {.text = "fn f(edit s: Option<View<u8>>) {}", .expected = held},
        {.text = "fn f(edit s: Option<ViewMut<u8>>) {}", .expected = held},
        {.text = "fn f(edit s: Result<str, Flat>) {}", .expected = held},
        {.text = "type V = View<u8>\nfn f(edit s: V) {}", .expected = one("NX0208", 2)},
        {.text = "fn f(edit s: ViewMut<u8>) {}", .expected = {}},
        {.text = "fn f(edit s: ViewMut<str>) {}", .expected = {}},
        {.text = "fn f(edit s: Owner, edit b: Buffer<u8>, edit a: [u8; 2]) {}", .expected = {}},
        {.text = "fn f(s: View<u8>, read t: str, u: Option<View<u8>>) {}", .expected = {}},
        // The parameter is reported, not the line that the signature begins on.
        {.text = "fn f(\n    a: u8,\n    edit s: str,\n) {}", .expected = one("NX0208", 3)},
    });
}

TEST(AnalysisViewHeaders, AViewIsNotTaken) {
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = "fn f(take v: View<u8>) {}", .expected = held},
        {.text = "fn f(take s: str) {}", .expected = held},
        {.text = "fn f(take v: Option<View<u8>>) {}", .expected = held},
        {.text = "fn f(take v: Result<str, Flat>) {}", .expected = held},
        {.text = "fn f(take v: Option<Result<View<u8>, Flat>>) {}", .expected = held},
        {.text = "type V = View<u8>\nfn f(take v: V) {}", .expected = one("NX0208", 2)},
        {.text = "fn f<T>(take v: View<T>) {}", .expected = held},
        {.text = "interface I { fn n(take v: View<u8>) }", .expected = held},
        // An owner is taken, and so is what a type parameter stands for.
        {.text = "fn f<T>(take x: T, take o: Owner, take s: String, take a: [u8; 2],\n"
                 "        take b: Option<Buffer<u8>>) {}",
         .expected = {}},
    });
}

TEST(AnalysisViewHeaders, AViewMutParameterIsAnEditParameter) {
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = "fn f(w: ViewMut<u8>) {}", .expected = held},
        {.text = "fn f(read w: ViewMut<u8>) {}", .expected = held},
        // Both rules are broken, and there is one report.
        {.text = "fn f(take w: ViewMut<u8>) {}", .expected = held},
        {.text = "fn f(w: Option<ViewMut<u8>>) {}", .expected = held},
        {.text = "fn f(take w: Option<ViewMut<u8>>) {}", .expected = held},
        {.text = "fn f(w: Result<ViewMut<u8>, Flat>) {}", .expected = held},
        {.text = "type W = ViewMut<u8>\nfn f(w: W) {}", .expected = one("NX0208", 2)},
        {.text = "interface I { fn n(w: ViewMut<u8>) }", .expected = held},
        {.text = "fn f(\n    a: ViewMut<u8>,\n    b: ViewMut<u8>,\n) {}",
         .expected = {{.code = "NX0208", .module = "main", .line = 2},
                      {.code = "NX0208", .module = "main", .line = 3}}},
        // A shared view of mutable views is read.
        {.text = "fn f(edit w: ViewMut<u8>, v: View<ViewMut<u8>>, o: Option<View<ViewMut<u8>>>) {}",
         .expected = {}},
        // A result and a binding need no mode.
        {.text = "fn f(edit w: ViewMut<u8>) -> ViewMut<u8> {\n    let x = w\n    return x\n}",
         .expected = {}},
    });
}

// Each written signature is reported, and not the conformance that the two of them make.
TEST(AnalysisViewHeaders, AParameterOfAnImplIsReportedOnceForEachSignature) {
    expect_cases({{.text = "type W = ViewMut<u8>\ninterface I { fn n(w: W) }\n"
                           "impl I for Owner {\n    fn n(w: W) {}\n}",
                   .expected = {{.code = "NX0208", .module = "main", .line = 2},
                                {.code = "NX0208", .module = "main", .line = 4}}}});
}

// The message of the one diagnostic of the program, or nothing.
[[nodiscard]] std::string said(std::string_view text) {
    const Typed typed = type_check({{.path = "main", .text = std::string{text}}});
    return typed.analysis.diagnostics.size() == 1 ? typed.analysis.diagnostics.front().message
                                                  : std::string{};
}

// `edit` is offered only where it is accepted.
TEST(AnalysisViewHeaders, TheFixOfAViewMutParameterIsOneThatIsAccepted) {
    for (const std::string_view bare :
         {"fn f(w: ViewMut<u8>) {}", "fn f(take w: ViewMut<u8>) {}"}) {
        EXPECT_TRUE(said(bare).contains("write `edit w`, or use a `View`"))
            << bare << ": " << said(bare);
    }
    const std::string taken = said("fn f(take v: View<u8>) {}");
    EXPECT_TRUE(taken.contains("a view is not owned, so read it")) << taken;
}

// `edit` is rejected too, so neither reading it nor a ViewMut is offered.
TEST(AnalysisViewHeaders, NoEditIsOfferedForAWrappedViewMutParameter) {
    for (const std::string_view wrapped :
         {"fn f(w: Option<ViewMut<u8>>) {}", "fn f(edit w: Option<ViewMut<u8>>) {}",
          "fn f(edit w: Result<ViewMut<u8>, bool>) {}",
          "interface I { edit fn n() }\nimpl I for Option<ViewMut<u8>> {\n    edit fn n() {}\n}"}) {
        const std::string message = said(wrapped);
        EXPECT_TRUE(message.contains("cannot be passed: use a `View`"))
            << wrapped << ": " << message;
        EXPECT_FALSE(message.contains("`edit")) << wrapped << ": " << message;
    }
}

TEST(AnalysisViewHeaders, NoFieldHoldsAView) {
    // Whether or not the struct is public, or used.
    for (const std::string_view word : {"", "pub "}) {
        for (const std::string_view type :
             {"View<u8>", "ViewMut<u8>", "str", "Option<View<u8>>", "Option<Option<str>>",
              "Result<View<u8>, Flat>", "View<str>", "View<ViewMut<u8>>",
              // Each of these has its report already, and gets no second one.
              "[View<u8>; 2]", "Buffer<str>", "Result<u8, View<u8>>"}) {
            const std::string text = std::format("{}struct H {{ v: {} }}", word, type);
            expect_cases({{.text = text, .expected = one("NX0208")}});
        }
        for (const std::string_view type : {"Pair<View<u8>, u8>", "Tag<str>"}) {
            const std::string text = std::format("{}struct H {{ v: {} }}", word, type);
            expect_cases({{.text = text, .expected = one("NX0602")}});
        }
        const std::string owners = std::format(
            "{}struct H {{ a: u8, v: Buffer<u8>, o: Owner, s: Option<String>, p: Pair<Owner, u8> }}",
            word);
        expect_cases({{.text = owners, .expected = {}}});
    }
    expect_cases({
        {.text = "struct H { pub v: View<u8> }", .expected = one("NX0208")},
        {.text = "struct Slice<T> { v: View<T> }", .expected = one("NX0208")},
        {.text = "type V = View<u8>\nstruct H { v: V }", .expected = one("NX0208", 2)},
        {.text = "struct H { v: str = \"a\" }", .expected = one("NX0208")},
        // Each field is judged, and reported at its name.
        {.text = "struct H {\n    a: View<u8>\n    n: u8\n    b:\n        str\n}",
         .expected = {{.code = "NX0208", .module = "main", .line = 2},
                      {.code = "NX0208", .module = "main", .line = 4}}},
    });
}

// The field is what is wrong, and not what names its struct.
TEST(AnalysisViewHeaders, AStructWithAViewFieldIsReportedAtTheFieldAlone) {
    for (const std::string_view field : {"head: View<u8>", "head: Option<View<u8>>", "head: str"}) {
        for (const std::string_view use :
             {"",
              "fn f(p: Parts) {}",
              "fn f(take p: Parts) {}",
              "fn f(edit p: Parts) {}",
              "fn f(p: Option<Parts>) {}",
              "fn f(p: Result<Parts, Flat>) {}",
              "fn f(p: View<Parts>) {}",
              "fn f(edit p: ViewMut<Parts>) {}",
              "fn f() -> Parts { return f() }",
              "fn f() -> Option<Parts> { return .none }",
              "fn f() throws(Parts) {}",
              "fn f() -> Result<u8, Parts> { return .ok(0) }",
              "fn f(a: [Parts; 2]) {}",
              "fn f(b: Buffer<Parts>) {}",
              "enum E { a(Parts) }",
              "struct H { p: Parts }",
              "pub struct H { p: Option<Parts> }",
              "struct H { p: Pair<Parts, u8> }",
              "fn f(x: Pair<Parts, u8>) {}",
              "fn f(x: Option<Tag<Parts>>) {}",
              "type P = [Parts; 2]",
              "interface I { fn n(p: Parts) -> Parts }",
              "interface I { fn n() }\nimpl I for Parts {\n    fn n() {}\n}",
              "interface I { edit fn n() }\nimpl I for Parts {\n    edit fn n() {}\n}"}) {
            const std::string text = std::format("struct Parts {{ {} }}\n{}", field, use);
            expect_cases({{.text = text, .expected = one("NX0208")}});
        }
        for (const std::string_view mode : {"", "edit ", "take ", "static "}) {
            const std::string text =
                std::format("struct H {{\n    {}\n    {}fn n() {{}}\n}}", field, mode);
            expect_cases({{.text = text, .expected = one("NX0208", 2)}});
        }
    }
    expect_cases({
        {.text = "fn f(o: Owner, p: Pair<Owner, u8>) {}", .expected = {}},
        {.text = "fn f() -> Option<View<u8>> { return .none }", .expected = {}},
        {.text = "struct H {\n    v: Buffer<u8>\n    edit fn n() {}\n}", .expected = {}},
        {.text = "interface I { fn n() }\nimpl I for Owner {\n    fn n() {}\n}", .expected = {}},
        // What is wrong with the use itself is still said.
        {.text = "struct Parts { head: View<u8> }\nfn f(edit s: str, p: Parts) {}",
         .expected = {{.code = "NX0208", .module = "main", .line = 1},
                      {.code = "NX0208", .module = "main", .line = 2}}},
    });
}

TEST(AnalysisViewHeaders, AnEditMethodOfAnImplHoldsNoView) {
    for (const std::string_view target :
         {"View<u8>", "str", "Option<View<u8>>", "Result<str, Flat>"}) {
        const std::string read =
            std::format("interface I {{ fn n() }}\nimpl I for {} {{\n    fn n() {{}}\n}}", target);
        const std::string take = std::format(
            "interface I {{ take fn n() }}\nimpl I for {} {{\n    take fn n() {{}}\n}}", target);
        const std::string edit = std::format(
            "interface I {{ edit fn n() }}\nimpl I for {} {{\n    edit fn n() {{}}\n}}", target);
        expect_cases({{.text = read, .expected = {}},
                      {.text = take, .expected = one("NX0208", 3)},
                      {.text = edit, .expected = one("NX0208", 3)}});
    }
    // A receiver that is a ViewMut, or holds one, has the rules of a parameter.
    for (const std::string_view target : {"ViewMut<u8>", "Option<ViewMut<u8>>"}) {
        for (const std::string_view mode : {"", "take "}) {
            const std::string text = std::format(
                "interface I {{ {0}fn n() }}\nimpl I for {1} {{\n    {0}fn n() {{}}\n}}", mode,
                target);
            expect_cases({{.text = text, .expected = one("NX0208", 3)}});
        }
    }
    expect_cases({
        {.text = "interface I { fn n() }\nimpl I for View<ViewMut<u8>> {\n    fn n() {}\n}",
         .expected = {}},
        {.text = "interface I { static fn n() }\nimpl I for ViewMut<u8> {\n    static fn n() {}\n}",
         .expected = {}},
        {.text = "interface I { take fn n() }\nimpl I for Buffer<u8> {\n    take fn n() {}\n}",
         .expected = {}},
        {.text = "interface I { edit fn n() }\nimpl I for ViewMut<u8> {\n    edit fn n() {}\n}",
         .expected = {}},
        {.text = "interface I { edit fn n() }\nimpl I for Buffer<u8> {\n    edit fn n() {}\n}",
         .expected = {}},
        // The target is what is wrong, once, and not each method of it.
        {.text = "interface I { edit fn n() }\nimpl I for [str; 2] {\n    edit fn n() {}\n}",
         .expected = one("NX0208", 2)},
    });
}

TEST(AnalysisViewHeaders, AnErrorTypeHoldsNoView) {
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = "fn f() throws(View<u8>) {}", .expected = held},
        {.text = "fn f() throws(Option<str>) {}", .expected = held},
        {.text = "fn f() throws(Flat) {}", .expected = {}},
        {.text = "fn f() -> Result<u8, View<u8>> { return .ok(0) }", .expected = held},
        {.text = "fn f() -> Result<View<u8>, Flat> { return .err(.a) }", .expected = {}},
        {.text = "fn f(r: Option<Result<u8, str>>) {}", .expected = held},
        {.text = "enum E { a(Result<u8, View<u8>>) }", .expected = held},
        {.text = "type R = Result<u8, View<u8>>", .expected = held},
        // The alias is what is wrong, not what names it.
        {.text = "type R = Result<u8, View<u8>>\nfn f() -> R { return .ok(0) }\nstruct H { r: R }",
         .expected = held},
    });
}

TEST(AnalysisViewHeaders, NoElementAndNoPayloadHoldsAView) {
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = "fn f(a: [View<u8>; 2]) {}", .expected = held},
        {.text = "fn f(a: Buffer<str>) {}", .expected = held},
        {.text = "fn f(edit a: Buffer<Option<str>>) {}", .expected = held},
        {.text = "fn f(a: View<[str; 2]>) {}", .expected = held},
        {.text = "fn f(edit a: View<[str; 2]>) {}", .expected = held},
        // One mistake, however deep, is one report.
        {.text = "fn f(a: [[[str; 2]; 2]; 2]) {}", .expected = held},
        {.text = R"(fn f() -> [str; 2] { return ["", ""] })", .expected = held},
        {.text = "enum E { a(View<u8>) }", .expected = held},
        {.text = "enum E { a(u8), b(u8, Option<str>) }", .expected = held},
        // The enum is what is wrong, not what names it.
        {.text = "enum E { a(View<u8>) }\nfn f(e: E) throws(E) {}", .expected = held},
        {.text = "enum E { a(Buffer<u8>), b(Owner) }", .expected = {}},
        {.text = "fn f(a: [[u8; 2]; 2], b: Buffer<Owner>) {}", .expected = {}},
        // A view of views is accepted (ADR 0019).
        {.text = "fn f(a: View<str>, b: View<View<u8>>, edit c: ViewMut<str>) {}", .expected = {}},
    });
}

TEST(AnalysisViewHeaders, ATypeArgumentWinsOverAHeldView) {
    expect_cases({
        {.text = "fn f(x: Pair<View<u8>, u8>) {}", .expected = one("NX0602")},
        {.text = "fn f(edit x: Tag<View<u8>>) {}", .expected = one("NX0602")},
        {.text = "fn f(x: Pair<[View<u8>; 2], u8>) {}", .expected = one("NX0602")},
        {.text = "fn f(x: Option<Pair<str, u8>>) {}", .expected = one("NX0602")},
        {.text = "type P = Pair<View<u8>, u8>\nfn f(edit x: P) {}", .expected = one("NX0602")},
        {.text = "fn f(x: Pair<Buffer<u8>, u8>) {}", .expected = {}},
    });
}

// Each at its own field.
TEST(AnalysisViewHeaders, AStructThatContainsItselfAndAViewIsReportedForBoth) {
    expect_cases({
        {.text = "struct S {\n    v: View<u8>\n    s: S\n}",
         .expected = {{.code = "NX0208", .module = "main", .line = 2},
                      {.code = "NX0401", .module = "main", .line = 3}}},
        {.text = "struct S { n: u8, s: S }", .expected = one("NX0401")},
    });
}

TEST(AnalysisViewHeaders, AViewMutResultNeedsAnEditOrigin) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f(edit b: Buffer<u8>) -> ViewMut<u8> { return b }", .expected = {}},
        {.text = "fn f(b: Buffer<u8>) -> ViewMut<u8> { return b }", .expected = origin},
        {.text = "fn f(take b: Buffer<u8>) -> ViewMut<u8> { return b }", .expected = origin},
        {.text = "fn f() -> ViewMut<u8> {\n    var a: [u8; 1] = [0]\n    return a\n}",
         .expected = origin},
        {.text = "fn f(edit n: u8) -> Option<ViewMut<u8>> { return .none }", .expected = origin},
        {.text = "fn f(b: Buffer<u8>) -> Option<ViewMut<u8>> { return .none }", .expected = origin},
        {.text = "fn f(b: Buffer<u8>) -> Result<ViewMut<u8>, Flat> { return .err(.a) }",
         .expected = origin},
        {.text = "fn f(b: Buffer<u8>) -> ViewMut<u8> throws(Flat) { throw .a }",
         .expected = origin},
        {.text = "fn f(edit b: Buffer<u8>) -> ViewMut<u8> throws(Flat) { throw .a }",
         .expected = {}},
        // A view of mutable views is a shared view.
        {.text = "fn f(b: Buffer<u8>) -> View<ViewMut<u8>> { return [] }", .expected = {}},
        {.text = "fn f(b: Buffer<u8>) -> View<u8> { return b }", .expected = {}},
        // The line that holds the arrow.
        {.text = "fn f(\n    b: Buffer<u8>,\n) ->\n    ViewMut<u8> { return b }",
         .expected = one("NX0206", 3)},
    });
}

TEST(AnalysisViewHeaders, FromOrTheOneEligibleParameterIsTheOrigin) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f(edit a: Buffer<u8>, b: str) -> ViewMut<u8> { return a }",
         .expected = origin},
        {.text = "fn f(edit a: Buffer<u8>, b: str) -> ViewMut<u8> from a { return a }",
         .expected = {}},
        {.text = "fn f(edit a: Buffer<u8>, b: Buffer<u8>) -> ViewMut<u8> from b { return b }",
         .expected = origin},
        {.text = "fn f(edit a: Buffer<u8>, take b: Buffer<u8>) -> ViewMut<u8> from b { return b }",
         .expected = origin},
        {.text = "fn f(edit a: Buffer<u8>) -> ViewMut<u8> from c { return a }", .expected = origin},
        {.text = "fn f(edit a: Buffer<u8>) -> ViewMut<u8> from self { return a }",
         .expected = origin},
        {.text = "fn f(edit a: Buffer<u8>, edit n: u8) -> ViewMut<u8> from n { return a }",
         .expected = origin},
        // Neither a scalar, a take parameter, a File nor a bare T is eligible beside the origin.
        {.text =
             "import std.fs.{File}\nfn f<T>(edit a: Owner, n: u8, take b: String, c: File, t: T)\n"
             "    -> ViewMut<u8> { return a.data }",
         .expected = {}},
        // A type argument counts where it is held by value.
        {.text = "fn f(edit a: Pair<u8, Buffer<u8>>) -> ViewMut<u8> { return a.b }",
         .expected = {}},
        {.text = "fn f(edit a: Buffer<u8>, b: Tag<Buffer<u8>>) -> ViewMut<u8> { return a }",
         .expected = {}},
        {.text =
             "fn f(edit a: Buffer<u8>, b: Pair<u8, Option<String>>) -> ViewMut<u8> { return a }",
         .expected = origin},
    });
}

TEST(AnalysisViewHeaders, AReceiverIsAnOrigin) {
    const auto method = [](std::string_view text) {
        return std::format("struct S {{\n    b: Buffer<u8>\n    {}\n}}", text);
    };
    const std::string edit = method("edit fn m() -> ViewMut<u8> { return b }");
    const std::string read = method("fn m() -> ViewMut<u8> { return b }");
    const std::string take = method("take fn m() -> ViewMut<u8> { return b }");
    const std::string fixed = method("static fn m() -> ViewMut<u8> from self { return none() }");
    const std::string both = method("edit fn m(x: str) -> ViewMut<u8> { return b }");
    const std::string named = method("edit fn m(x: str) -> ViewMut<u8> from self { return b }");
    const std::string other = method("fn m(edit x: Buffer<u8>) -> ViewMut<u8> from x { return x }");
    expect_cases({
        {.text = edit, .expected = {}},
        {.text = read, .expected = one("NX0206", 3)},
        {.text = take, .expected = one("NX0206", 3)},
        {.text = both, .expected = one("NX0206", 3)},
        {.text = named, .expected = {}},
        {.text = other, .expected = {}},
        {.text = "fn none(edit b: Buffer<u8>) -> ViewMut<u8> { return b }\n" + fixed,
         .expected = one("NX0206", 4)},
        // A receiver with nothing to view is not eligible.
        {.text = "struct N {\n    n: u8\n    edit fn m() -> ViewMut<u8> { return x() }\n}\n"
                 "fn x(edit b: Buffer<u8>) -> ViewMut<u8> { return b }",
         .expected = one("NX0206", 3)},
        {.text = "interface I { edit fn all() -> ViewMut<u8> }\nimpl I for Buffer<u8> {\n"
                 "    edit fn all() -> ViewMut<u8> { return self }\n}",
         .expected = {}},
    });
}

TEST(AnalysisViewHeaders, AnInterfaceSignatureIsAHeader) {
    const std::vector<Reported> origin = one("NX0206");
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = "interface I { edit fn all() -> ViewMut<u8> }", .expected = {}},
        {.text = "interface I { edit fn all() -> ViewMut<u8> from self }", .expected = {}},
        {.text = "interface I { fn all() -> ViewMut<u8> }", .expected = origin},
        {.text = "interface I { take fn all() -> ViewMut<u8> }", .expected = origin},
        {.text = "interface I { static fn all() -> ViewMut<u8> }", .expected = origin},
        {.text = "interface I { edit fn all(b: str) -> ViewMut<u8> }", .expected = origin},
        {.text = "interface I { fn all(edit b: Buffer<u8>) -> ViewMut<u8> from b }",
         .expected = {}},
        {.text = "interface I { fn all(edit b: View<u8>) }", .expected = held},
        {.text = "interface I { fn all() throws(str) }", .expected = held},
        {.text = "interface I { fn all() -> View<u8> throws(Flat) }", .expected = {}},
    });
}

TEST(AnalysisViewHeaders, ARejectedSignatureIsReportedAlone) {
    expect_cases({
        // One report for the signature, and no body.
        {.text = "fn f(edit s: View<u8>) -> ViewMut<u8> { return 1 }\nfn g() -> u8 { return true }",
         .expected = one("NX0208")},
        {.text = "fn f(b: Buffer<u8>) -> ViewMut<u8> { return 1 }\nfn g() -> u8 { return true }",
         .expected = one("NX0206")},
        {.text = "fn f(b: Buffer<u8>) -> ViewMut<u8> throws(str) {}", .expected = one("NX0208")},
    });
}

TEST(AnalysisViewHeaders, AWrittenLocalType) {
    const std::vector<Reported> held = one("NX0208", 2);
    expect_cases({
        {.text = "fn f() {\n    let r: Result<u8, View<u8>> = .ok(0)\n    _ = r\n}",
         .expected = held},
        {.text = "fn f(v: View<u8>) {\n    let a: [View<u8>; 1] = [v]\n}", .expected = held},
        {.text = "fn f() {\n    var a: Option<[str; 1]> = .none\n}", .expected = held},
        {.text =
             "fn f() {\n    let a: Result<View<u8>, Flat> = .err(.a)\n    let b: View<str> = []\n    _ = a\n}",
         .expected = {}},
        {.text = "fn f(v: View<u8>) {\n    let o: Option<View<u8>> = .some(v)\n}", .expected = {}},
        // In a test block, and in code that is not reached.
        {.text = "test \"t\" {\n    let r: Result<u8, View<u8>> = .ok(0)\n    _ = r\n}",
         .expected = held},
        {.text = "fn f() {\n    return\n    let r: Result<u8, str> = .ok(0)\n}",
         .expected = one("NX0208", 3)},
        // The body goes on being checked.
        {.text =
             "fn f() -> u8 {\n    let r: Result<u8, str> = .ok(0)\n    _ = r\n    return true\n}",
         .expected = {{.code = "NX0208", .module = "main", .line = 2},
                      {.code = "NX0504", .module = "main", .line = 4}}},
        {.text = "fn f() {\n    let x: Option<Pair<[str; 1], u8>> = .none\n}",
         .expected = one("NX0602", 2)},
    });
}

TEST(AnalysisViewHeaders, AConstIsNoArrayOfViews) {
    const std::vector<Reported> held = one("NX0208");
    expect_cases({
        {.text = R"(const a: [str; 2] = ["x", "y"])", .expected = held},
        {.text = R"(const a = ["x", "y"])", .expected = held},
        {.text = R"(const a = [["x"], ["y"]])", .expected = held},
        {.text = "fn f() {\n    const a: [str; 1] = [\"x\"]\n}", .expected = one("NX0208", 2)},
        {.text = "fn f() {\n    const a = [\"x\"]\n}", .expected = one("NX0208", 2)},
        {.text = "fn f() {\n    return\n    const a = [\"x\"]\n}", .expected = one("NX0208", 3)},
        {.text =
             "const a: str = \"ms\"\nconst b = \"s\"\nconst c = [1, 2]\nconst d: [u8; 1] = [1]\n"
             "fn f() {\n    const e = \"m\"\n    const g = [1]\n}",
         .expected = {}},
        // Typed early, for a length.
        {.text = "const a = [\"x\", \"y\"]\nfn f(b: [u8; a.len]) {}", .expected = held},
    });
}

TEST(AnalysisViewHeaders, EveryModuleIsJudgedAndAnAliasIsJudgedWhereItIsWritten) {
    const Typed typed =
        type_check({{.path = "main", .text = "import other.{Row}\nfn f(r: Row) {}\n"},
                    {.path = "other", .text = "pub type Row = [str; 2]\nfn g(edit s: str) {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0208", .module = "other", .line = 1},
                                     {.code = "NX0208", .module = "other", .line = 2}}));
}

// Each alias names the one before it twice, so the type has 2^60 parts and 61 that differ.
TEST(AnalysisViewHeaders, ATypeThatSharesItsPartsIsJudgedOnce) {
    const auto shared = [](std::string_view first) {
        std::string text = std::format("type A0 = {}\n", first);
        for (int level = 1; level <= 60; ++level) {
            text += std::format("type A{0} = Result<A{1}, A{1}>\n", level, level - 1);
        }
        return text + "fn f(edit a: A60) {}\n";
    };
    EXPECT_EQ(type_errors(shared("Buffer<u8>")), std::vector<Reported>{});
    // Only the first alias with a view in an error writes one: the others name it.
    EXPECT_EQ(type_errors(shared("View<u8>")), one("NX0208", 2));
}

// A struct holds no view through what is wrong already: an enum payload, or a type argument.
TEST(AnalysisViewHeaders, AStructThatHoldsWhatIsReportedIsNotReportedForIt) {
    for (const std::string_view wrong : {"View<u8>", "Option<str>"}) {
        for (const std::string_view use :
             {"fn f(h: H) {}", "fn f(edit h: H) {}", "fn f() -> Option<H> { return .none }",
              "fn f() throws(H) {}", "fn f(r: Result<u8, H>) {}", "struct G { h: H }",
              "pub struct G { h: H }", "fn f(a: [H; 2]) {}", "enum F { a(H) }",
              "impl I for H {\n    fn n() {}\n}"}) {
            const std::string text =
                std::format("enum E {{ a({}) }}\nstruct H {{ e: E }}\ninterface I {{ fn n() }}\n{}",
                            wrong, use);
            expect_cases({{.text = text, .expected = one("NX0208")}});
        }
    }
    expect_cases({
        {.text = "enum E { a(View<u8>) }\nstruct H {\n    e: E\n    fn n() {}\n}",
         .expected = one("NX0208")},
        {.text = "struct H { p: Pair<View<u8>, u8> }\nfn f(h: H) {}", .expected = one("NX0602")},
        // One that holds a view of its own too is reported for that.
        {.text = "enum E { a(View<u8>) }\nstruct H { e: E, v: str }\nfn f(h: H) {}",
         .expected = {{.code = "NX0208", .module = "main", .line = 1},
                      {.code = "NX0208", .module = "main", .line = 2}}},
        {.text = "struct Slice<T> { v: View<T> }\nfn f(s: Slice<u8>) {}",
         .expected = one("NX0208")},
    });
}

}  // namespace
