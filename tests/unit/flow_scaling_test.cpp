// Lowering, verifying and printing cost what the syntax and the graph cost, up to a logarithm. The
// assertion on time is the CTest TIMEOUT: at these sizes work that is quadratic takes minutes and
// linear work takes seconds.
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "frontend/parser_depth.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <format>
#include <iterator>
#include <print>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
using analysis_fixture::type_check;
using analysis_fixture::Typed;

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Made {
    Typed typed;
    flow::GraphSet graphs;
};

// Seconds since then, and then is now.
[[nodiscard]] std::string lap(std::chrono::steady_clock::time_point& then) {
    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<double> taken = now - then;
    then = now;
    return std::format("{:.2f}", taken.count());
}

// Type checks the program, then lowers, verifies and prints it, and records how long each of the
// three took.
[[nodiscard]] Made made_in_time(std::string text) {
    Made made{.typed = type_check({{.path = "main", .text = std::move(text)}}), .graphs = {}};
    const Typed& typed = made.typed;
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    if (!typed.analysis.diagnostics.empty()) {
        return made;
    }
    auto at = std::chrono::steady_clock::now();
    made.graphs = flow::build_graphs(typed.checked.map, typed.checked.package,
                                     typed.checked.resolution, typed.analysis);
    const std::string lowered = lap(at);
    for (const flow::Graph& graph : made.graphs.graphs) {
        const std::vector<flow::Problem> problems =
            flow::verify(graph, typed.analysis.types, flow::VerifyMode::resolved);
        EXPECT_TRUE(problems.empty()) << problems.front().message;
    }
    const std::string verified = lap(at);
    const std::string printed =
        flow::print(made.graphs, typed.checked.map, typed.checked.resolution, typed.analysis.types);
    const std::string written = lap(at);
    EXPECT_FALSE(printed.empty());
    testing::Test::RecordProperty("lower_seconds", lowered);
    testing::Test::RecordProperty("verify_seconds", verified);
    testing::Test::RecordProperty("print_seconds", written);
    std::println("lower: {} s, verify: {} s, print: {} s, {} bytes", lowered, verified, written,
                 printed.size());
    return made;
}

[[nodiscard]] std::size_t chain_blocks(const flow::Graph& graph) {
    return static_cast<std::size_t>(std::ranges::count(graph.blocks, true, &flow::Block::chain));
}

// Every ? leaves with the bindings before it open. The exits share their chain: a list of markers
// at each would be quadratic.
TEST(FlowScaling, ManyBindingsEachMadeWithAQuestionMark) {
    constexpr std::size_t kBindings = 10'000;
    std::string text = "enum E { bad }\nfn f() -> u8 throws(E) { return 1 }\n"
                       "fn g() throws(E) {\n";
    for (std::size_t at = 0; at < kBindings; ++at) {
        std::format_to(std::back_inserter(text), "    let x{} = f()?\n", at);
    }
    text += "}\n";
    const Made made = made_in_time(std::move(text));
    ASSERT_EQ(made.graphs.graphs.size(), 2U);
    EXPECT_LE(chain_blocks(made.graphs.graphs.back()), kBindings + 1);
}

TEST(FlowScaling, ALongElseIfChain) {
    constexpr std::size_t kLinks = 100'000;
    std::string text = "fn g(n: u32) {\n    if n == 0 {\n    }";
    for (std::size_t at = 1; at < kLinks; ++at) {
        std::format_to(std::back_inserter(text), " else if n == {} {{\n    }}", at);
    }
    text += "\n}\n";
    const Made made = made_in_time(std::move(text));
    ASSERT_EQ(made.graphs.graphs.size(), 1U);
    // At least two blocks for each if: its then, and the else or the join after it.
    EXPECT_GE(made.graphs.graphs.front().blocks.size(), 2 * kLinks);
}

// Each term makes an owned temporary, which is hoisted before the first fork and ends after the if.
TEST(FlowScaling, AConditionOfManyTerms) {
    constexpr std::size_t kTerms = 100'000;
    std::string text = "struct S { x: u8 }\n"
                       "fn make() -> S { return S { x: 1 } }\n"
                       "fn seen(s: S) -> bool { return s.x == 1 }\n"
                       "fn g() {\n    if seen(make())";
    for (std::size_t at = 1; at < kTerms; ++at) {
        text += " && seen(make())";
    }
    text += " {\n    }\n}\n";
    const Made made = made_in_time(std::move(text));
    ASSERT_EQ(made.graphs.graphs.size(), 3U);
    EXPECT_GE(made.graphs.graphs.back().temps.size(), kTerms);
}

// The deepest nest of blocks that the parser takes, with a binding and an exit at each level, and
// that nest again and again. The body of the function is a level, and so is the innermost call.
TEST(FlowScaling, BlocksNestedToTheDepthLimit) {
    constexpr std::size_t kDeep = nex::kMaxDepth - 2;
    constexpr std::size_t kNests = 100;
    std::string text = "enum E { bad }\nfn f() -> u8 throws(E) { return 1 }\n"
                       "fn g(c: bool) throws(E) {\n";
    for (std::size_t nest = 0; nest < kNests; ++nest) {
        for (std::size_t at = 0; at < kDeep; ++at) {
            std::format_to(std::back_inserter(text), "if c {{\nlet x{}_{} = f()?\n", nest, at);
        }
        for (std::size_t at = 0; at < kDeep; ++at) {
            text += "}\n";
        }
    }
    text += "}\n";
    const Made made = made_in_time(std::move(text));
    ASSERT_EQ(made.graphs.graphs.size(), 2U);
    EXPECT_GE(made.graphs.graphs.back().blocks.size(), 4 * kDeep * kNests);
}

}  // namespace
