// Views in declarations and written types (slice 8, ADR 0017, ADR 0019 and ADR 0022): NX0208 where
// a view may not be, NX0206 for an origin that is missing or wrong, and the origins. Each rejection
// stands beside the nearest form that is accepted.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;

constexpr std::string_view kTypes{"struct Owner { data: Vec<u8> }\n"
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
        {.text = "fn f(edit s: Owner, edit b: Vec<u8>, edit a: [u8; 2]) {}", .expected = {}},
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
                 "        take b: Option<Vec<u8>>) {}",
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
          "fn f(edit w: Result<ViewMut<u8>, bool>) {}"}) {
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
              "[View<u8>; 2]", "Vec<str>", "Result<u8, View<u8>>"}) {
            const std::string text = std::format("{}struct H {{ v: {} }}", word, type);
            expect_cases({{.text = text, .expected = one("NX0208")}});
        }
        for (const std::string_view type : {"Pair<View<u8>, u8>", "Tag<str>"}) {
            const std::string text = std::format("{}struct H {{ v: {} }}", word, type);
            expect_cases({{.text = text, .expected = one("NX0602")}});
        }
        const std::string owners = std::format(
            "{}struct H {{ a: u8, v: Vec<u8>, o: Owner, s: Option<String>, p: Pair<Owner, u8> }}",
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
              "fn f(b: Vec<Parts>) {}",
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
        {.text = "struct H {\n    v: Vec<u8>\n    edit fn n() {}\n}", .expected = {}},
        {.text = "interface I { fn n() }\nimpl I for Owner {\n    fn n() {}\n}", .expected = {}},
        // What is wrong with the use itself is still said.
        {.text = "struct Parts { head: View<u8> }\nfn f(edit s: str, p: Parts) {}",
         .expected = {{.code = "NX0208", .module = "main", .line = 1},
                      {.code = "NX0208", .module = "main", .line = 2}}},
    });
}

TEST(AnalysisViewHeaders, AnEditMethodOfAnImplHoldsNoView) {
    // A receiver that is a str has the rules of a parameter: it is the one view that an impl has.
    expect_cases({
        {.text = "interface I { fn n() }\nimpl I for str {\n    fn n() {}\n}", .expected = {}},
        {.text = "interface I { static fn n() }\nimpl I for str {\n    static fn n() {}\n}",
         .expected = {}},
        {.text = "interface I { take fn n() }\nimpl I for str {\n    take fn n() {}\n}",
         .expected = one("NX0208", 3)},
        {.text = "interface I { edit fn n() }\nimpl I for str {\n    edit fn n() {}\n}",
         .expected = one("NX0208", 3)},
        // A target that no impl has is what is wrong, once, and not each method of it.
        {.text = "interface I { take fn n() }\nimpl I for View<u8> {\n    take fn n() {}\n}",
         .expected = one("NX0606", 2)},
        {.text =
             "interface I { edit fn n() }\nimpl I for Result<str, Flat> {\n    edit fn n() {}\n}",
         .expected = one("NX0606", 2)},
        {.text = "interface I { edit fn n() }\nimpl I for ViewMut<u8> {\n    edit fn n() {}\n}",
         .expected = one("NX0606", 2)},
        {.text = "interface I { take fn n() }\nimpl I for Option<ViewMut<u8>> {\n"
                 "    take fn n() {}\n}",
         .expected = one("NX0606", 2)},
        {.text = "interface I { edit fn n() }\nimpl I for [str; 2] {\n    edit fn n() {}\n}",
         .expected = one("NX0606", 2)},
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
        {.text = "fn f(a: Vec<str>) {}", .expected = held},
        {.text = "fn f(edit a: Vec<Option<str>>) {}", .expected = held},
        {.text = "fn f(a: View<[str; 2]>) {}", .expected = held},
        {.text = "fn f(edit a: View<[str; 2]>) {}", .expected = held},
        // One mistake, however deep, is one report.
        {.text = "fn f(a: [[[str; 2]; 2]; 2]) {}", .expected = held},
        {.text = R"(fn f() -> [str; 2] { return ["", ""] })", .expected = held},
        {.text = "enum E { a(View<u8>) }", .expected = held},
        {.text = "enum E { a(u8), b(u8, Option<str>) }", .expected = held},
        // The enum is what is wrong, not what names it.
        {.text = "enum E { a(View<u8>) }\nfn f(e: E) throws(E) {}", .expected = held},
        {.text = "enum E { a(Vec<u8>), b(Owner) }", .expected = {}},
        {.text = "fn f(a: [[u8; 2]; 2], b: Vec<Owner>) {}", .expected = {}},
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
        {.text = "fn f(x: Pair<Vec<u8>, u8>) {}", .expected = {}},
    });
}

