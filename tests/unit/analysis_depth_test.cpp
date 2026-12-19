// Chains of 100,000 elements through everything that follows one (slice 5, task 13): containment by
// value, array aliases, if chains and constants. Each has to take linear time and a fixed stack,
// and its test has a time limit (tests/unit/CMakeLists.txt).
#include "analysis_fixture.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_errors;
using names_fixture::Reported;

constexpr std::size_t kLength = 100'000;

[[nodiscard]] Reported at_line(std::string code, std::size_t line) {
    return Reported{.code = std::move(code), .module = "main", .line = line};
}

// The structs S0 to the last, each on its line and holding the next by value; the last holds
// `last`.
[[nodiscard]] std::string struct_chain(std::string_view last) {
    std::string text;
    for (std::size_t at = 0; at + 1 < kLength; ++at) {
        text += std::format("struct S{} {{ next: S{} }}\n", at, at + 1);
    }
    text += std::format("struct S{} {{ next: {} }}\n", kLength - 1, last);
    return text;
}

// The aliases A0 to the last, each on its line and an array of the one before; A0 is of `first`.
[[nodiscard]] std::string alias_chain(std::string_view first) {
    std::string text = std::format("type A0 = [{}; 1]\n", first);
    for (std::size_t at = 1; at < kLength; ++at) {
        text += std::format("type A{} = [A{}; 1]\n", at, at - 1);
    }
    return text;
}

TEST(AnalysisDepth, LongContainmentChainsAreLinear) {
    const std::string use = "fn f(s: S0, v: View<S0>) -> S0 {\n"
                            "    _ = v.len\n"
                            "    return s\n"
                            "}\n";
    EXPECT_EQ(type_errors(struct_chain("u8") + use), std::vector<Reported>{});
    // One report for the whole cycle, at the field of the first struct on it.
    EXPECT_EQ(type_errors(struct_chain("S0")), std::vector<Reported>{at_line("NX0401", 1)});

    const std::string last = std::format("A{}", kLength - 1);
    const std::string held = std::format("struct H {{ a: {0} }}\n"
                                         "fn f(a: {0}, h: H, v: View<{0}>) -> {0} {{\n"
                                         "    let b: {0} = h.a\n"
                                         "    _ = v.len\n"
                                         "    return a\n"
                                         "}}\n",
                                         last);
    EXPECT_EQ(type_errors(alias_chain("u8") + held), std::vector<Reported>{});
    EXPECT_EQ(type_errors(alias_chain(last)), std::vector<Reported>{at_line("NX0401", 1)});
}

// A function of an if chain of that length, whose branch i holds `branch`, and the last `last`.
[[nodiscard]] std::string if_chain(std::string_view head, std::string_view branch,
                                   std::string_view last, std::string_view tail) {
    std::string text{head};
    for (std::size_t at = 0; at < kLength; ++at) {
        text += std::format("{}if x == {} {{\n{}\n", at == 0 ? "" : "} else ", at, branch);
    }
    text += std::format("}} else {{\n{}\n}}\n{}}}\n", last, tail);
    return text;
}

TEST(AnalysisDepth, LongIfChainsAreHandled) {
    const std::string decls = "enum E { bad }\n"
                              "fn g() -> u8 throws(E) { return 0 }\n";
    const std::string head = decls + "fn f(x: u32) {\nlet r = g()\n";
    // Every branch handles the result.
    EXPECT_EQ(type_errors(if_chain(head, "_ = r", "_ = r", "")), std::vector<Reported>{});
    // The last does not: one report, at the let, on line 4.
    EXPECT_EQ(type_errors(if_chain(head, "_ = r", "print(x)", "")),
              std::vector<Reported>{at_line("NX0501", 4)});
    // Every branch returns, so the closing brace is not reached.
    const std::string returns = decls + "fn f(x: u32) -> u32 {\n";
    EXPECT_EQ(type_errors(if_chain(returns, "return x", "return 0", "")), std::vector<Reported>{});
    // One does not, so it is: at the brace, the last line.
    const std::string open = if_chain(returns, "return x", "print(x)", "");
    const auto lines = static_cast<std::size_t>(std::ranges::count(open, '\n'));
    EXPECT_EQ(type_errors(open), std::vector<Reported>{at_line("NX0504", lines)});
}

// The constants c0 to the last, each naming the one before, in that order of the text or the other.
[[nodiscard]] std::string constant_chain(std::string_view annotation, std::string_view first,
                                         bool backwards) {
    std::vector<std::string> lines{std::format("const c0{} = {}\n", annotation, first)};
    for (std::size_t at = 1; at < kLength; ++at) {
        lines.push_back(std::format("const c{}{} = c{} + 1\n", at, annotation, at - 1));
    }
    if (backwards) {
        std::ranges::reverse(lines);
    }
    std::string text;
    for (const std::string& line : lines) {
        text += line;
    }
    return text;
}

TEST(AnalysisDepth, LongConstantChainsAreLinear) {
    const std::string use = std::format("comptime assert(c{0} == {0})\n"
                                        "fn f() -> u32 {{\n    return c{0}\n}}\n",
                                        kLength - 1);
    for (const bool backwards : {false, true}) {
        EXPECT_EQ(type_errors(constant_chain(": u32", "0", backwards) + use),
                  std::vector<Reported>{})
            << backwards;
        EXPECT_EQ(type_errors(constant_chain("", "0", backwards) + use), std::vector<Reported>{})
            << backwards;
    }
    // A cycle through all of them is one report, at the first constant.
    EXPECT_EQ(type_errors(constant_chain(": u32", std::format("c{}", kLength - 1), false)),
              std::vector<Reported>{at_line("NX0701", 1)});
}

}  // namespace
