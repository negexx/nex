// The instances that a package reaches (slice 6 spec, Instances): the set that the instance step
// lists, its lines, and the limit that stops a generic that makes ever larger types.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::kMaxInstances;
using nex::analysis::kMaxSpelledLength;
using nex::analysis::render_instances;
using nex::analysis::TypeKind;

constexpr std::string_view kLib{"pub fn min<T: Ordered + Copy>(a: T, b: T) -> T {\n"
                                "    if a < b {\n"
                                "        return a\n"
                                "    }\n"
                                "    return b\n"
                                "}\n"
                                "pub struct Box<T: Copy> {\n"
                                "    v: T\n"
                                "    pub fn get() -> T {\n"
                                "        return self.v\n"
                                "    }\n"
                                "}\n"
                                "fn unused<T>(take t: T) {\n"
                                "}\n"};

constexpr std::string_view kMain{"import lib.{min, Box}\n"
                                 "fn f(a: u32, b: Box<u8>) -> u8 {\n"
                                 "    _ = min(a, a)\n"
                                 "    return b.get()\n"
                                 "}\n"};

[[nodiscard]] std::string listed(const Typed& typed) {
    return render_instances(typed.analysis, typed.checked.resolution);
}

[[nodiscard]] std::string listed(std::string text) {
    const Typed typed = type_check({{.path = "main", .text = std::move(text)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    return listed(typed);
}

[[nodiscard]] std::vector<std::string> lines_of(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        lines.emplace_back(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    return lines;
}

TEST(AnalysisInstances, TheExactSetOfAHandCheckedFixture) {
    const Typed typed = type_check(
        {{.path = "lib", .text = std::string{kLib}}, {.path = "main", .text = std::string{kMain}}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(listed(typed), "fn lib.min<u32>\nmethod lib.Box<u8>.get\ntype lib.Box<u8>\n");
    EXPECT_EQ(typed.analysis.instances.size(), 3U);
}

TEST(AnalysisInstances, TheSetDoesNotDependOnTheOrderTheModulesAreGiven) {
    const Typed one = type_check(
        {{.path = "lib", .text = std::string{kLib}}, {.path = "main", .text = std::string{kMain}}});
    const Typed other = type_check(
        {{.path = "main", .text = std::string{kMain}}, {.path = "lib", .text = std::string{kLib}}});
    EXPECT_EQ(listed(one), listed(other));
    EXPECT_EQ(listed(other), "fn lib.min<u32>\nmethod lib.Box<u8>.get\ntype lib.Box<u8>\n");
}

TEST(AnalysisInstances, AnUnusedGenericAndAProgramWithNoGenericsHaveNone) {
    EXPECT_EQ(listed("fn id<T>(take x: T) -> T {\n    return x\n}\n"
                     "struct Box<T> {\n    v: T\n}\n"),
              "");
    EXPECT_EQ(listed("fn f(a: u8) -> u8 {\n    return a\n}\n"), "");
}

TEST(AnalysisInstances, ABodyThatIsOnlyReachedByAnInstanceIsListedWithIt) {
    // helper is called only by a generic that nothing calls.
    EXPECT_EQ(listed("fn helper<T>(take x: T) {\n}\n"
                     "fn never<U>(take y: U) {\n    helper(y)\n}\n"
                     "fn f() {\n}\n"),
              "");
    EXPECT_EQ(listed("fn helper<T>(take x: T) {\n}\n"
                     "fn once<U>(take y: U) {\n    helper(y)\n}\n"
                     "fn f(a: u8) {\n    once(a)\n}\n"),
              "fn main.helper<u8>\nfn main.once<u8>\n");
}

TEST(AnalysisInstances, CallsInsideInstancesAndThroughConstraintsAreFollowed) {
    EXPECT_EQ(listed("interface Shape { fn area() -> u32 }\n"
                     "fn outer<T: Shape>(take t: T) -> u32 {\n"
                     "    return inner(t)\n"
                     "}\n"
                     "fn inner<U: Shape>(take u: U) -> u32 {\n"
                     "    return u.area()\n"
                     "}\n"
                     "struct Sq<N>: Shape {\n"
                     "    fn area() -> u32 {\n"
                     "        return 1\n"
                     "    }\n"
                     "}\n"
                     "fn f() -> u32 {\n"
                     "    let s: Sq<u8> = Sq {}\n"
                     "    return outer(s)\n"
                     "}\n"),
              "fn main.inner<main.Sq<u8>>\n"
              "fn main.outer<main.Sq<u8>>\n"
              "method main.Sq<u8>.area\n"
              "type main.Sq<u8>\n");
}

TEST(AnalysisInstances, AConstraintCallOfAnImplMethodOfAnExactTypeIsNoInstance) {
    // The implementation is not generic, so it is a root and not an instance.
    EXPECT_EQ(listed("interface Shape { fn area() -> u32 }\n"
                     "struct P {}\n"
                     "impl Shape for P {\n"
                     "    fn area() -> u32 {\n"
                     "        return 1\n"
                     "    }\n"
                     "}\n"
                     "fn call<T: Shape>(take t: T) -> u32 {\n"
                     "    return t.area()\n"
                     "}\n"
                     "fn f(take p: P) -> u32 {\n"
                     "    return call(p)\n"
                     "}\n"),
              "fn main.call<main.P>\n");
}

TEST(AnalysisInstances, AFieldOfAReachedTypeIsReached) {
    EXPECT_EQ(listed("struct In<T> {\n    x: T\n}\n"
                     "struct Out<T> {\n    i: In<Option<T>>\n}\n"
                     "fn f(o: Out<u8>) {\n}\n"),
              "type main.In<Option<u8>>\n"
              "type main.Out<u8>\n");
}

TEST(AnalysisInstances, ThePayloadOfAReachedEnumInstanceIsReached) {
    EXPECT_EQ(listed("struct In<T> {\n    x: T\n}\n"
                     "enum E<T> {\n    a(In<T>),\n    b,\n}\n"
                     "fn f(e: E<u16>) {\n}\n"),
              "type main.E<u16>\n"
              "type main.In<u16>\n");
}

TEST(AnalysisInstances, AWrittenTypeInsideAnArgumentIsReached) {
    EXPECT_EQ(listed("struct Box<T> {\n    v: T\n}\n"
                     "fn f(o: Option<Box<u8>>, b: Buffer<Box<u16>>) {\n}\n"),
              "type main.Box<u16>\n"
              "type main.Box<u8>\n");
}

TEST(AnalysisInstances, AnErrorElsewhereMeansNoInstances) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = "fn id<T>(take x: T) {\n}\n"
                             "fn f(a: u8) -> u8 {\n    id(a)\n    return true\n}\n"}});
    ASSERT_EQ(typed.analysis.diagnostics.size(), 1U);
    EXPECT_EQ(typed.analysis.instances.size(), 0U);
    EXPECT_EQ(listed(typed), "");
}

// A method of an impl for a built-in or an array type that is generic itself is listed where a
// constraint call reaches it.
TEST(AnalysisInstances, AGenericMethodOfAnImplForABuiltInIsReachedThroughAConstraint) {
    EXPECT_EQ(
        listed("interface M { fn map<U>(take u: U) -> U }\n"
               "impl M for u8 {\n    fn map<U>(take u: U) -> U {\n        return u\n    }\n}\n"
               "impl M for [u8; 2] {\n"
               "    fn map<U>(take u: U) -> U {\n        return u\n    }\n}\n"
               "fn call<T: M>(t: T) {\n    _ = t.map(true)\n}\n"
               "fn f(a: u8, b: [u8; 2]) {\n    call(a)\n    call(b)\n}\n"),
        "fn main.call<[u8; 2]>\nfn main.call<u8>\n"
        "method [T; n].map<bool>\nmethod u8.map<bool>\n");
}

TEST(AnalysisInstances, AnAliasAndWhatItStandsForAreOneInstance) {
    EXPECT_EQ(listed("type A = Option<u8>\n"
                     "fn id<T>(take x: T) {\n}\n"
                     "fn f(a: A, b: Option<u8>) {\n    id(a)\n    id(b)\n}\n"),
              "fn main.id<Option<u8>>\n");
}

TEST(AnalysisInstances, MutualRecursionWithOneTypeEnds) {
    EXPECT_EQ(listed("fn even<T>(take x: T) {\n    odd(x)\n}\n"
                     "fn odd<U>(take y: U) {\n    even(y)\n}\n"
                     "fn f(a: u8) {\n    even(a)\n}\n"),
              "fn main.even<u8>\nfn main.odd<u8>\n");
}

// Nothing but the result of h writes or makes a Box.
TEST(AnalysisInstances, ATypeInTheSignatureOfAReachedFunctionIsReached) {
    EXPECT_EQ(listed("struct Box<T> {\n    v: T\n}\n"
                     "fn h<T>(take x: T) -> Box<T> {\n    return h(x)\n}\n"
                     "fn f(a: u8) {\n    _ = h(a)\n}\n"),
              "fn main.h<u8>\ntype main.Box<u8>\n");
}

// A use that nothing fixes has an error argument, which is no instance.
TEST(AnalysisInstances, ACallThatNothingFixesIsNoInstance) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn make<T>() -> u8 {\n    return 0\n}\n"
                                             "fn f() {\n    _ = make()\n}\n"}});
    ASSERT_EQ(typed.analysis.diagnostics.size(), 1U);
    EXPECT_EQ(typed.analysis.diagnostics.front().code.text(), "NX0405");
    EXPECT_EQ(listed(typed), "");
}