// ADR 0050, row 10: an allocator, or a Copy type that holds one, is a type argument of `Option` and
// `Result` alone. No struct is Copy, so one that holds an allocator is any other argument.
TEST(AnalysisViewHeaders, AnAllocatorIsNoTypeArgument) {
    const std::vector<Reported> refused = one("NX0602");
    for (const std::string_view argument :
         {"Allocator", "Option<Allocator>", "Option<Option<Allocator>>", "Result<Allocator, Flat>",
          "Result<u8, Allocator>"}) {
        for (const std::string_view target : {"Vec<{}>", "View<{}>", "Tag<{}>", "Pair<u8, {}>"}) {
            const std::string type = std::vformat(target, std::make_format_args(argument));
            expect_cases({{.text = std::format("fn f(x: {}) {{}}", type), .expected = refused}});
        }
        expect_cases({{.text = std::format("fn f(edit x: ViewMut<{}>) {{}}", argument),
                       .expected = refused}});
    }
    expect_cases({
        {.text = "type A = Allocator\nfn f(x: Vec<A>) {}", .expected = one("NX0602", 2)},
        {.text = "type V = Vec<Allocator>\nfn f(x: V) {}", .expected = refused},
        // One mistake, however deep, is one report.
        {.text = "fn f(x: Vec<Vec<Allocator>>) {}", .expected = refused},
        {.text = "struct H { v: Vec<Allocator> }", .expected = refused},
        {.text = "enum E { a(Vec<Allocator>) }", .expected = refused},
        // A type parameter may be bound to a Copy type, so it does not make the argument one that
        // is not Copy.
        {.text = "struct S<T> { v: Vec<Result<T, Allocator>> }\nfn f(x: S<u8>) {}",
         .expected = refused},
        {.text = "struct S<T> { v: Vec<Result<Allocator, T>> }", .expected = refused},
        {.text = "fn f<T>(x: Tag<Option<Result<T, Allocator>>>) {}", .expected = refused},
        {.text = "struct S<T> { v: Vec<Result<Vec<T>, Allocator>>, w: Vec<Option<T>> }",
         .expected = {}},
        {.text = "fn f() {\n    let x: Option<Vec<Allocator>> = .none\n}",
         .expected = one("NX0602", 2)},
        {.text = "struct Held { mem: Allocator }\n"
                 "fn f(a: Vec<Held>, b: View<Held>, c: Tag<Held>, d: Option<Allocator>,\n"
                 "     e: Result<Allocator, Flat>, f: [Allocator; 2], g: Vec<Vec<u8>>,\n"
                 "     h: Vec<Result<Allocator, Held>>, i: Tag<[Allocator; 2]>) {}",
         .expected = {}},
    });
}

// The same where nothing writes the argument.
TEST(AnalysisViewHeaders, AnInferredAllocatorIsNoTypeArgument) {
    const std::vector<Reported> refused = one("NX0602", 2);
    expect_cases({
        {.text = "fn g<T>(x: T) {}\nfn f(a: Allocator) { g(a) }", .expected = refused},
        {.text = "fn g<T>(x: T) {}\nfn f(a: Option<Allocator>) { g(a) }", .expected = refused},
        {.text = "struct B<T> { item: T }\nfn f(a: Allocator) { let b = B { item: a } }",
         .expected = refused},
        {.text = "enum M<T> { one(T) }\nfn f(a: Allocator) { let m = M.one(a) }",
         .expected = refused},
        {.text = "\nfn f(a: [Allocator; 2]) { let v = a[..] }", .expected = refused},
        {.text = "\nfn f(a: [Option<Allocator>; 2]) { let v = a[0..1] }", .expected = refused},
        {.text = "fn g<T>(x: View<T>) {}\nfn f(a: [Allocator; 2]) { g(a) }", .expected = refused},
        {.text = "struct Held { mem: Allocator }\nfn g<T>(x: T) {}\n"
                 "fn f(a: [Held; 2], take h: Held, o: Option<Allocator>) {\n"
                 "    let v = a[..]\n    g(h)\n}",
         .expected = {}},
    });
}

