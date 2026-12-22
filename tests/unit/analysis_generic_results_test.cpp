// A Result that a type argument is bound to must still be handled (slice 6 spec, A Result as a
// type argument; plan decision S9).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;

constexpr std::string_view kSink{"import std.fs.{File, IoError}\n"
                                 "fn sink<T>(take value: T) {\n"
                                 "}\n"};

[[nodiscard]] std::vector<Reported> unhandled_at(const std::vector<std::uint64_t>& lines) {
    std::vector<Reported> all;
    all.reserve(lines.size());
    for (const std::uint64_t line : lines) {
        all.push_back(Reported{.code = "NX0501", .module = "main", .line = line});
    }
    return all;
}

[[nodiscard]] std::uint64_t line_of(const Typed& typed, nex::Span at) {
    return typed.checked.map.locate(at.file, at.begin).value_or(nex::LineColumn{}).line;
}

TEST(AnalysisGenericResults, AGenericThatDropsItsTIsNX0501AtTheCall) {
    const Typed typed = type_check({{.path = "main",
                                     .text = std::string{kSink} + "fn example(take file: File) {\n"
                                                                  "    sink(file.close())\n"
                                                                  "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              unhandled_at({5}));
    ASSERT_EQ(typed.analysis.diagnostics.size(), 1U);
    const nex::Diagnostic& found = typed.analysis.diagnostics.front();
    ASSERT_EQ(found.related.size(), 1U);
    EXPECT_EQ(line_of(typed, found.related.front().span), 3U);
}

TEST(AnalysisGenericResults, ThroughTwoGenerics) {
    const Typed typed = type_check({{.path = "main",
                                     .text = std::string{kSink} + "fn pass<U>(take u: U) {\n"
                                                                  "    sink(u)\n"
                                                                  "}\n"
                                                                  "fn example(take file: File) {\n"
                                                                  "    pass(file.close())\n"
                                                                  "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              unhandled_at({8}));
    ASSERT_EQ(typed.analysis.diagnostics.size(), 1U);
    const nex::Diagnostic& found = typed.analysis.diagnostics.front();
    ASSERT_EQ(found.related.size(), 1U);
    EXPECT_EQ(line_of(typed, found.related.front().span), 3U);
}

TEST(AnalysisGenericResults, ThroughRecursion) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn spin<U>(take u: U, n: u8) {\n"
                          "    if n > 0 {\n"
                          "        spin(u, n - 1)\n"
                          "    }\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    spin(file.close(), 3)\n"
                          "}\n"),
              unhandled_at({8}));
}

TEST(AnalysisGenericResults, ThroughMutualRecursion) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn ping<A>(take a: A, n: u8) {\n"
                          "    if n > 0 {\n"
                          "        pong(a, n - 1)\n"
                          "    }\n"
                          "}\n"
                          "fn pong<B>(take b: B, n: u8) {\n"
                          "    ping(b, n)\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    pong(file.close(), 3)\n"
                          "    ping(file.close(), 3)\n"
                          "}\n"),
              unhandled_at({11, 12}));
}

TEST(AnalysisGenericResults, AHandledTIsAccepted) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn keep<T>(take value: T) { _ = value }\n"
                          "fn give<T>(take value: T) -> T { return value }\n"
                          "fn example(take a: File, take b: File) throws(IoError) {\n"
                          "    keep(a.close())\n"
                          "    give(b.close())?\n"
                          "}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericResults, ANonResultArgumentIsAccepted) {
    EXPECT_EQ(type_errors(std::string{kSink} + "fn example(take file: File) {\n"
                                               "    sink(1)\n"
                                               "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(std::string{kSink} + "fn example(take file: File) {\n"
                                               "    sink(Option.some(file.close()))\n"
                                               "}\n"),
              std::vector<Reported>{});
}

TEST(AnalysisGenericResults, ATypeInstanceIsReportedOnce) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "struct Box<T> {\n"
                          "    v: T\n"
                          "    fn put(take x: T) {\n"
                          "    }\n"
                          "}\n"
                          "fn f(b: Box<Result<u8, IoError>>, take r: Result<u8, IoError>) {\n"
                          "    b.put(r)\n"
                          "}\n"),
              unhandled_at({7}));
}

