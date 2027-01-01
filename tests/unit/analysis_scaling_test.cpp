// The cost of a call does not grow with the parameters of its function, nor that of a print or a
// case with the cases of its enum, nor that of a literal or a field with the fields of its struct,
// nor that of a diagnostic at an operator with the file. The assertion on
// time is the CTest TIMEOUT: at these sizes work that is quadratic takes minutes and linear work
// takes seconds.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#ifdef _WIN32
#ifdef _MSC_VER
#pragma warning(push)
// C4668 is an error under /w14668, and the Windows SDK headers use undefined macros in #if
#pragma warning(disable : 4668)
#endif
// NOLINTNEXTLINE(misc-include-cleaner): windows.h sets the architecture the headers below need
#include <windows.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
// The headers that declare what is used. They come after windows.h, which sets the target
// architecture macros that they cannot do without.
#include <processthreadsapi.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <print>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;

constexpr std::size_t kSize = 100'000;

[[nodiscard]] std::string repeated(std::string_view line) {
    std::string text;
    text.reserve(line.size() * kSize);
    for (std::size_t at = 0; at < kSize; ++at) {
        text += line;
    }
    return text;
}

// The names name0, name1 and so on, each followed by suffix, separated by commas.
[[nodiscard]] std::string numbered(std::string_view name, std::string_view suffix,
                                   std::size_t count = kSize) {
    std::string text;
    for (std::size_t at = 0; at < count; ++at) {
        std::format_to(std::back_inserter(text), "{}{}{}{}", at == 0 ? "" : ", ", name, at, suffix);
    }
    return text;
}

// The parameters name0: type0, name1: type1 and so on, separated by commas.
[[nodiscard]] std::string pairs(std::string_view name, std::string_view type) {
    std::string text;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(text), "{}{}{}: {}{}", at == 0 ? "" : ", ", name, at,
                       type, at);
    }
    return text;
}

// Every call lacks its arguments: the first are kept, and then a note says how many are left.
TEST(AnalysisScaling, ManyCallsOfAFunctionWithManyParameters) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("fn f({}) {{}}\nfn g() {{\n{}}}\n", numbered("p", ": u8"),
                                         repeated("    f()\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// The method of a constraint is found by its name, not by a scan of the interface: each of the
// methods is called once through a constraint, with the methods of the interface in the thousands.
TEST(AnalysisScaling, ManyCallsThroughAConstraintOfAnInterfaceWithManyMethods) {
    std::string methods;
    std::string calls;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(methods),
                       "    fn m{0}() -> u8\n    static fn s{0}() -> u8\n", at);
        std::format_to(std::back_inserter(calls), "    _ = x.m{0}()\n    _ = T.s{0}()\n", at);
    }
    EXPECT_EQ(type_errors(std::format("interface Big {{\n{}}}\nfn g<T: Big>(x: T) {{\n{}}}\n",
                                      methods, calls)),
              std::vector<Reported>{});
}

// The methods that the constraints of a parameter give are listed once for the parameter, not
// looked for in each constraint at each new name: each of thousands of constraints gives one
// method, and each is called once.
TEST(AnalysisScaling, ManyConstraintsOfOneParameterEachCalledOnce) {
    constexpr std::size_t kConstraints = 20'000;
    std::string interfaces;
    std::string constraints;
    std::string calls;
    for (std::size_t at = 0; at < kConstraints; ++at) {
        std::format_to(std::back_inserter(interfaces), "interface I{0} {{ fn m{0}() -> u8 }}\n",
                       at);
        std::format_to(std::back_inserter(constraints), "{}I{}", at == 0 ? "" : " + ", at);
        std::format_to(std::back_inserter(calls), "    _ = x.m{}()\n", at);
    }
    EXPECT_EQ(
        type_errors(std::format("{}fn g<T: {}>(x: T) {{\n{}}}\n", interfaces, constraints, calls)),
        std::vector<Reported>{});
}

TEST(AnalysisScaling, ManyPrintsOfAnEnumWithManyCases) {
    EXPECT_EQ(type_errors(std::format("enum E {{ {} }}\nfn g(e: E) {{\n{}}}\n", numbered("c", ""),
                                      repeated("    print(e)\n"))),
              std::vector<Reported>{});
}