// ADR 0050, row 6: what `from` may name on a result that holds an owner, a `take` parameter too.
TEST(AnalysisViewHeaders, AnOwnerResultMayNameItsProvider) {
    constexpr std::string_view kHeld{"struct Held { mem: Allocator }\n"};
    for (const std::string_view signature :
         {"fn f(m: Allocator) -> Allocator from m", "fn f(m: Allocator) -> Vec<u8> from m",
          "fn f(m: Allocator) -> Option<Allocator> from m",
          "fn f(m: Allocator) -> Result<Vec<u8>, Flat> from m", "fn f(m: Allocator) -> Held from m",
          "fn f(m: Allocator) -> [Vec<u8>; 2] from m",
          "fn f(m: Allocator) -> Pair<Vec<u8>, u8> from m",
          "fn f(m: Option<Allocator>) -> Vec<u8> from m", "fn f(h: Held) -> Allocator from h",
          "fn f(take v: Vec<u8>) -> Vec<u8> from v", "fn f(edit v: Vec<u8>) -> String from v",
          "fn f(take s: String) -> String from s", "fn f(take o: Owner) -> Option<Vec<u8>> from o",
          "fn f<T>(x: T) -> Vec<u8> from x", "fn f<T>(take a: [T; 2]) -> Vec<u8> from a",
          "fn f(n: u8) -> Vec<u8> from static",
          "fn f(a: Allocator, b: Allocator) -> Vec<u8> from a",
          "fn f(a: Allocator, b: Allocator) -> Vec<u8> from static"}) {
        const std::string text = std::format("{}{} {{ return f() }}", kHeld, signature);
        std::vector<Reported> found = type_errors(std::format("{}{}", kTypes, text));
        // The body does not matter here: the call of it has too few arguments.
        std::erase_if(found, [](const Reported& each) { return each.code == "NX0401"; });
        EXPECT_EQ(found, std::vector<Reported>{}) << signature;
    }
    expect_cases({
        {.text = "struct H {\n    mem: Allocator\n"
                 "    fn mem_of() -> Allocator from self { return self.mem }\n}",
         .expected = {}},
        {.text = "interface I { take fn n() -> Vec<u8> from self }", .expected = {}},
        {.text = "fn f(m: Allocator) -> Vec<u8> from m throws(Flat) { throw .a }", .expected = {}},
    });
}

TEST(AnalysisViewHeaders, AnOwnerResultNamesNothingElse) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f(n: u8) -> Vec<u8> from n { return f(n) }", .expected = origin},
        {.text = "fn f(v: View<u8>) -> Vec<u8> from v { return f(v) }", .expected = origin},
        {.text = "fn f(m: Allocator) -> Vec<u8> from other { return f(m) }", .expected = origin},
        {.text = "fn f(m: Allocator) -> Vec<u8> from self { return f(m) }", .expected = origin},
        {.text = "struct H {\n    static fn n() -> Vec<u8> from self { return H.n() }\n}",
         .expected = one("NX0206", 2)},
        {.text = "import std.fs.{File}\nfn f(x: File) -> Vec<u8> from x { return f(x) }",
         .expected = one("NX0206", 2)},
        // A File holds no owner in this sense.
        {.text = "import std.fs.{File}\nfn f(m: Allocator) -> File from m { return f(m) }",
         .expected = one("NX0206", 2)},
    });
}

// ADR 0050, row 8: with two or more allocators, the signature says which one.
TEST(AnalysisViewHeaders, TwoAllocatorsAndAnOwnerResultNeedFrom) {
    const std::vector<Reported> origin = one("NX0206");
    for (const std::string_view result :
         {"Allocator", "Vec<u8>", "Option<Allocator>", "Result<Vec<u8>, Flat>", "String",
          "[Vec<u8>; 2]", "Owner"}) {
        const std::string text =
            std::format("fn f(a: Allocator, take b: Allocator) -> {} {{ return f(a, b) }}", result);
        expect_cases({{.text = text, .expected = origin}});
    }
    expect_cases({
        {.text = "interface I { fn n(a: Allocator, b: Allocator) -> Vec<u8> }", .expected = origin},
        // One allocator is the one, and without an owner result nothing is asked.
        {.text = "fn f(a: Allocator) -> Vec<u8> { return f(a) }", .expected = {}},
        {.text = "fn f(a: Allocator, v: Vec<u8>) -> Vec<u8> { return f(a, v) }", .expected = {}},
        {.text = "fn f(a: Allocator, b: Allocator) -> u8 { return 0 }", .expected = {}},
        {.text = "fn f(a: Allocator, b: Allocator) {}", .expected = {}},
    });
}