TEST(AnalysisGenericResults, ATypeInstanceIsReportedOncePerModule) {
    const Typed typed =
        type_check({{.path = "lib",
                     .text = "pub struct Box<T> {\n"
                             "    v: T\n"
                             "    pub fn put(take x: T) {\n"
                             "    }\n"
                             "}\n"},
                    {.path = "main",
                     .text = "import std.fs.{File, IoError}\n"
                             "import lib.{Box}\n"
                             "fn f(b: Box<Result<u8, IoError>>, c: Box<Result<u8, IoError>>) {\n"
                             "}\n"
                             "fn g(d: Box<Result<u8, IoError>>) {\n"
                             "}\n"},
                    {.path = "other",
                     .text = "import std.fs.{File, IoError}\n"
                             "import lib.{Box}\n"
                             "fn h(b: Box<Result<u8, IoError>>) {\n"
                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0501", .module = "main", .line = 3},
                                     {.code = "NX0501", .module = "other", .line = 3}}));
}

TEST(AnalysisGenericResults, ATypeThatHoldsAConditionedParameterTakesItOn) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "struct Box<T> {\n"
                          "    fn put(take x: T) {\n"
                          "    }\n"
                          "}\n"
                          "struct Wrap<U> {\n"
                          "    b: Box<U>\n"
                          "}\n"
                          "fn f(w: Wrap<Result<u8, IoError>>) {\n"
                          "}\n"),
              unhandled_at({9}));
}

TEST(AnalysisGenericResults, AGenericMethodThroughAConstraintTakesNoResult) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface M {\n"
                          "    fn take_one<U>(take u: U)\n"
                          "}\n"
                          "fn g<T: M>(x: T, take file: File) {\n"
                          "    x.take_one(file.close())\n"
                          "}\n"),
              unhandled_at({6}));
}

TEST(AnalysisGenericResults, AParameterPassedToAGenericMethodThroughAConstraintTakesTheCondition) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface M {\n"
                          "    fn take_one<U>(take u: U)\n"
                          "}\n"
                          "fn g<T: M, V>(x: T, take v: V) {\n"
                          "    x.take_one(v)\n"
                          "}\n"
                          "fn h<T: M>(x: T, take file: File) {\n"
                          "    g(x, file.close())\n"
                          "}\n"),
              unhandled_at({9}));
}

// What a local, an assignment and a statement drop is a drop of the parameter too, and the first
// one in the file is shown.
TEST(AnalysisGenericResults, ADropIsAnyWayThatAValueOfTGoesUnhandled) {
    constexpr std::string_view kCall{"fn example(take file: File) {\n"
                                     "    h(file.close(), true)\n"
                                     "}\n"};
    const std::vector<std::string> drops{
        "fn h<T>(take v: T, c: bool) {\n    let w = v\n}\n",
        "fn h<T>(take v: T, c: bool) {\n    var w = v\n    w = v\n    _ = w\n}\n",
        "fn give<T>(take v: T) -> T { return v }\n"
        "fn h<T>(take v: T, c: bool) {\n    give(v)\n}\n",
        "fn h<T>(take v: T, c: bool) {\n    if c {\n        _ = v\n    }\n}\n",
    };
    for (const std::string& drop : drops) {
        SCOPED_TRACE(drop);
        const Typed typed = type_check(
            {{.path = "main",
              .text = std::string{"import std.fs.{File, IoError}\n"} + drop + std::string{kCall}}});
        ASSERT_EQ(typed.analysis.diagnostics.size(), 1U);
        EXPECT_EQ(typed.analysis.diagnostics.front().code.text(), "NX0501");
        EXPECT_EQ(typed.analysis.diagnostics.front().related.size(), 1U);
    }
}

// Where a value of T is handled on every path, nothing is conditioned.
TEST(AnalysisGenericResults, AValueOfTThatIsHandledOnEveryPathIsAccepted) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn h<T>(take v: T, c: bool) {\n"
                          "    let w = v\n"
                          "    if c {\n"
                          "        _ = w\n"
                          "    } else {\n"
                          "        _ = w\n"
                          "    }\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    h(file.close(), true)\n"
                          "}\n"),
              std::vector<Reported>{});
}

