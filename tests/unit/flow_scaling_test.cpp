// Lowering, verifying and printing cost what the syntax and the graph cost, up to a logarithm. The
// assertion on time is the CTest TIMEOUT: at these sizes work that is quadratic takes minutes and
// linear work takes seconds. The last two tests compare two times as well.
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "frontend/parser_depth.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <print>
#include <span>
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

// Constants and functions, and two last functions that name each of them, from the first to the
// last and the other way round. A small function stands before each of the two.
[[nodiscard]] std::string naming_program(std::size_t names) {
    std::string text;
    for (std::size_t at = 0; at < names; ++at) {
        std::format_to(std::back_inserter(text), "const k{0}: u8 = 1\nfn f{0}(n: u8) {{}}\n", at);
    }
    text += "fn ascending() {\n";
    for (std::size_t at = 0; at < names; ++at) {
        std::format_to(std::back_inserter(text), "    f{0}(k{0})\n", at);
    }
    text += "}\nfn between() {}\nfn descending() {\n";
    for (std::size_t at = names; at-- > 0;) {
        std::format_to(std::back_inserter(text), "    f{0}(k{0})\n", at);
    }
    text += "}\n";
    return text;
}

// The two uses that naming_program makes of a name: its constant, then its function.
void expect_uses_of(const Made& made, std::span<const flow::Dependency> uses, std::size_t at,
                    std::size_t name) {
    const auto spelling = [&](std::size_t use) -> const std::string& {
        return nex::names::symbol(made.typed.checked.resolution, uses[use].symbol).name;
    };
    ASSERT_EQ(uses[2 * at].kind, flow::DependencyKind::constant) << "name " << name;
    ASSERT_EQ(spelling(2 * at), std::format("k{}", name));
    ASSERT_EQ(uses[(2 * at) + 1].kind, flow::DependencyKind::function) << "name " << name;
    ASSERT_EQ(spelling((2 * at) + 1), std::format("f{}", name));
}

// Each name is a dependency once, in the order of the body.
void expect_named(const Made& made, const flow::Graph& graph, std::size_t names, bool ascending) {
    const std::vector<flow::Dependency>& uses = graph.dependencies;
    ASSERT_EQ(uses.size(), 2 * names);
    for (std::size_t at = 0; at < names; ++at) {
        const std::size_t name = ascending ? at : names - 1 - at;
        ASSERT_NO_FATAL_FAILURE(expect_uses_of(made, uses, at, name));
    }
}

// The seconds that the lowering of each graph of the program takes, in their order.
[[nodiscard]] std::vector<double> lowering_seconds(const Typed& typed) {
    std::vector<double> seconds;
    auto then = std::chrono::steady_clock::now();
    flow::visit_graphs(typed.checked.map, typed.checked.package, typed.checked.resolution,
                       typed.analysis, [&](flow::Graph graph) {
                           const auto now = std::chrono::steady_clock::now();
                           seconds.push_back(std::chrono::duration<double>{now - then}.count());
                           // Freed here, so that the time is not that of the next graph.
                           graph = {};
                           then = std::chrono::steady_clock::now();
                       });
    return seconds;
}

// Naming declarations in descending order costs what it costs in ascending order. A sorted list of
// what a body has used is appended to in the one and moved for each name in the other, which is
// many times as slow and still far from the timeout. A search that costs the same in both orders is
// not found here. The times are the least of a few runs each, taken in turn, so that other work on
// the machine hits both. A small body comes before each of the two, so that neither time holds the
// freeing or clearing of what a large one left.
TEST(FlowScaling, BodiesThatNameManyDeclarationsInEitherOrder) {
    constexpr std::size_t kNames = 100'000;
    constexpr int kRuns = 5;
    constexpr double kMostTimes = 4.0;
    const Made made = made_in_time(naming_program(kNames));
    ASSERT_EQ(made.graphs.graphs.size(), kNames + 3);
    expect_named(made, made.graphs.graphs[kNames], kNames, true);
    expect_named(made, made.graphs.graphs[kNames + 2], kNames, false);
    double ascending = std::numeric_limits<double>::infinity();
    double descending = std::numeric_limits<double>::infinity();
    for (int run = 0; run < kRuns; ++run) {
        const std::vector<double> seconds = lowering_seconds(made.typed);
        ASSERT_EQ(seconds.size(), kNames + 3);
        ascending = std::min(ascending, seconds[kNames]);
        descending = std::min(descending, seconds[kNames + 2]);
    }
    std::println("lower: ascending {:.3f} s, descending {:.3f} s", ascending, descending);
    EXPECT_LE(descending, kMostTimes * ascending);
}

// The function a<at>, which has locals, a name that it uses and a conversion in parentheses.
[[nodiscard]] std::string small_function(std::size_t at) {
    return std::format("fn a{}(b: Buffer<u8>) {{\n    let x: u8 = 1\n    see((b))\n}}\n", at);
}

// see, names small functions, a huge one that calls each of them, and small + 1 more after it.
[[nodiscard]] std::string program_around_a_huge_function(std::size_t names, std::size_t small) {
    std::string text = "fn see(v: View<u8>) {}\n";
    for (std::size_t at = 0; at < names; ++at) {
        text += small_function(at);
    }
    text += "fn huge(b: Buffer<u8>) {\n";
    for (std::size_t at = 0; at < names; ++at) {
        std::format_to(std::back_inserter(text),
                       "    let x{0}: u8 = 1\n    a{0}(b)\n    see((b))\n", at);
    }
    text += "}\n";
    for (std::size_t at = 0; at <= small; ++at) {
        text += small_function(names + at);
    }
    return text;
}

// What is kept from body to body costs a small body nothing for the room that a large one took. A
// table that is cleared slot by slot makes each body after the large one pay for all of its slots.
// So the same small bodies are timed before and after one with many locals, names, open items and
// conversions. The least of a few runs is taken, as in the test above, and the first body after the
// large one is left out, as it may pay once for all of that.
TEST(FlowScaling, SmallBodiesAfterAHugeOne) {
    constexpr std::size_t kNames = 100'000;
    constexpr std::size_t kSmall = 20'000;
    constexpr int kRuns = 5;
    constexpr double kMostTimes = 3.0;
    const Made made = made_in_time(program_around_a_huge_function(kNames, kSmall));
    // see, those before, the huge one and those after.
    constexpr std::size_t kHuge = kNames + 1;
    constexpr std::size_t kGraphs = kHuge + 1 + kSmall + 1;
    ASSERT_EQ(made.graphs.graphs.size(), kGraphs);
    EXPECT_EQ(made.graphs.graphs[kHuge].dependencies.size(), kNames + 1);
    EXPECT_EQ(made.graphs.graphs[kHuge].locals.size(), kNames + 1);
    double before = std::numeric_limits<double>::infinity();
    double after = std::numeric_limits<double>::infinity();
    for (int run = 0; run < kRuns; ++run) {
        const std::vector<double> seconds = lowering_seconds(made.typed);
        ASSERT_EQ(seconds.size(), kGraphs);
        const std::span<const double> all{seconds};
        before = std::min(
            before, std::ranges::fold_left(all.subspan(kHuge - kSmall, kSmall), 0.0, std::plus{}));
        after = std::min(after, std::ranges::fold_left(all.last(kSmall), 0.0, std::plus{}));
    }
    std::println("lower: small bodies before {:.4f} s, after {:.4f} s", before, after);
    EXPECT_LE(after, kMostTimes * before);
}

}  // namespace