// ADR 0050, row 7: the clause is checked in the signature and says nothing to a caller.
TEST(AnalysisViewHeaders, FromOnAnOwnerResultIsNoLoanAndNoRuleOfConformance) {
    const std::string_view text{
        "fn pass(v: Vec<u8>, take w: Vec<u8>) -> Vec<u8> from v { return w }\n"
        "fn pick(a: Allocator, b: Allocator) -> Allocator from static { return a }\n"
        "fn use(edit v: Vec<u8>, take w: Vec<u8>) -> usize {\n"
        "    let made = pass(v, take w)\n"
        "    v.clear()\n"
        "    return made.len\n"
        "}\n"
        "interface I { fn n(a: Allocator) -> Vec<u8> from a }\n"
        "impl I for Owner {\n    fn n(a: Allocator) -> Vec<u8> { return self.n(a) }\n}"};
    const Typed typed = type_check({{.path = "main", .text = std::format("{}{}", kTypes, text)}});
    EXPECT_TRUE(typed.analysis.diagnostics.empty());
    EXPECT_TRUE(typed.analysis.origins.empty());
    EXPECT_TRUE(std::ranges::none_of(typed.analysis.static_results, std::identity{}));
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
        {.text = "fn f(edit b: Vec<u8>) -> ViewMut<u8> { return b }", .expected = {}},
        {.text = "fn f(b: Vec<u8>) -> ViewMut<u8> { return b }", .expected = origin},
        {.text = "fn f(take b: Vec<u8>) -> ViewMut<u8> { return b }", .expected = origin},
        {.text = "fn f() -> ViewMut<u8> {\n    var a: [u8; 1] = [0]\n    return a\n}",
         .expected = origin},
        {.text = "fn f(edit n: u8) -> Option<ViewMut<u8>> { return .none }", .expected = origin},
        {.text = "fn f(b: Vec<u8>) -> Option<ViewMut<u8>> { return .none }", .expected = origin},
        {.text = "fn f(b: Vec<u8>) -> Result<ViewMut<u8>, Flat> { return .err(.a) }",
         .expected = origin},
        {.text = "fn f(b: Vec<u8>) -> ViewMut<u8> throws(Flat) { throw .a }", .expected = origin},
        {.text = "fn f(edit b: Vec<u8>) -> ViewMut<u8> throws(Flat) { throw .a }", .expected = {}},
        // A view of mutable views is a shared view.
        {.text = "fn f(b: Vec<u8>) -> View<ViewMut<u8>> { return [] }", .expected = {}},
        {.text = "fn f(b: Vec<u8>) -> View<u8> { return b }", .expected = {}},
        // The line that holds the arrow.
        {.text = "fn f(\n    b: Vec<u8>,\n) ->\n    ViewMut<u8> { return b }",
         .expected = one("NX0206", 3)},
    });
}

TEST(AnalysisViewHeaders, FromOrTheOneEligibleParameterIsTheOrigin) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f(edit a: Vec<u8>, b: str) -> ViewMut<u8> { return a }", .expected = origin},
        {.text = "fn f(edit a: Vec<u8>, b: str) -> ViewMut<u8> from a { return a }",
         .expected = {}},
        {.text = "fn f(edit a: Vec<u8>, b: Vec<u8>) -> ViewMut<u8> from b { return b }",
         .expected = origin},
        {.text = "fn f(edit a: Vec<u8>, take b: Vec<u8>) -> ViewMut<u8> from b { return b }",
         .expected = origin},
        {.text = "fn f(edit a: Vec<u8>) -> ViewMut<u8> from c { return a }", .expected = origin},
        {.text = "fn f(edit a: Vec<u8>) -> ViewMut<u8> from self { return a }", .expected = origin},
        {.text = "fn f(edit a: Vec<u8>, edit n: u8) -> ViewMut<u8> from n { return a }",
         .expected = origin},
        // Neither a scalar, a take parameter, a File nor a bare T is inferred beside the origin.
        {.text =
             "import std.fs.{File}\nfn f<T>(edit a: Vec<u8>, n: u8, take b: String, c: File, t: T)\n"
             "    -> ViewMut<u8> { return a }",
         .expected = {}},
        // Nor is a struct, whatever it holds: alone it leaves no origin, and `from` has to name it.
        {.text = "fn f(edit a: Vec<u8>, b: Pair<u8, String>) -> ViewMut<u8> { return a }",
         .expected = {}},
        {.text = "fn f(edit o: Owner) -> ViewMut<u8> { return o.data }", .expected = origin},
        {.text = "fn f(edit o: Owner) -> ViewMut<u8> from o { return o.data }", .expected = {}},
    });
}

// `from static` names no parameter, so it needs none and takes any number (ADR 0038). Static data
// is never edited, and a result with no view borrows nothing to say so of.
TEST(AnalysisViewHeaders, FromStaticNamesNoParameter) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f() -> str from static { return \"\" }", .expected = {}},
        {.text = "fn f(a: View<u8>, b: View<u8>) -> View<u8> from static { return [] }",
         .expected = {}},
        {.text = "fn f(take p: Vec<u8>, n: u8) -> Option<str> from static { return .none }",
         .expected = {}},
        {.text = "interface I { static fn s() -> str from static }", .expected = {}},
        {.text = "fn f() -> u8 from static { return 0 }", .expected = origin},
        {.text = "fn f() -> ViewMut<u8> from static { return f() }", .expected = origin},
        {.text = "fn f(edit b: Vec<u8>) -> Option<ViewMut<u8>> from static { return .none }",
         .expected = origin},
    });
}

