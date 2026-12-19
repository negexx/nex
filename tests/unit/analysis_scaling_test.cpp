// The cost of a call does not grow with the parameters of its function, nor that of a print or a
// case with the cases of its enum, nor that of a literal or a field with the fields of its struct,
// nor that of a diagnostic at an operator with the file. The assertion on
// time is the CTest TIMEOUT: at these sizes work that is quadratic takes minutes and linear work
// takes seconds.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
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
[[nodiscard]] std::string numbered(std::string_view name, std::string_view suffix) {
    std::string text;
    for (std::size_t at = 0; at < kSize; ++at) {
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
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(typed.analysis.handoffs.size(), 3 * kSize);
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
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(typed.analysis.handoffs.size(), 2 * kSize);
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
                  "struct W {{\n    x: u8\n    fn one<U>(a: U) -> U {{ return a }}\n}}\n"
                  "fn id<T>(x: T) -> T {{ return x }}\n"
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
// what the calls bind of the parameters that it mentions.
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
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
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
                                         "fn g(a: [Long; 2], b: Buffer<Long>) {{\n{}{}}}\n",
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

}  // namespace
