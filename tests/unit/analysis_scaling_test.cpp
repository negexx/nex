// The cost of a call does not grow with the parameters of its function, nor that of a print with
// the cases of its enum, nor that of a diagnostic at an operator with the file. The assertion on
// time is the CTest TIMEOUT: at these sizes work that is quadratic takes minutes and linear work
// takes seconds.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"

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

}  // namespace