TEST(AnalysisViewHeaders, AReceiverIsAnOrigin) {
    const auto method = [](std::string_view text) {
        return std::format("struct S {{\n    b: Vec<u8>\n    {}\n}}", text);
    };
    const std::string edit = method("edit fn m() -> ViewMut<u8> { return b }");
    const std::string read = method("fn m() -> ViewMut<u8> { return b }");
    const std::string take = method("take fn m() -> ViewMut<u8> { return b }");
    const std::string fixed = method("static fn m() -> ViewMut<u8> from self { return none() }");
    const std::string both = method("edit fn m(x: str) -> ViewMut<u8> { return b }");
    const std::string named = method("edit fn m(x: str) -> ViewMut<u8> from self { return b }");
    const std::string other = method("fn m(edit x: Vec<u8>) -> ViewMut<u8> from x { return x }");
    expect_cases({
        {.text = edit, .expected = {}},
        {.text = read, .expected = one("NX0206", 3)},
        {.text = take, .expected = one("NX0206", 3)},
        {.text = both, .expected = one("NX0206", 3)},
        {.text = named, .expected = {}},
        {.text = other, .expected = {}},
        {.text = "fn none(edit b: Vec<u8>) -> ViewMut<u8> { return b }\n" + fixed,
         .expected = one("NX0206", 4)},
        // A receiver with nothing to view is not eligible.
        {.text = "struct N {\n    n: u8\n    edit fn m() -> ViewMut<u8> { return x() }\n}\n"
                 "fn x(edit b: Vec<u8>) -> ViewMut<u8> { return b }",
         .expected = one("NX0206", 3)},
        {.text = "interface I { edit fn all() -> ViewMut<u8> }\nimpl I for String {\n"
                 "    edit fn all() -> ViewMut<u8> { return self.all() }\n}",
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
        {.text = "interface I { fn all(edit b: Vec<u8>) -> ViewMut<u8> from b }", .expected = {}},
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
        {.text = "fn f(b: Vec<u8>) -> ViewMut<u8> { return 1 }\nfn g() -> u8 { return true }",
         .expected = one("NX0206")},
        {.text = "fn f(b: Vec<u8>) -> ViewMut<u8> throws(str) {}", .expected = one("NX0208")},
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
    EXPECT_EQ(type_errors(shared("Vec<u8>")), std::vector<Reported>{});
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

// ----- The origin of a signature (slice 8, part 3) -----

// The origins that the analysis records, in the order of the symbols: "f: 1" for a parameter by its
// position, "f: self" for the receiver. Every signature that is missing has none.
[[nodiscard]] std::vector<std::string> origins_of(const Typed& typed) {
    std::vector<std::string> all;
    for (const auto& [symbol, origin] : typed.analysis.origins) {
        const std::string_view name = nex::names::symbol(typed.checked.resolution, symbol).name;
        all.push_back(origin.self ? std::format("{}: self", name)
                                  : std::format("{}: {}", name, origin.parameter));
    }
    return all;
}

// A text after kTypes that has no error, and its origins.
struct Origins {
    std::string_view text;
    std::vector<std::string> expected;
};

void expect_origins(const std::vector<Origins>& cases) {
    for (const auto& [text, expected] : cases) {
        SCOPED_TRACE(text);
        const Typed typed =
            type_check({{.path = "main", .text = std::format("{}{}", kTypes, text)}});
        EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
                  std::vector<Reported>{});
        EXPECT_EQ(origins_of(typed), expected);
    }
}

TEST(AnalysisViewHeaders, TheOneParameterThatVisiblyHoldsDataIsTheOrigin) {
    expect_origins({
        {.text = "fn f(v: View<u8>) -> View<u8> { return v }", .expected = {"f: 0"}},
        {.text = "fn f(n: u8, s: str) -> str { return s }", .expected = {"f: 1"}},
        {.text = "fn f(edit w: ViewMut<u8>) -> ViewMut<u8> { return w }", .expected = {"f: 0"}},
        {.text = "fn f(a: [u8; 2]) -> View<u8> { return a }", .expected = {"f: 0"}},
        {.text = "fn f(edit b: Vec<u8>) -> View<u8> { return b }", .expected = {"f: 0"}},
        {.text = "fn f(s: String) -> str { return \"\" }", .expected = {"f: 0"}},
        {.text = "fn f(o: Option<Vec<u8>>) -> View<u8> { return [] }", .expected = {"f: 0"}},
        {.text = "fn f(o: Option<Option<str>>) -> str { return \"\" }", .expected = {"f: 0"}},
        {.text = "fn f(r: Result<View<u8>, Flat>) -> View<u8> { return [] }", .expected = {"f: 0"}},
        {.text = "type V = Option<View<u8>>\nfn f(v: V) -> View<u8> { return [] }",
         .expected = {"f: 0"}},
        // Every shape of a result with a view in it.
        {.text = "type S = str\nfn f(v: str) -> S { return v }", .expected = {"f: 0"}},
        {.text = "fn f(v: View<u8>) -> Option<View<u8>> { return .some(v) }", .expected = {"f: 0"}},
        {.text = "fn f(v: View<u8>) -> Result<View<u8>, Flat> { return .ok(v) }",
         .expected = {"f: 0"}},
        {.text = "fn f(v: View<u8>) -> View<u8> throws(Flat) { return v }", .expected = {"f: 0"}},
        // The type says nothing about views, so nothing is borrowed.
        {.text = "fn f(v: View<u8>) -> usize { return v.len }", .expected = {}},
        {.text = "fn f(v: View<u8>) {}", .expected = {}},
    });
}

// What a struct holds is not visible, so a private field cannot change what a signature means.
TEST(AnalysisViewHeaders, WhatDoesNotVisiblyHoldDataIsNotInferred) {
    expect_origins({
        {.text = "fn f(o: Owner) -> View<u8> { return [] }", .expected = {}},
        {.text = "fn f(p: Pair<u8, Vec<u8>>) -> View<u8> { return [] }", .expected = {}},
        {.text = "fn f(o: Option<Owner>) -> View<u8> { return [] }", .expected = {}},
        {.text = "fn f(o: Owner, v: View<u8>) -> View<u8> { return v }", .expected = {"f: 1"}},
        {.text = "fn f(v: View<u8>, edit o: Owner) -> View<u8> { return v }", .expected = {"f: 0"}},
        // The error of a Result does not count.
        {.text = "fn f(r: Result<u8, Vec<u8>>, v: View<u8>) -> View<u8> { return v }",
         .expected = {"f: 1"}},
        {.text = "fn f<T>(t: T, o: Option<T>, v: View<u8>) -> View<u8> { return v }",
         .expected = {"f: 2"}},
        {.text = "fn f<T>(t: T) -> str { return \"\" }", .expected = {}},
        {.text = "fn f(take b: Vec<u8>) -> View<u8> { return [] }", .expected = {}},
        {.text = "fn f(n: u8, e: Flat) -> str { return \"\" }", .expected = {}},
        {.text = "fn f() -> str { return \"\" }", .expected = {}},
    });
}

TEST(AnalysisViewHeaders, TwoParametersThatVisiblyHoldDataNeedFrom) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f(a: View<u8>, b: View<u8>) -> View<u8> { return a }", .expected = origin},
        {.text = "fn f(a: str, b: [u8; 2]) -> Option<str> { return .some(a) }", .expected = origin},
        {.text = "fn f(a: String, n: u8, b: Vec<u8>) -> str throws(Flat) { return \"\" }",
         .expected = origin},
        {.text = "fn f(a: Option<str>, b: Result<Vec<u8>, Flat>) -> str { return \"\" }",
         .expected = origin},
        // A result without a view has no origin to choose.
        {.text = "fn f(a: View<u8>, b: View<u8>) -> usize { return a.len }", .expected = {}},
        // The line that holds the arrow, and no body.
        {.text = "fn f(\n    a: str,\n    b: str,\n) ->\n    str { return 1 }",
         .expected = one("NX0206", 4)},
    });
    expect_origins({
        {.text = "fn f(a: View<u8>, b: View<u8>) -> View<u8> from a { return a }",
         .expected = {"f: 0"}},
        {.text = "fn f(a: View<u8>, b: View<u8>) -> View<u8> from b { return b }",
         .expected = {"f: 1"}},
    });
}