// Each diagnostic at an operator lexes only what stands between its own operands.
TEST(AnalysisScaling, ManyMistakesAtOperators) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("fn g(a: u8, b: u16) {{\n{}}}\n", repeated("    _ = a + b\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A field is found through a map, and the fields that a literal must give are listed once for the
// struct: neither a literal nor a field is a scan of the declaration.
TEST(AnalysisScaling, ManyLiteralsOfAStructWithManyFields) {
    std::string uses;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(uses), "    _ = S {{}}\n    _ = s.f{}\n", at);
    }
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("struct S {{ {} }}\nfn g(s: S) {{\n{}    _ = S {{ {} }}\n}}\n",
                              numbered("f", ": u8"), uses, numbered("f", ": 0"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

TEST(AnalysisScaling, ManyUsesOfAnEnumWithManyCases) {
    std::string uses;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(uses), "    take(.c{0})\n    _ = E.c{0}\n", at);
    }
    EXPECT_EQ(type_errors(std::format("enum E {{ {} }}\nfn take(e: E) {{}}\nfn g() {{\n{}}}\n",
                                      numbered("c", ""), uses)),
              std::vector<Reported>{});
}

// Whether a method or a case depends on the type parameters is found once for each, not at every
// use.
TEST(AnalysisScaling, ManyUsesOfAMethodOfAGenericStructWithManyParameters) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("struct P<T> {{\n"
                                         "    fn m({}) {{}}\n"
                                         "    static fn s({}) {{}}\n"
                                         "}}\n"
                                         "fn g(p: P<u8>) {{\n{}}}\n",
                                         numbered("a", ": u8"), numbered("b", ": u8"),
                                         repeated("    _ = p.m\n    p.m()\n    P.s()\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A method with generics of its own binds them beside those of its struct: the arguments of the
// receiver are bound once for each receiver type, and recorded as the receiver's own, so no call
// costs as much as the parameters.
TEST(AnalysisScaling, ManyCallsOfAGenericMethodOfAStructWithManyTypeParameters) {
    std::string bytes{"u8"};
    for (std::size_t at = 1; at < kSize; ++at) {
        bytes += ", u8";
    }
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("struct P<{0}> {{\n    fn m<U>(u: U) {{}}\n}}\n"
                                         "fn g(p: P<{1}>, x: u8) {{\n{2}}}\n",
                                         numbered("A", ""), bytes,
                                         repeated("    p.m(x)\n    p.m(true)\n    p.m(1)\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
}

// Each call is on a receiver of another type, which differs from the one before it in one argument:
// binding the arguments of the receiver costs what is new of them. A quarter as many calls as
// parameters is enough for the cost of each argument of each call to pass the timeout.
TEST(AnalysisScaling, ManyReceiversThatEachDifferInOneOfManyTypeArguments) {
    std::string bytes{"u8"};
    std::string others{"V"};
    for (std::size_t at = 1; at < kSize; ++at) {
        bytes += ", u8";
        std::format_to(std::back_inserter(others), ", A{}", at);
    }
    std::string calls;
    for (std::size_t at = 0; at < kSize / 4; ++at) {
        std::format_to(std::back_inserter(calls), "    let p{} = p{}.with(p{})\n", at + 1, at, at);
    }
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("struct P<{0}> {{\n"
                              "    fn with<V>(v: V) -> P<{1}> {{ return self.with(v) }}\n"
                              "}}\n"
                              "fn g(p0: P<{2}>) {{\n{3}}}\n",
                              numbered("A", ""), others, bytes, calls)}});
    // Every call reaches an instance of its own, so the step that lists them stops at its limit:
    // that is the one diagnostic, and what the checker does is as before.
    const std::vector<Reported> reported =
        names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
    ASSERT_EQ(reported.size(), 1U);
    EXPECT_EQ(reported.front().code, "NX0605");
}

TEST(AnalysisScaling, ManyUsesOfAGenericCaseWithManyPayloadTypes) {
    std::string payload{"u8"};
    for (std::size_t at = 1; at < kSize; ++at) {
        payload += ", u8";
    }
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("enum B<T> {{ full({}), empty }}\n"
                                         "fn take(b: B<u8>) {{}}\n"
                                         "fn g() {{\n{}}}\n",
                                         payload, repeated("    take(.full())\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A use that gives another number of values than its case holds takes no types for them, so a
// mistake on each of many instances costs nothing for the payload.
TEST(AnalysisScaling, ManyInstancesOfAGenericCaseWithManyPayloadTypes) {
    std::string payload{"T"};
    for (std::size_t at = 1; at < kSize; ++at) {
        payload += ", T";
    }
    std::string uses;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(uses), "    let v{0}: B<[u8; {0}]> = .full()\n", at);
    }
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("enum B<T> {{ full({}), empty }}\nfn g() {{\n{}}}\n",
                                         payload, uses)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A generic call costs no more for long signatures than its arguments: what a signature says of
// its type parameters is found once, and so is what one set of argument types gives.
TEST(AnalysisScaling, ManyCallsOfAGenericFunctionWithManyParameters) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("fn f<T>({}) {{}}\nfn g() {{\n{}}}\n",
                                         numbered("p", ": T"), repeated("    f()\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// One call with every argument a literal: each is typed with what the ones before it fixed.
TEST(AnalysisScaling, AGenericCallWithManyLiteralArguments) {
    std::string zeros{"0"};
    for (std::size_t at = 1; at < kSize; ++at) {
        zeros += ", 0";
    }
    EXPECT_EQ(type_errors(std::format("fn one<T>({}) {{}}\nfn each<{}>({}) {{}}\n"
                                      "fn g() {{\n    one({})\n    each({})\n}}\n",
                                      numbered("p", ": T"), numbered("A", ""), pairs("p", "A"),
                                      zeros, zeros)),
              std::vector<Reported>{});
}

TEST(AnalysisScaling, ManyCallsOfAGenericFunctionWithManyTypeParameters) {
    const std::string parameters = numbered("A", "");
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format(
              "struct Many<{0}> {{}}\n"
              "fn none<{0}>() {{}}\n"
              "fn make<{0}>() -> Many<{0}> {{ return make() }}\n"
              "fn g() {{\n{1}}}\n",
              parameters,
              repeated(
                  "    none()\n    _ = make()\n    if true {\n        let m = make()\n    }\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// The type that fixes every parameter is matched once, as an argument and as the expected result.
TEST(AnalysisScaling, ManyGenericCallsThatFixManyTypeParameters) {
    const std::string parameters = numbered("A", "");
    std::string arguments{"u8"};
    for (std::size_t at = 1; at < kSize; ++at) {
        arguments += ", u8";
    }
    EXPECT_EQ(
        type_errors(std::format(
            "struct Many<{0}> {{}}\n"
            "type Bytes = Many<{1}>\n"
            "fn same<{0}>(m: Many<{0}>) -> Many<{0}> {{ return m }}\n"
            "fn g(m: Bytes) {{\n{2}}}\n",
            parameters, arguments,
            repeated("    _ = same(m)\n    if true {\n        let v: Bytes = same(m)\n    }\n"))),
        std::vector<Reported>{});
}

// Arguments that only the signature types are matched once for each set of bindings, and so is
// what they are asked for: a call costs no more for a long parameter type.
TEST(AnalysisScaling, ManyContextArgumentsAgainstALongParameterType) {
    const std::string parameters = numbered("A", "");
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("struct Many<{0}> {{}}\n"
                              "fn one<{0}>(p: Option<Many<{0}>>) {{}}\n"
                              "fn two<{0}>(p: Option<Many<{0}>>, q: Option<Many<{0}>>) {{}}\n"
                              "fn g() {{\n{1}}}\n",
                              parameters, repeated("    one(.none)\n    two(.none, .none)\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// Each call is reported, and only the first are kept: a long type is spelled once.
TEST(AnalysisScaling, ManyMistakesWithALongType) {
    const std::string parameters = numbered("A", "");
    std::string arguments{"u8"};
    for (std::size_t at = 1; at < kSize; ++at) {
        arguments += ", u8";
    }
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format(
              "struct Many<{0}> {{}}\n"
              "type Bytes = Many<{1}>\n"
              "fn one<{0}>(p: Option<Many<{0}>>) {{}}\n"
              "fn g(m: Bytes) {{\n{2}}}\n",
              parameters, arguments,
              repeated("    one(0)\n    if true {\n        let v: Bytes = one(.none)\n    }\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A method that name resolution cannot name is found from the type of its receiver, once.
TEST(AnalysisScaling, ManyGenericMethodsOfReceiversThatNameResolutionCannotName) {
    std::string sum{"w.one(1)"};
    for (std::size_t at = 1; at < kSize; ++at) {
        sum += " + w.one(1)";
    }
    EXPECT_EQ(type_errors(std::format(
                  "struct W {{\n    x: u8\n    fn one<U>(take a: U) -> U {{ return a }}\n}}\n"
                  "fn id<T>(take x: T) -> T {{ return x }}\n"
                  "fn g(a: u8) {{\n    let w = id(W {{ x: 1 }})\n{}    _ = a + {}\n}}\n",
                  repeated("    _ = id(W { x: 1 }).one(1) == a\n    _ = w.one(1) == a\n"), sum)),
              std::vector<Reported>{});
}

// A default that calls needs what the signature needs, its evaluated lengths among them: that is
// one node of the needs, whoever calls, and only the parameters that an argument is given for are
// looked at.
TEST(AnalysisScaling, ManyCallsInDefaultsOfAFunctionWithManyEvaluatedLengths) {
    std::string fields;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(fields), "{}x{}: u8 = f()", at == 0 ? "" : ", ", at);
    }
    const Typed typed = type_check({{.path = "main",
                                     .text = std::format("const k: usize = 1\n"
                                                         "fn f({}) -> u8 {{ return 1 }}\n"
                                                         "struct S {{ {} }}\n",
                                                         numbered("p", ": [u8; k]"), fields)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

TEST(AnalysisScaling, ManyCallsInDefaultsOfACaseWithManyEvaluatedLengths) {
    std::string payload{"[u8; k]"};
    std::string fields;
    for (std::size_t at = 1; at < kSize; ++at) {
        payload += ", [u8; k]";
    }
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(fields), "{}x{}: E = E.c()", at == 0 ? "" : ", ", at);
    }
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("const k: usize = 1\nenum E {{ c({}) }}\nstruct S {{ {} }}\n",
                              payload, fields)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// The type that a use of a constant made of literals takes is found once for each of its parts and
// what is asked of it, however many constants and uses share the part.
TEST(AnalysisScaling, ManyUsesOfNestedConstantsOfLiterals) {
    std::string constants{"const a0 = 0\n"};
    std::string uses;
    for (std::size_t at = 1; at < kSize; ++at) {
        std::format_to(std::back_inserter(constants), "const a{} = [a{}]\n", at, at - 1);
        std::format_to(std::back_inserter(uses), "    _ = a{}\n    _ = a{}\n", kSize - 1, at);
    }
    EXPECT_EQ(type_errors(std::format("{}fn g() {{\n{}}}\n", constants, uses)),
              std::vector<Reported>{});
}

// The result of each call is the same type though no two calls bind the same: it is made once, for
// what the calls bind of the parameters that it mentions. Nothing fixes those, so each call is
// NX0405 once.
TEST(AnalysisScaling, ManyDistinctGenericCallsWithOneLongResult) {
    const std::string parameters = numbered("A", "");
    std::string calls;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(calls), "fn c{0}(x: [u8; {0}]) {{ _ = make(x) }}\n", at);
    }
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("struct Many<{0}> {{}}\n"
                              "fn make<{0}, B>(x: B) -> Many<{0}> {{ return make(x) }}\n{1}",
                              parameters, calls)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// The most memory that the process has committed, in bytes. CTest runs each discovered test in a
// process of its own, so in one test the peak is that of the test.
[[nodiscard]] std::optional<std::size_t> peak_memory() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) == 0) {
        return std::nullopt;
    }
    return counters.PeakPagefileUsage;
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(usage.ru_maxrss) * 1024;
#endif
}

// The bound on the peak memory of the tests of instances with many type arguments.
constexpr std::size_t kInstanceMemoryLimit = std::size_t{1536} * 1024 * 1024;

// Type checks the program, and records how long that took and the peak memory, which it bounds.
[[nodiscard]] Typed measured_check(std::string text) {
    const auto started = std::chrono::steady_clock::now();
    Typed typed = type_check({{.path = "main", .text = std::move(text)}});
    const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - started;
    const std::optional<std::size_t> peak = peak_memory();
    EXPECT_TRUE(peak.has_value());
    EXPECT_LE(peak.value_or(0), kInstanceMemoryLimit);
    const std::string seconds = std::format("{:.1f}", taken.count());
    const std::string mebibytes = std::format("{}", peak.value_or(0) / (std::size_t{1024} * 1024));
    testing::Test::RecordProperty("type_check_seconds", seconds);
    testing::Test::RecordProperty("peak_mebibytes", mebibytes);
    std::println("type_check: {} s, peak: {} MiB", seconds, mebibytes);
    return typed;
}

// The types recorded for the calls of the only module, in the order of their expressions.
[[nodiscard]] std::vector<nex::analysis::TypeRef> types_of_calls(const Typed& typed) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    const nex::analysis::ModuleTypes& tables = typed.analysis.modules.front();
    std::vector<nex::analysis::TypeRef> found;
    for (std::uint32_t id = 0; id < tree.expr_count(); ++id) {
        const auto& info = tables.expressions[id];
        if (std::holds_alternative<nex::Call>(tree.expr(nex::ExprId{.index = id}).data) && info) {
            found.push_back(info->type);
        }
    }
    return found;
}

// Whether the two lists, of one shape, differ at position 0 and nowhere else. Equal parts are one
// node, so only the path to that position is looked at.
[[nodiscard]] bool differ_in_first_alone(const nex::analysis::TypeTable& types,
                                         nex::analysis::ListRef one, nex::analysis::ListRef other) {
    while (true) {
        const nex::analysis::ListNode left = types.list_node(one);
        const nex::analysis::ListNode right = types.list_node(other);
        if (left.size != right.size || left.height != right.height || left.count != right.count ||
            left.items[0] == right.items[0] ||
            !std::ranges::equal(std::span{left.items}.subspan(1),
                                std::span{right.items}.subspan(1))) {
            return false;
        }
        if (left.height == 0) {
            return true;
        }
        one = nex::analysis::child_at(left, 0);
        other = nex::analysis::child_at(right, 0);
    }
}

// The type is [element; length].
void expect_array(const nex::analysis::TypeTable& types, nex::analysis::TypeRef type,
                  nex::analysis::TypeKind element, std::size_t length) {
    ASSERT_EQ(types.get(type).kind, nex::analysis::TypeKind::array);
    ASSERT_EQ(types.get(type).length, length);
    ASSERT_EQ(types.get(types.argument(type, 0)).kind, element);
}

// The instance of the call of c{at}: it has [u8; at + 1] first, and the other arguments of the
// first instance.
void expect_instance(const nex::analysis::TypeTable& types, nex::analysis::TypeRef instance,
                     std::size_t at, nex::analysis::TypeRef first) {
    ASSERT_EQ(types.arity(instance), kSize);
    expect_array(types, types.argument(instance, 0), nex::analysis::TypeKind::u8, at + 1);
    for (const std::size_t position : {std::size_t{1}, kSize / 2, kSize - 1}) {
        ASSERT_EQ(types.argument(instance, position), types.argument(first, position));
    }
    ASSERT_TRUE(at == 0 || differ_in_first_alone(types, types.get(instance).arguments,
                                                 types.get(first).arguments));
}

// Each call gives an instance of its own.
void expect_distinct_instances(const Typed& typed) {
    const std::vector<nex::analysis::TypeRef> instances = types_of_calls(typed);
    ASSERT_EQ(instances.size(), kSize);
    EXPECT_EQ(std::set(instances.begin(), instances.end()).size(), kSize);
    for (std::size_t at = 0; at < kSize && !testing::Test::HasFatalFailure(); ++at) {
        expect_instance(typed.analysis.types, instances[at], at, instances.front());
    }
}

// Every call gives an instance of its own, of as many type arguments as the function has
// parameters. The instances share the lists of their arguments, so a call costs no more for many
// parameters.
TEST(AnalysisScaling, ManyCallsThatEachGiveAnotherInstanceWithManyArguments) {
    const std::string parameters = numbered("A", "");
    std::string calls;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(calls), "fn c{}(x: [u8; {}]) {{ _ = make(x) }}\n", at,
                       at + 1);
    }
    const Typed typed = measured_check(std::format(
        "struct Many<{0}> {{}}\nfn make<{0}>(x: A0) -> Many<{0}> {{ return Many {{ }} }}\n{1}",
        parameters, calls));
    // The unfixed parameters of each call.
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
    EXPECT_LE(typed.analysis.types.lists(), 16 * kSize);
    EXPECT_LE(typed.analysis.types.size(), (4 * kSize) + (2 * kSize) + 100);
    expect_distinct_instances(typed);
}

// The function c{at}, which uses the instance that a call gives in one of nine ways.
[[nodiscard]] std::string use_of_an_instance(std::size_t at) {
    const std::string x = std::format("x: [u8; {}]", at + 1);
    const std::string y = std::format("y: [u16; {}]", at + 1);
    switch (at % 9) {
        case 0:  // a parameter in another position
            return std::format("fn c{}({}) {{ _ = middle(x) }}\n", at, x);
        case 1:  // several bound parameters
            return std::format("fn c{}({}, {}) {{ _ = ends(x, y) }}\n", at, x, y);
        case 2:  // nested occurrences
            return std::format("fn c{}({}) {{ _ = nested(x) }}\n", at, x);
        case 3:  // a result passed to a generic call
            return std::format("fn c{}({}) {{ _ = take(first(x)) }}\n", at, x);
        case 4:  // assignment and comparison: a mismatch, which is spelled
            return std::format("fn c{}({}, {}) {{\n    var m = first(x)\n    m = first(y)\n}}\n",
                               at, x, y);
        case 5:  // member access
            return std::format("fn c{}({}) -> usize {{ return first(x).f.len }}\n", at, x);
        case 6:  // match
            return std::format(
                "fn c{}({}) -> usize {{ return match pick(x) {{ .a(v) => v.len, .b => 0 }} }}\n",
                at, x);
        case 7:  // bindings of every parameter from both the argument and the expected type
            return std::format("fn c{}({}) {{\n    var m = first(x)\n    m = take(m)\n}}\n", at, x);
        default:  // compatible lists that differ almost everywhere
            return std::format("fn c{}({}) {{\n    let v = first(x)\n    let w: W = v\n}}\n", at,
                               x);
    }
}

// The type parameters of the functions of the uses of an instance.
constexpr std::size_t kUsedParameters = 20'000;

// A position of an instance that an argument binds, to [element; at + 1] in c{at}.
struct Given {
    std::size_t position;
    nex::analysis::TypeKind element;
};

// Of the positions that are looked at, those given hold their arrays, and nothing fixes the
// others.
void expect_given(const nex::analysis::TypeTable& types, nex::analysis::TypeRef instance,
                  std::size_t at, std::initializer_list<Given> given) {
    ASSERT_EQ(types.arity(instance), kUsedParameters);
    for (const std::size_t position :
         {std::size_t{0}, std::size_t{1}, kUsedParameters / 2, kUsedParameters - 1}) {
        const nex::analysis::TypeRef argument = types.argument(instance, position);
        const auto* found = std::ranges::find(given, position, &Given::position);
        if (found == given.end()) {
            ASSERT_EQ(types.get(argument).kind, nex::analysis::TypeKind::error);
        } else {
            expect_array(types, argument, found->element, at + 1);
        }
    }
}

// The instance of nested: Option<A1> and [A2; 3] before A2 and what follows, and x is A1.
void expect_nested(const nex::analysis::TypeTable& types, nex::analysis::TypeRef instance,
                   std::size_t at) {
    ASSERT_EQ(types.arity(instance), kUsedParameters);
    const nex::analysis::TypeRef option = types.argument(instance, 0);
    ASSERT_EQ(types.get(option).kind, nex::analysis::TypeKind::option);
    expect_array(types, types.argument(option, 0), nex::analysis::TypeKind::u8, at + 1);
    expect_array(types, types.argument(instance, 1), nex::analysis::TypeKind::error, 3);
    ASSERT_EQ(types.get(types.argument(instance, kUsedParameters - 1)).kind,
              nex::analysis::TypeKind::error);
}

// The types of the calls of c{at}, in the order of their expressions.
void expect_use(const nex::analysis::TypeTable& types,
                std::span<const nex::analysis::TypeRef> calls, std::size_t at) {
    using nex::analysis::TypeKind;
    const Given first{.position = 0, .element = TypeKind::u8};
    switch (at % 9) {
        case 0:
            expect_given(types, calls[0], at,
                         {{.position = kUsedParameters / 2, .element = TypeKind::u8}});
            break;
        case 1:
            expect_given(types, calls[0], at,
                         {first, {.position = kUsedParameters - 1, .element = TypeKind::u16}});
            break;
        case 2:
            expect_nested(types, calls[0], at);
            break;
        case 3:  // first and take give the one instance
        case 7:
            ASSERT_EQ(calls[0], calls[1]);
            expect_given(types, calls[0], at, {first});
            break;
        case 4:
            expect_given(types, calls[0], at, {first});
            expect_given(types, calls[1], at, {{.position = 0, .element = TypeKind::u16}});
            break;
        default:
            expect_given(types, calls[0], at, {first});
            break;
    }
}

// The instances of the uses are those of their forms, and no two uses share one.
void expect_instances_of_uses(const Typed& typed) {
    const std::vector<nex::analysis::TypeRef> calls = types_of_calls(typed);
    std::set<nex::analysis::TypeRef> seen;
    std::size_t instances = 0;
    std::size_t next = 5;  // after the calls of the declarations
    for (std::size_t at = 0; at < kSize && !testing::Test::HasFatalFailure(); ++at) {
        const std::size_t form = at % 9;
        const std::size_t count = form == 3 || form == 4 || form == 7 ? 2 : 1;
        ASSERT_LE(next + count, calls.size());
        const auto of_use = std::span{calls}.subspan(next, count);
        expect_use(typed.analysis.types, of_use, at);
        seen.insert(of_use.begin(), of_use.end());
        instances += form == 4 ? 2 : 1;
        next += count;
    }
    ASSERT_EQ(next, calls.size());
    EXPECT_EQ(seen.size(), instances);
}

// Calls that give instances with many arguments, and what is then done with them: each costs what
// it binds, not what the instance holds. Nothing fixes most parameters of the calls, and the
// fifth of the nine forms has another mistake too. W goes with each instance: a parameter that
// nothing fixes goes with u8.
TEST(AnalysisScaling, ManyCallsThatUseInstancesWithManyArguments) {
    constexpr std::size_t kParameters = kUsedParameters;
    const std::string a = numbered("A", "", kParameters);
    const std::string b = numbered("B", "", kParameters);
    std::string nested{"Option<A1>, [A2; 3]"};
    for (std::size_t at = 2; at < kParameters; ++at) {
        std::format_to(std::back_inserter(nested), ", A{}", at);
    }
    std::string any{"[u8; 1]"};
    for (std::size_t at = 1; at < kParameters; ++at) {
        any += ", u8";
    }
    std::string text =
        std::format("struct Many<{0}> {{ f: A0 }}\n"
                    "enum Pick<{0}> {{ a(A0), b }}\n"
                    "fn first<{0}>(x: A0) -> Many<{0}> {{ return first(x) }}\n"
                    "fn middle<{0}>(x: A{1}) -> Many<{0}> {{ return middle(x) }}\n"
                    "fn ends<{0}>(x: A0, y: A{2}) -> Many<{0}> {{ return ends(x, y) }}\n"
                    "fn nested<{0}>(x: A1) -> Many<{3}> {{ return nested(x) }}\n"
                    "fn take<{4}>(m: Many<{4}>) -> Many<{4}> {{ return m }}\n"
                    "fn pick<{0}>(x: A0) -> Pick<{0}> {{ return pick(x) }}\n"
                    "type W = Many<{5}>\n",
                    a, kParameters / 2, kParameters - 1, nested, b, any);
    for (std::size_t at = 0; at < kSize; ++at) {
        text += use_of_an_instance(at);
    }
    const Typed typed = measured_check(std::move(text));
    // An NX0405 for each call that nothing fixes, and an NX0401 for each function of the fifth
    // form, of which the first are kept.
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
    EXPECT_LE(typed.analysis.types.lists(), 64 * kSize);
    EXPECT_LE(typed.analysis.types.size(), (4 * kSize) + (2 * kParameters) + 100);
    expect_instances_of_uses(typed);
}

// An index finds its element without a walk down the spreads that hold it.
TEST(AnalysisScaling, ManyIndexesIntoALongChainOfSpreads) {
    std::string constants{"const a0: [usize; 1] = [0]\n"};
    std::string asserts;
    for (std::size_t at = 1; at < kSize; ++at) {
        std::format_to(std::back_inserter(constants), "const a{0}: [usize; {1}] = [..a{2}, {0}]\n",
                       at, at + 1, at - 1);
        std::format_to(std::back_inserter(asserts), "comptime assert(a{}[{}] == {})\n", kSize - 1,
                       at, at);
    }
    EXPECT_EQ(type_errors(constants + asserts), std::vector<Reported>{});
}

// The same where each spread is last, and the chain has a short spread beside the long one.
TEST(AnalysisScaling, ManyIndexesIntoALongChainOfSpreadsThatGrowsAtTheFront) {
    std::string constants{"const two: [usize; 2] = [1, 2]\nconst a0: [usize; 1] = [0]\n"};
    std::string asserts;
    for (std::size_t at = 1; at < kSize; ++at) {
        std::format_to(std::back_inserter(constants),
                       "const a{0}: [usize; {1}] = [{0}, ..two, ..a{2}]\n", at, (3 * at) + 1,
                       at - 1);
        std::format_to(std::back_inserter(asserts), "comptime assert(a{}[{}] == {})\n", kSize - 1,
                       3 * (kSize - 1 - at), at);
    }
    EXPECT_EQ(type_errors(constants + asserts), std::vector<Reported>{});
}

// Array literals of many elements and many spreads: each literal is looked at a few times only.
TEST(AnalysisScaling, AnArrayLiteralOfManyElements) {
    const std::string zeros = repeated("0, ");
    EXPECT_EQ(type_errors(std::format("fn g(a: u8) {{\n"
                                      "    let x: [u8; {}] = [{}]\n"
                                      "    let y = [{}a]\n"
                                      "    let z: [u8; {}] = [..y, ..x]\n"
                                      "    _ = [{}]\n"
                                      "}}\n",
                                      kSize, zeros, zeros, (2 * kSize) + 1, repeated("[0], "))),
              std::vector<Reported>{});
}

TEST(AnalysisScaling, ManySpreadsOfAnArray) {
    EXPECT_EQ(type_errors(std::format("fn g(a: [u8; 2]) {{\n    let x: [u8; {}] = [{}]\n}}\n",
                                      2 * kSize, repeated("..a, "))),
              std::vector<Reported>{});
}

// An alias of an Option of an Option and so on, kSize deep.
[[nodiscard]] std::string long_type() {
    std::string aliases{"type A0 = u8\n"};
    for (std::size_t at = 1; at < kSize; ++at) {
        std::format_to(std::back_inserter(aliases), "type A{} = Option<A{}>\n", at, at - 1);
    }
    std::format_to(std::back_inserter(aliases), "type Long = A{}\n", kSize - 1);
    return aliases;
}

// A view is formed and refused without a walk of the element type for each.
TEST(AnalysisScaling, ManyViewsFormedFromALongType) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("{}fn take_view(v: View<Long>) {{}}\n"
                                         "fn of<T>(v: View<T>) {{}}\n"
                                         "fn other(v: View<u8>) {{}}\n"
                                         "fn g(a: [Long; 2], b: Vec<Long>) {{\n{}{}}}\n",
                                         long_type(), repeated("    take_view(a)\n    of(b)\n"),
                                         repeated("    other(a)\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

TEST(AnalysisScaling, ManyIndexesAndSpreadsOfALongType) {
    EXPECT_EQ(
        type_errors(std::format("{}fn g(a: [Long; 2]) {{\n{}}}\n", long_type(),
                                repeated("    _ = a[1..]\n    _ = a[0]\n    _ = [..a, a[0]]\n"))),
        std::vector<Reported>{});
}

// Whether the element is Copy is found once.
TEST(AnalysisScaling, ManyGetsOfALongElement) {
    EXPECT_EQ(type_errors(std::format("{}fn g(v: View<Long>) {{\n{}}}\n", long_type(),
                                      repeated("    _ = v.get(0)\n"))),
              std::vector<Reported>{});
}

// A chain of types asked for one by one: what is found of a part is kept, not only of the whole.
TEST(AnalysisScaling, ManyGetsOfManyElementTypes) {
    std::string functions;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(functions),
                       "fn g{0}(v: View<A{0}>) {{\n    _ = v.get(0)\n}}\n", at);
    }
    EXPECT_EQ(type_errors(long_type() + functions), std::vector<Reported>{});
}

// The arms c0, c1 and so on, each with the same value.
[[nodiscard]] std::string arms_of_cases(std::string_view value) {
    std::string arms;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(arms), "        .c{} => {},\n", at, value);
    }
    return arms;
}

// Every case is named: one row for each, which is the work limit and not over it. Each arm forms a
// view of its own.
TEST(AnalysisScaling, AMatchNamingEveryCaseOfAnEnumWithManyCases) {
    EXPECT_EQ(type_errors(std::format("{}enum E {{ {} }}\nfn g(e: E, a: [Long; 1]) {{\n"
                                      "    let v: View<Long> = match e {{\n{}    }}\n}}\n",
                                      long_type(), numbered("c", ""), arms_of_cases("a"))),
              std::vector<Reported>{});
}

// A match costs what its arms cost, not what the enum of its scrutinee holds.
TEST(AnalysisScaling, ManyMatchesOnAnEnumWithManyCases) {
    std::string uses;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(uses), "    _ = match e {{ .c{} => 1, _ => 2 }}\n", at);
    }
    EXPECT_EQ(
        type_errors(std::format("enum E {{ {} }}\nfn g(e: E) {{\n{}}}\n", numbered("c", ""), uses)),
        std::vector<Reported>{});
}

// A row is not held against each matrix that is covered already: 30,000 wildcard arms after
// 30,000 arms that cover a case each would else be 900,000,000 looks.
TEST(AnalysisScaling, ManyWildcardArmsAfterEveryCaseIsCovered) {
    constexpr std::size_t kCases = 30'000;
    std::string first;
    std::string second;
    std::string match_arms;
    for (std::size_t at = 0; at < kCases; ++at) {
        std::format_to(std::back_inserter(first), "{}a{}", at == 0 ? "" : ", ", at);
        std::format_to(std::back_inserter(second), "{}b{}", at == 0 ? "" : ", ", at);
        std::format_to(std::back_inserter(match_arms), "        .p(.a{}, _) => 1,\n", at);
    }
    for (std::size_t at = 0; at < kCases; ++at) {
        std::format_to(std::back_inserter(match_arms), "        .p(_, .b{}) => 1,\n", at);
    }
    EXPECT_EQ(type_errors(std::format("enum A {{ {} }}\nenum B {{ {} }}\nenum P {{ p(A, B) }}\n"
                                      "fn g(x: P) {{\n    _ = match x {{\n{}    }}\n}}\n",
                                      first, second, match_arms)),
              std::vector<Reported>{});
}

// Where nothing is expected, the sources of the arms are found once, with the patterns bound
// before.
TEST(AnalysisScaling, ASumOfManyMatchesWhoseBindingsAreReceivers) {
    constexpr std::string_view kTerm{"match x { .one(p) => p.n(), _ => 0 }"};
    std::string sum{kTerm};
    for (std::size_t at = 1; at < kSize; ++at) {
        sum += " + ";
        sum += kTerm;
    }
    EXPECT_EQ(type_errors(std::format("struct P {{\n    fn n() -> u8 {{ return 1 }}\n}}\n"
                                      "enum C {{ one(P), none }}\n"
                                      "fn g(x: C, a: u8) {{\n    _ = {} + a\n}}\n",
                                      sum)),
              std::vector<Reported>{});
}

// Whether a path ends is found once for each statement, however long the chain of else-ifs and
// however deep the catch blocks.
TEST(AnalysisScaling, ALongElseIfChainThatReturnsOnEveryPath) {
    EXPECT_EQ(type_errors(std::format("fn g(c: bool) -> u8 {{\n    if c {{ return 1 }}{} else "
                                      "{{ return 2 }}\n}}\n",
                                      repeated(" else if c { return 1 }"))),
              std::vector<Reported>{});
}

TEST(AnalysisScaling, ManyCatchBlocksAndPropagations) {
    EXPECT_EQ(type_errors(
                  std::format("enum E {{ bad }}\nfn f() -> u8 throws(E) {{ return 1 }}\n"
                              "fn g(c: bool) throws(E) {{\n{}}}\n",
                              repeated("    _ = f() catch { if c { return } else { throw .bad } }\n"
                                       "    _ = f()?\n    if c { return }\n"))),
              std::vector<Reported>{});
}

// What fallible functions the tests of result handling call.
constexpr std::string_view kFallible{"enum E { bad }\nfn f() -> u8 throws(E) { return 1 }\n"};

// The lines made by writing the number of each into the pattern.
[[nodiscard]] std::string numbered_lines(std::size_t count, std::string_view pattern) {
    std::string text;
    for (std::size_t at = 0; at < count; ++at) {
        std::vformat_to(std::back_inserter(text), pattern, std::make_format_args(at));
        text += '\n';
    }
    return text;
}

// Each arm of a long chain handles one result, so each is dropped on the other paths.
TEST(AnalysisScaling, ManyResultsAcrossALongElseIfChain) {
    std::string chain{"    if c { }"};
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(chain), " else if c {{ _ = r{} }}", at);
    }
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("{}fn g(c: bool) {{\n{}{}\n}}\n", kFallible,
                                         numbered_lines(kSize, "    let r{0} = f()"), chain)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// The result goes down one binding in each iteration, so to walk the loop again until nothing
// changes would take as many rounds as there are bindings.
TEST(AnalysisScaling, AResultCarriedRoundALoopThroughManyBindings) {
    std::string moves;
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(moves), "        a{} = a{}\n", at, at + 1);
    }
    EXPECT_EQ(type_errors(std::format("{}fn g() {{\n{}{}    for i in 0..2 {{\n{}        a{} = f()\n"
                                      "    }}\n{}}}\n",
                                      kFallible, numbered_lines(kSize + 1, "    var a{0} = f()"),
                                      numbered_lines(kSize + 1, "    _ = a{0}"), moves, kSize,
                                      numbered_lines(kSize + 1, "    _ = a{0}"))),
              (std::vector<Reported>{
                  {.code = "NX0501", .module = "main", .line = 3 + (2 * (kSize + 1)) + 2}}));
}

// A return looks only at what it has not seen, not at every result in scope.
TEST(AnalysisScaling, ManyReturnsWithManyUnhandledResults) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format(
              "{}fn g(c: bool, {}) {{\n{}{}}}\n", kFallible, numbered("take p", ": Result<u8, E>"),
              numbered_lines(kSize, "    let r{0} = f()"), repeated("    if c { return }\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A loop costs what it may give a result to, not all that is in scope or that it handles.
TEST(AnalysisScaling, ManyLoopsAmongManyResults) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("{}fn g() {{\n{}{}}}\n", kFallible,
                              numbered_lines(kSize, "    var r{0} = f()"),
                              numbered_lines(kSize, "    for i in 0..1 {{ _ = r{0} }}"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// Nesting as deep as the parser allows: a change is carried out of a block only where the paths
// then differ from before it.
TEST(AnalysisScaling, ManyResultsHandledDeepInNestedBlocks) {
    constexpr std::size_t kNests = 200;
    std::string open;
    std::string close;
    for (std::size_t at = 0; at < kNests; ++at) {
        open += at % 2 == 0 ? "    if c {\n" : "    for i in 0..1 {\n";
        close += "    }\n";
    }
    EXPECT_EQ(type_errors(std::format("{}fn g(c: bool) {{\n{}{}{}{}{}}}\n", kFallible,
                                      numbered_lines(kSize, "    var r{0} = f()"), open,
                                      numbered_lines(kSize, "    _ = r{0}\n    r{0} = f()"), close,
                                      numbered_lines(kSize, "    _ = r{0}"))),
              std::vector<Reported>{});
}

// The right operand of each && is a path of its own.
TEST(AnalysisScaling, ALongChainOfOperatorsThatHandleResults) {
    std::string chain{"true"};
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(chain), " && (r{} catch false)", at);
    }
    const Typed typed = type_check(
        {{.path = "main",
          .text = std::format("enum E {{ bad }}\nfn f() -> bool throws(E) {{ return true }}\n"
                              "fn g() {{\n{}    _ = {}\n}}\n",
                              numbered_lines(kSize, "    let r{0} = f()"), chain)}});
    // Each is handled on one of two paths only.
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// The value is left open, and each default on the way to it has a form that is no constant one.
TEST(AnalysisScaling, AFormThatIsNoConstantInEachOfALongChainToAnOpenValue) {
    std::string text{"struct Box<T> { value: T }\n"
                     "const b: Box<usize> = Box { value: 3 }\n"
                     "fn helper() -> usize { return 1 }\n"};
    for (std::size_t at = 0; at < kSize; ++at) {
        std::format_to(std::back_inserter(text),
                       "struct D{} {{ m: usize = D{} {{ }}.m + helper() }}\n", at, at + 1);
    }
    std::format_to(std::back_inserter(text),
                   "struct D{} {{ m: usize = b.value + helper() }}\nconst x = D0 {{ }}.m\n", kSize);
    EXPECT_EQ(type_errors(text),
              (std::vector<Reported>{{.code = "NX0701", .module = "main", .line = kSize + 5}}));
}

// Text that is count of open, then the middle, then count of close.
[[nodiscard]] std::string nested(std::string_view open, std::string_view middle,
                                 std::string_view close, std::size_t count) {
    std::string text;
    for (std::size_t at = 0; at < count; ++at) {
        text += open;
    }
    text += middle;
    for (std::size_t at = 0; at < count; ++at) {
        text += close;
    }
    return text;
}

// A use inside a use that waits for it, and a case inside a case that cannot be named yet, are
// each finished once: a depth of them around many values costs what the values do.
TEST(AnalysisScaling, GenericUsesAndCasesNestedDeepAroundManyValues) {
    constexpr std::size_t kDepth = 200;
    std::string values{".some(x)"};
    for (std::size_t at = 1; at < kSize; ++at) {
        values += ", .none";
    }
    const std::string program =
        std::format("struct Box<T> {{ v: T }}\n"
                    "struct Pair<T, S> {{ t: T, s: S }}\n"
                    "fn mk<A, B>(take a: A) -> Pair<A, B> {{ return mk(a) }}\n"
                    "fn id<T>(take a: Box<T>) -> Box<T> {{ return a }}\n"
                    "fn boxes<T>(take a: Box<T>, take b: Pair<T, u8>) {{}}\n"
                    "fn opts<T>(take a: Option<T>, take b: Pair<T, u8>) {{}}\n"
                    "fn f(x: u8, big: [Option<u8>; {}], deep: {}) {{\n"
                    "    boxes({}, mk(big))\n"
                    "    opts({}, mk(deep))\n"
                    "}}\n",
                    kSize, nested("Option<", "u8", ">", kDepth - 1),
                    nested("id(", std::format("Box {{ v: [{}] }}", values), ")", kDepth),
                    nested(".some(", "x", ")", kDepth));
    EXPECT_EQ(type_errors(program), std::vector<Reported>{});

    // The same for array literals whose spreads are typed once what they spread is solved.
    std::string elements{"..arr1()"};
    for (std::size_t at = 1; at < kSize; ++at) {
        elements += ", x";
    }
    const std::string spreads =
        std::format("struct Pair<T, S> {{ t: T, s: S }}\n"
                    "fn mk<A, B>(take a: A) -> Pair<A, B> {{ return mk(a) }}\n"
                    "fn arr1<U>() -> [U; 1] {{ return arr1() }}\n"
                    "fn seen<T>(v: View<T>, take b: Pair<T, u8>) {{}}\n"
                    "fn f(x: u8) {{\n"
                    "    seen({}, mk(x))\n"
                    "}}\n",
                    nested("[..", std::format("[{}]", elements), "]", kDepth));
    EXPECT_EQ(type_errors(spreads), std::vector<Reported>{});
}

// A condition travels along a chain of generic functions that each pass their parameter on, to the
// one call that binds the first to a Result: once, whatever the length of the chain.
TEST(AnalysisScaling, AChainOfGenericFunctionsThatPassOnTheirParameterIsReportedOnce) {
    std::string text{"enum E { bad }\nfn f() -> u8 throws(E) { return 1 }\n"};
    for (std::size_t at = 0; at + 1 < kSize; ++at) {
        std::format_to(std::back_inserter(text), "fn c{0}<T>(take v: T) {{ c{1}(v) }}\n", at,
                       at + 1);
    }
    std::format_to(std::back_inserter(text),
                   "fn c{}<T>(take v: T) {{\n}}\nfn g() {{\n    c0(f())\n}}\n", kSize - 1);
    EXPECT_EQ(type_errors(text),
              (std::vector<Reported>{{.code = "NX0501", .module = "main", .line = kSize + 5}}));
}

// The same chain closed into a ring: the last function passes its parameter on only on one path, so
// that it drops the value on the other, and that condition goes round the ring to its own caller.
TEST(AnalysisScaling, ARingOfGenericFunctionsThatPassOnTheirParameterIsReportedOnce) {
    std::string text{"enum E { bad }\nfn f() -> u8 throws(E) { return 1 }\n"};
    for (std::size_t at = 0; at + 1 < kSize; ++at) {
        std::format_to(std::back_inserter(text), "fn c{0}<T>(take v: T, n: u8) {{ c{1}(v, n) }}\n",
                       at, at + 1);
    }
    std::format_to(std::back_inserter(text),
                   "fn c{}<T>(take v: T, n: u8) {{ if n > 0 {{ c0(v, n) }} }}\n"
                   "fn g() {{\n    c0(f(), 1)\n}}\n",
                   kSize - 1);
    EXPECT_EQ(type_errors(text),
              (std::vector<Reported>{{.code = "NX0501", .module = "main", .line = kSize + 4}}));
}

// A type that drops its parameter, written many times with a Result for it: one report, for the
// first of them.
TEST(AnalysisScaling, ManyUsesOfOneInstanceThatTakesNoResultAreReportedOnce) {
    EXPECT_EQ(type_errors(std::format(
                  "{}struct Box<T> {{\n    fn put(take x: T) {{\n    }}\n}}\n"
                  "{}",
                  kFallible, numbered_lines(kSize, "fn c{0}(b: Box<Result<u8, E>>) {{\n}}"))),
              (std::vector<Reported>{{.code = "NX0501", .module = "main", .line = 7}}));
}

// A function that drops its parameter, called with a Result at each of the uses: each is reported,
// and the report of one costs what the uses of the function cost, not the uses of its parameters.
TEST(AnalysisScaling, ManyCallsOfAGenericThatDropsItsParameterAreEachReported) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("{}fn sink<T>(take v: T) {{\n}}\nfn g() {{\n{}}}\n",
                                         kFallible, repeated("    sink(f())\n"))}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// A call through a constraint to a method with many type parameters costs what the list of its type
// arguments has that is new, not the arguments: the list is read once, whichever calls share it.
TEST(AnalysisScaling, ManyCallsThroughAConstraintToAMethodWithManyTypeParameters) {
    const std::string parameters = numbered("A", "");
    std::string arguments{"u8"};
    for (std::size_t at = 1; at < kSize; ++at) {
        arguments += ", u8";
    }
    EXPECT_EQ(type_errors(std::format("struct Many<{0}> {{}}\n"
                                      "type Bytes = Many<{1}>\n"
                                      "interface Big {{\n"
                                      "    fn same<{0}>(m: Many<{0}>) -> u8\n"
                                      "}}\n"
                                      "fn g<T: Big>(x: T, m: Bytes) {{\n{2}}}\n",
                                      parameters, arguments, repeated("    _ = x.same(m)\n"))),
              std::vector<Reported>{});
}

// The instances of c{at}, one for each function, with the types of a new array each: up to the
// limit of 10,000 they are listed, and the next one is NX0605 in the function that asks for it.
[[nodiscard]] Typed instances_of_functions(std::size_t count) {
    std::string text{"fn id<T>(x: T) -> u8 {\n    return 0\n}\n"};
    for (std::size_t at = 0; at < count; ++at) {
        std::format_to(std::back_inserter(text), "fn c{0}(x: [u8; {1}]) {{ _ = id(x) }}\n", at,
                       at + 1);
    }
    return type_check({{.path = "main", .text = std::move(text)}});
}

TEST(AnalysisScaling, ManyInstancesUpToTheLimit) {
    const Typed at_the_limit = instances_of_functions(nex::analysis::kMaxInstances);
    EXPECT_EQ(at_the_limit.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(at_the_limit.analysis.instances.size(), nex::analysis::kMaxInstances);

    const Typed past = instances_of_functions(nex::analysis::kMaxInstances + 1);
    // The first function is on line 4, so the last is on line 4 + kMaxInstances.
    EXPECT_EQ(names_fixture::reported_of(past.checked, past.analysis.diagnostics),
              (std::vector<Reported>{
                  {.code = "NX0605", .module = "main", .line = 4 + nex::analysis::kMaxInstances}}));
    EXPECT_EQ(past.analysis.instances.size(), nex::analysis::kMaxInstances);
}

// The instances of a function with many type parameters, each given another type for the last one:
// an instance costs the path of the list that changed, and the types that it reaches too.
TEST(AnalysisScaling, ManyInstancesWithManyArguments) {
    constexpr std::size_t kInstances = 4'000;
    const std::string parameters = numbered("B", "");
    std::string rest;  // B1 to the last
    for (std::size_t at = 1; at < kSize; ++at) {
        std::format_to(std::back_inserter(rest), ", B{}", at);
    }
    std::string bytes{"u8"};
    for (std::size_t at = 1; at < kSize; ++at) {
        bytes += ", u8";
    }
    std::string text =
        std::format("struct Many<{0}> {{\n    f: A0\n}}\n"
                    "type W = Many<{1}>\n"
                    "fn set0<{2}, X>(take m: Many<{2}>, take x: X) -> Many<X{3}> {{\n"
                    "    return set0(take m, x)\n"
                    "}}\n",
                    numbered("A", ""), bytes, parameters, rest);
    for (std::size_t at = 0; at < kInstances; ++at) {
        std::format_to(std::back_inserter(text),
                       "fn c{0}(take m: W, take x: [u8; {1}]) {{ _ = set0(m, x) }}\n", at, at + 1);
    }
    const Typed typed = measured_check(std::move(text));
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    // set0 once for each function, the types that its result gives, and W.
    const std::vector<nex::analysis::Instance>& instances = typed.analysis.instances;
    EXPECT_EQ(instances.size(), (2 * kInstances) + 1);
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> distinct;
    for (const nex::analysis::Instance& instance : instances) {
        distinct.emplace(instance.declaration.index, instance.type_arguments.index,
                         instance.arguments.index);
    }
    EXPECT_EQ(distinct.size(), instances.size());
}

// An array of many catches that each wait for the use to solve the failure of their operand, and
// each of whose handlers is then wrong: the handlers are typed again once, and each is reported
// once. Finding the handler of a held report costs a search, not a pass over all the handlers.
TEST(AnalysisScaling, ManyCatchesInOneCallThatEachTypeTheirHandlerAgainAndAreWrong) {
    std::string elements;
    for (std::size_t at = 0; at < kSize; ++at) {
        elements += at == 0 ? "" : ", ";
        elements += "rh() catch |e| x + true";
    }
    const Typed typed =
        type_check({{.path = "main",
                     .text = std::format("struct Box<T> {{ v: T }}\n"
                                         "struct Pair<T, S> {{ t: T, s: S }}\n"
                                         "fn mk<A, B>(take a: A) -> Pair<A, B> {{ return mk(a) }}\n"
                                         "fn many<T>(take a: [T; {0}], take b: Pair<T, u8>) {{}}\n"
                                         "fn rh<U>() -> Result<U, Box<U>> {{ return rh() }}\n"
                                         "fn f(x: u8) {{\n    many([{1}], mk(x))\n}}\n",
                                         kSize, elements)}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), nex::kDefaultMaxDiagnostics + 1);
}

// Many parameters of one large interface, each asking for one member, cost what each asks for: the
// methods of the interface are not listed again for each parameter. What is kept for that would be
// the product of the two, which the bound on memory forbids.
TEST(AnalysisScaling, ManyParametersOfOneLargeInterfaceEachCallingOne) {
    constexpr std::size_t kCount = 5'000;
    std::string methods;
    std::string functions;
    for (std::size_t at = 0; at < kCount; ++at) {
        std::format_to(std::back_inserter(methods), "    fn m{}() -> u8\n", at);
        std::format_to(std::back_inserter(functions),
                       "fn f{0}<T: Big>(x: T) {{\n    _ = x.m{0}()\n}}\n", at);
    }
    const Typed typed =
        measured_check(std::format("interface Big {{\n{}}}\n{}", methods, functions));
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
}

}  // namespace