TEST(AnalysisInstances, TheMethodOfAGenericStructWithItsOwnParametersIsOneInstance) {
    EXPECT_EQ(listed("struct Box<T> {\n"
                     "    v: T\n"
                     "    fn pair<U>(take u: U) -> U {\n"
                     "        return u\n"
                     "    }\n"
                     "}\n"
                     "fn f(b: Box<u8>, c: u16) {\n"
                     "    _ = b.pair(true)\n"
                     "    _ = b.pair(true)\n"
                     "    _ = b.pair(c)\n"
                     "}\n"),
              "method main.Box<u8>.pair<bool>\n"
              "method main.Box<u8>.pair<u16>\n"
              "type main.Box<u8>\n");
}

// The recursion makes Option<Option<...>> without end: the step stops at the limit, once.
TEST(AnalysisInstances, ARecursionThatGrowsItsTypeStopsAtTheLimit) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn grow<T>(take x: T) {\n"
                                             "    grow(Option.some(x))\n"
                                             "}\n"
                                             "fn f(b: u8) {\n"
                                             "    grow(b)\n"
                                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0605", .module = "main", .line = 2}}));
    EXPECT_EQ(typed.analysis.instances.size(), kMaxInstances);
}

TEST(AnalysisInstances, ATypeThatHoldsALargerOneOfItselfStops) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct L<T> {\n"
                                             "    next: Buffer<L<Option<T>>>\n"
                                             "}\n"
                                             "fn f(l: L<u8>) {\n"
                                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0605", .module = "main", .line = 2}}));
    EXPECT_EQ(typed.analysis.instances.size(), kMaxInstances);
}