TEST(AnalysisViewHeaders, FromNamesAnyReadOrEditParameterWithStorage) {
    const std::vector<Reported> origin = one("NX0206");
    expect_origins({
        {.text = "fn f(o: Owner) -> View<u8> from o { return o.data }", .expected = {"f: 0"}},
        {.text = "fn f(edit o: Owner) -> ViewMut<u8> from o { return o.data }",
         .expected = {"f: 0"}},
        {.text = "fn f(v: View<u8>, o: Owner) -> View<u8> from o { return o.data }",
         .expected = {"f: 1"}},
        {.text = "fn f(p: Pair<u8, Vec<u8>>) -> View<u8> from p { return p.b }",
         .expected = {"f: 0"}},
        {.text = "fn f(o: Option<Owner>) -> View<u8> from o { return [] }", .expected = {"f: 0"}},
        {.text = "fn f(r: Result<u8, Owner>) -> View<u8> from r { return [] }",
         .expected = {"f: 0"}},
    });
    expect_cases({
        {.text = "fn f(take b: Vec<u8>) -> View<u8> from b { return [] }", .expected = origin},
        {.text = "fn f(take o: Owner, v: View<u8>) -> View<u8> from o { return v }",
         .expected = origin},
        {.text = "fn f(n: usize) -> View<u8> from n { return [] }", .expected = origin},
        {.text = "fn f(n: usize, v: View<u8>) -> View<u8> from n { return v }", .expected = origin},
        {.text = "fn f(e: Flat) -> str from e { return \"\" }", .expected = origin},
        {.text = "fn f(t: Tag<Vec<u8>>) -> View<u8> from t { return [] }", .expected = origin},
        {.text = "fn f<T>(take t: T) -> View<u8> from t { return [] }", .expected = origin},
        {.text = "fn f<T>(t: T, m: Tag<T>) -> View<u8> from m { return [] }", .expected = origin},
        {.text = "fn f(v: View<u8>) -> View<u8> from other { return v }", .expected = origin},
        {.text = "fn f(v: View<u8>) -> View<u8> from self { return v }", .expected = origin},
        {.text = "fn f() -> str from self { return \"\" }", .expected = origin},
    });
}