// A read parameter is no value to handle. A Copy parameter is conditioned, as a Result of Copy
// parts is Copy.
TEST(AnalysisGenericResults, AReadParameterIsNotConditionedAndACopyParameterIs) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn look<T>(v: T) {\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    look(file.close())\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn copy<T: Copy>(take v: T) {\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    copy(file.close())\n"
                          "}\n"),
              unhandled_at({5}));
}

// A parameter that names an interface is conditioned as any other: an impl can make a Result
// conform to it, and then a body that drops its value must not take one.
TEST(AnalysisGenericResults, AParameterThatNamesAnInterfaceAResultConformsToIsConditioned) {
    constexpr std::string_view kNamed{"import std.fs.{File, IoError}\n"
                                      "interface Named {\n"
                                      "}\n"
                                      "impl Named for Result<void, IoError> {\n"
                                      "}\n"};
    EXPECT_EQ(type_errors(std::string{kNamed} + "fn named<T: Named>(take v: T) {\n"
                                                "}\n"
                                                "fn example(take file: File) {\n"
                                                "    named(file.close())\n"
                                                "}\n"),
              unhandled_at({9}));
    EXPECT_EQ(type_errors(std::string{kNamed} + "fn named<T: Named>(take v: T) {\n"
                                                "    _ = v\n"
                                                "}\n"
                                                "fn example(take file: File) {\n"
                                                "    named(file.close())\n"
                                                "}\n"),
              std::vector<Reported>{});
}

// The condition goes on through a parameter that names an interface.
TEST(AnalysisGenericResults, AConstrainedParameterPassedOnTakesTheCondition) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface Named {\n"
                          "}\n"
                          "impl Named for Result<void, IoError> {\n"
                          "}\n"
                          "fn sink<U>(take u: U) {\n"
                          "}\n"
                          "fn pass<T: Named>(take v: T) {\n"
                          "    sink(v)\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    pass(file.close())\n"
                          "}\n"),
              unhandled_at({12}));
}

// Where the Result does not meet the constraint, the use is NX0601 and nothing more.
TEST(AnalysisGenericResults, AResultThatDoesNotMeetTheConstraintIsOnlyNX0601) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface Named {\n"
                          "}\n"
                          "fn named<T: Named>(take v: T) {\n"
                          "}\n"
                          "fn example(take file: File) {\n"
                          "    named(file.close())\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0601", .module = "main", .line = 7}}));
}

// The same through a constraint, where the constraint or the view rule is the one diagnostic.
TEST(AnalysisGenericResults, AResultThatACallThroughAConstraintRefusesIsNotAlsoNX0501) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface M {\n"
                          "    fn ordered<U: Ordered>(take u: U)\n"
                          "    static fn any<U>(take u: U)\n"
                          "}\n"
                          "fn g<T: M>(x: T, take a: File, r: Result<View<u8>, IoError>) {\n"
                          "    x.ordered(a.close())\n"
                          "    T.any(r)\n"
                          "}\n"),
              (std::vector<Reported>{{.code = "NX0601", .module = "main", .line = 7},
                                     {.code = "NX0602", .module = "main", .line = 8}}));
}

// A Result that the generic itself holds is reported in its body, as in any function, and not again
// at the calls.
TEST(AnalysisGenericResults, AResultInsideAGenericIsReportedThere) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "fn h<T>(take v: T, take file: File) {\n"
                          "    file.close()\n"
                          "    _ = v\n"
                          "}\n"
                          "fn example(take a: File, take b: File) {\n"
                          "    h(1, a)\n"
                          "    h(b.close(), a)\n"
                          "}\n"),
              unhandled_at({3}));
}

// A generic method has its own parameters, and a struct its own: the use reports for each.
TEST(AnalysisGenericResults, AGenericMethodThatDropsItsOwnParameterIsReportedAtEachCall) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "struct S {\n"
                          "    fn m<U>(take u: U) {\n"
                          "    }\n"
                          "}\n"
                          "fn example(s: S, take a: File, take b: File) {\n"
                          "    s.m(a.close())\n"
                          "    s.m(b.close())\n"
                          "}\n"),
              unhandled_at({7, 8}));
}

}  // namespace