// The 60 names of the parameters of Big, and two lists of its 60 arguments that differ only in the
// last.
struct BigArguments {
    std::string parameters;
    std::string same;
    std::string other;
};

[[nodiscard]] BigArguments big_arguments() {
    constexpr std::size_t kCount = 60;
    BigArguments big;
    for (std::size_t at = 0; at < kCount; ++at) {
        const std::string_view separator = at == 0 ? "" : ", ";
        const std::string_view last = at + 1 == kCount ? "u16" : "u8";
        big.parameters += std::format("{}A{}", separator, at);
        big.same += std::format("{}u8", separator);
        big.other += std::format("{}{}", separator, last);
    }
    return big;
}

// The line is the prefix, at most 200 bytes of arguments, and the number that it has.
void expect_cut_and_numbered(std::string_view line, std::string_view prefix, std::size_t number) {
    EXPECT_TRUE(line.starts_with(prefix)) << line;
    const std::string suffix = std::format(" #{}", number);
    ASSERT_TRUE(line.ends_with(suffix)) << line;
    EXPECT_LE(line.size() - prefix.size() - suffix.size(), kMaxSpelledLength) << line;
}

// Of each instance of a function, in the order reached: the last type argument of the struct that
// is its one argument.
[[nodiscard]] std::vector<TypeKind> last_argument_of_calls(const Typed& typed) {
    const nex::analysis::TypeTable& types = typed.analysis.types;
    std::vector<TypeKind> found;
    for (const nex::analysis::Instance& instance : typed.analysis.instances) {
        const nex::names::Symbol& named =
            nex::names::symbol(typed.checked.resolution, instance.declaration);
        if (named.kind == nex::names::SymbolKind::function) {
            const nex::analysis::TypeRef big = types.element(instance.arguments, 0);
            found.push_back(types.get(types.argument(big, types.arity(big) - 1)).kind);
        }
    }
    return found;
}

// The fn lines come first, then the type lines: two of each, one text before their numbers.
void expect_two_numbered_pairs(const std::vector<std::string>& lines) {
    ASSERT_EQ(lines.size(), 4U);
    for (std::size_t at = 0; at < lines.size(); ++at) {
        expect_cut_and_numbered(lines[at], at < 2 ? "fn main.id" : "type main.Big", (at % 2) + 1);
    }
    EXPECT_EQ(lines[0].substr(0, lines[0].size() - 2), lines[1].substr(0, lines[1].size() - 2));
    EXPECT_EQ(lines[2].substr(0, lines[2].size() - 2), lines[3].substr(0, lines[3].size() - 2));
}

// Types whose spellings pass 200 bytes and differ only after it: the lines are cut, and the ones
// that are then equal are numbered, in the order of their instances.
TEST(AnalysisInstances, LongLinesAreCutAndNumbered) {
    const BigArguments big = big_arguments();
    const Typed typed = type_check({{.path = "main",
                                     .text = std::format("struct Big<{0}> {{\n}}\n"
                                                         "fn id<T>(take x: T) {{\n}}\n"
                                                         "fn f(a: Big<{1}>, b: Big<{2}>) {{\n"
                                                         "    id(a)\n"
                                                         "    id(b)\n"
                                                         "}}\n",
                                                         big.parameters, big.same, big.other)}});
    ASSERT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(typed.analysis.instances.size(), 4U);
    expect_two_numbered_pairs(lines_of(listed(typed)));
    // Lines that are equal stand for instances that are not: the ones of id are numbered in the
    // order of its calls, that of a first.
    EXPECT_EQ(last_argument_of_calls(typed), (std::vector<TypeKind>{TypeKind::u8, TypeKind::u16}));
}

}  // namespace