// Only what the use gives for T says whether it has storage, so `from` may name one that is held by
// value. It is never a reason to infer an origin.
TEST(AnalysisViewHeaders, FromNamesWhatHoldsATypeParameterByValue) {
    expect_origins({
        {.text = "fn f<T>(t: T) -> View<u8> from t { return [] }", .expected = {"f: 0"}},
        {.text = "fn f<T>(v: View<u8>, t: Option<T>) -> View<u8> from t { return [] }",
         .expected = {"f: 1"}},
        {.text = "fn f<T>(t: T, p: Pair<u8, T>) -> View<u8> from p { return [] }",
         .expected = {"f: 1"}},
        {.text = "fn f<T>(edit t: T) -> ViewMut<u8> from t { return f(t) }", .expected = {"f: 0"}},
        {.text = "fn f<T>(t: T) -> View<u8> { return [] }", .expected = {}},
        {.text = "struct Box<T> {\n    value: T\n    fn m() -> View<u8> from self { return [] }\n}",
         .expected = {"m: self"}},
        {.text = "struct Box<T> {\n    value: T\n    fn m() -> View<u8> { return [] }\n}",
         .expected = {}},
        // The receiver is not inferred, so it is no second choice beside a parameter that is.
        {.text = "struct Box<T> {\n    value: T\n    fn m(s: str) -> str { return s }\n}",
         .expected = {"m: 0"}},
        {.text =
             "struct Box<T> {\n    value: T\n    fn m(s: str) -> str from self { return \"\" }\n}",
         .expected = {"m: self"}},
    });
    expect_cases({
        {.text = "fn f<T>(edit t: T) -> ViewMut<u8> { return f(t) }", .expected = one("NX0206")},
        {.text = "fn f<T>(t: T) -> ViewMut<u8> from t { return f(t) }", .expected = one("NX0206")},
        {.text =
             "struct Box<T> {\n    value: T\n    take fn m() -> str from self { return \"\" }\n}",
         .expected = one("NX0206", 3)},
        {.text =
             "struct Tagged<T> {\n    n: Tag<T>\n    fn m() -> str from self { return \"\" }\n}",
         .expected = one("NX0206", 3)},
    });
}

TEST(AnalysisViewHeaders, FromNeedsAViewInTheResult) {
    const std::vector<Reported> origin = one("NX0206");
    expect_cases({
        {.text = "fn f(v: View<u8>) -> usize from v { return v.len }", .expected = origin},
        {.text = "fn f(v: View<u8>) -> Option<u8> from v throws(Flat) { return .none }",
         .expected = origin},
        {.text = "fn f(v: View<u8>) -> usize from other { return v.len }", .expected = origin},
        {.text = "fn f<T>(b: Vec<T>, take t: T) -> T from b { return t }", .expected = origin},
        {.text = "interface I { fn n() -> u8 from self }", .expected = origin},
    });
}

// The struct or enum is what is wrong, not the `from` of a result that it is in.
TEST(AnalysisViewHeaders, FromOnAResultThatHoldsAReportedViewIsNotReported) {
    for (const std::string_view declared :
         {"struct H { v: str }", "struct H { v: Option<View<u8>> }", "enum H { a(View<u8>) }",
          "struct H { v: Vec<str> }", "struct Slice<T> { v: View<T> }\nstruct H { v: Slice<u8> }",
          "enum E { a(str) }\nstruct H { e: Option<E> }"}) {
        for (const std::string_view result :
             {"H", "Option<H>", "Result<H, Flat>", "Pair<H, u8>", "Vec<H>", "[H; 2]"}) {
            const std::string text =
                std::format("{}\nfn f(s: str) -> {} from s {{ return f(s) }}", declared, result);
            expect_cases({{.text = text, .expected = one("NX0208")}});
        }
    }
    // One that is right says nothing for `from`, beside a wrong one or not.
    expect_cases({
        {.text = "struct H { v: str }\nfn f(s: str) -> Owner from s { return f(s) }",
         .expected = {{.code = "NX0208", .module = "main", .line = 1},
                      {.code = "NX0206", .module = "main", .line = 2}}},
        {.text = "fn f(s: str) -> Option<Owner> from s { return .none }",
         .expected = one("NX0206")},
    });
}

TEST(AnalysisViewHeaders, AReceiverWithStorageIsInferredAndNamed) {
    const auto method = [](std::string_view field, std::string_view text) {
        return std::format("struct S {{\n    a: {}\n    {}\n}}", field, text);
    };
    const std::string only = method("Vec<u8>", "fn m() -> View<u8> { return a }");
    const std::string named = method("Vec<u8>", "fn m() -> View<u8> from self { return a }");
    const std::string edited = method("Vec<u8>", "edit fn m() -> View<u8> { return a }");
    const std::string beside_struct = method("Vec<u8>", "fn m(o: Owner) -> View<u8> { return a }");
    const std::string other = method("Vec<u8>", "fn m(x: str) -> str from x { return x }");
    const std::string empty = method("u8", "fn m() -> str { return \"\" }");
    const std::string empty_beside = method("u8", "fn m(x: str) -> str { return x }");
    const std::string fixed = method("Vec<u8>", "static fn m(x: str) -> str { return x }");
    const std::string taken = method("Vec<u8>", "take fn m(x: str) -> str { return x }");
    expect_origins({
        {.text = only, .expected = {"m: self"}},
        {.text = named, .expected = {"m: self"}},
        {.text = edited, .expected = {"m: self"}},
        {.text = beside_struct, .expected = {"m: self"}},
        {.text = other, .expected = {"m: 0"}},
        // A receiver with nothing to view, none, and one that is taken.
        {.text = empty, .expected = {}},
        {.text = empty_beside, .expected = {"m: 0"}},
        {.text = fixed, .expected = {"m: 0"}},
        {.text = taken, .expected = {"m: 0"}},
    });

    const std::string both = method("Vec<u8>", "fn m(x: str) -> str { return x }");
    const std::string no_storage = method("u8", "fn m() -> str from self { return \"\" }");
    const std::string no_receiver =
        method("Vec<u8>", "static fn m() -> str from self { return \"\" }");
    const std::string take_self = method("Vec<u8>", "take fn m() -> str from self { return \"\" }");
    for (const std::string& wrong : {both, no_storage, no_receiver, take_self}) {
        expect_cases({{.text = wrong, .expected = one("NX0206", 3)}});
    }
}

// The receiver of an interface always counts: the types that implement it are not known (ADR 0017).
TEST(AnalysisViewHeaders, TheReceiverOfAnInterfaceAlwaysCounts) {
    expect_origins({
        {.text = "interface I { fn n() -> str }", .expected = {"n: self"}},
        {.text = "interface I { fn n() -> str from self }", .expected = {"n: self"}},
        {.text = "interface I { fn n(o: Owner) -> str }", .expected = {"n: self"}},
        {.text = "interface I { fn n(o: Owner) -> str from o }", .expected = {"n: 0"}},
        {.text = "interface I { static fn n(u: u8, s: str) -> str }", .expected = {"n: 1"}},
        {.text = "interface I { take fn n() -> str }", .expected = {}},
        // The implementation has its own answer, from the type of its target.
        {.text = "interface I { fn n() -> str }\nimpl I for Owner {\n"
                 "    fn n() -> str { return \"\" }\n}",
         .expected = {"n: self", "n: self"}},
        {.text = "interface I { fn n() -> str }\nimpl I for Flat {\n"
                 "    fn n() -> str { return \"\" }\n}",
         .expected = {"n: self"}},
    });
    expect_cases({
        {.text = "interface I { fn n(s: str) -> str }", .expected = one("NX0206")},
        {.text = "interface I { take fn n() -> str from self }", .expected = one("NX0206")},
        {.text = "interface I { static fn n() -> str from self }", .expected = one("NX0206")},
    });
}

// A view in the error of a Result or of throws is NX0208, and nothing more is said of the origin.
TEST(AnalysisViewHeaders, AViewInTheErrorTypeIsReportedInsteadOfTheOrigin) {
    expect_cases({
        {.text = "fn f(a: str, b: str) -> Result<str, str> { return .ok(a) }",
         .expected = one("NX0208")},
        {.text = "fn f(a: str, b: str) -> str throws(str) { return a }", .expected = one("NX0208")},
        {.text = "fn f(a: str) -> u8 from a throws(str) { return 0 }", .expected = one("NX0208")},
    });
}

// Each header has its own answer, also where another one is rejected, and in every module.
TEST(AnalysisViewHeaders, OriginsAreRecordedForEachSoundHeaderOfEveryModule) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "import other.{Held}\nfn wrong(a: str, b: str) -> str { return a }\n"
                  "fn right(h: Held, s: str) -> str { return s }\n"
                  "fn named(h: Held) -> View<u8> from h { return h.bytes }\n"},
         {.path = "other",
          .text = "pub struct Held { pub bytes: Vec<u8> }\nfn far(s: str) -> str { return s }\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0206", .module = "main", .line = 2}}));
    std::vector<std::string> found = origins_of(typed);
    std::ranges::sort(found);
    EXPECT_EQ(found, (std::vector<std::string>{"far: 0", "named: 0", "right: 1"}));
}

// What is said is what to change.
TEST(AnalysisViewHeaders, TheMessageOfAnOriginNamesTheChoice) {
    const std::string two = said("fn f(first: str, n: u8, second: str) -> str { return first }");
    EXPECT_TRUE(two.contains("`first`") && two.contains("`second`") && two.contains("`from`"))
        << two;
    EXPECT_FALSE(two.contains("`n`")) << two;
    const std::string taken = said("fn f(take b: Vec<u8>) -> str from b { return \"\" }");
    EXPECT_TRUE(taken.contains("`b`")) << taken;
}

}  // namespace
