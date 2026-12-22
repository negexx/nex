// The move checker costs what the graph costs, up to a logarithm and one bit for each moved value
// and block. The assertion on time is the CTest TIMEOUT: at these sizes work that is quadratic in
// the uses or the moves of one value takes minutes and linear work takes seconds.
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/parser_depth.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <format>
#include <iterator>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace ownership = nex::analysis::ownership;
using analysis_fixture::type_check;
using analysis_fixture::Typed;
using names_fixture::Reported;

// Two lines, before each program.
constexpr std::string_view kHelpers{"fn consume(take packet: Buffer<u8>) { }\n"
                                    "fn peek(packet: Buffer<u8>) { }\n"};

// Type checks the program, then checks its moves, and records how long the latter took. The result
// is what the move checker reports.
[[nodiscard]] std::vector<Reported> checked_in_time(std::string_view program) {
    const Typed typed =
        type_check({{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    if (!typed.analysis.diagnostics.empty()) {
        return {};
    }
    const auto before = std::chrono::steady_clock::now();
    const auto found =
        ownership::check(typed.checked.map, typed.checked.package, typed.checked.resolution,
                         typed.analysis, nex::kDefaultMaxDiagnostics);
    const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - before;
    const std::string seconds = std::format("{:.2f}", taken.count());
    testing::Test::RecordProperty("check_seconds", seconds);
    std::println("check: {} s", seconds);
    if (!found) {
        ADD_FAILURE() << found.error();
        return {};
    }
    return names_fixture::reported_of(typed.checked, *found);
}

// Every value is followed past all the branches after its move.
TEST(OwnershipScaling, ManyBindingsEachMovedOnABranch) {
    constexpr std::size_t kBindings = 20'000;
    std::string text = "fn g(flag: bool";
    for (std::size_t at = 0; at < kBindings; ++at) {
        std::format_to(std::back_inserter(text), ", take p{}: Buffer<u8>", at);
    }
    text += ") {\n";
    for (std::size_t at = 0; at < kBindings; ++at) {
        std::format_to(std::back_inserter(text), "    if flag {{\n        consume(p{})\n    }}\n",
                       at);
    }
    text += "}\n";
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

TEST(OwnershipScaling, ManyTakeArguments) {
    constexpr std::size_t kArguments = 10'000;
    std::string text = "fn fresh() -> Buffer<u8> => fresh()\nfn eat(";
    for (std::size_t at = 0; at < kArguments; ++at) {
        std::format_to(std::back_inserter(text), "{}take p{}: Buffer<u8>", at == 0 ? "" : ", ", at);
    }
    text += ") { }\nfn g(flag: bool) {\n";
    for (std::size_t at = 0; at < kArguments; ++at) {
        std::format_to(std::back_inserter(text), "    let x{} = fresh()\n", at);
    }
    // The branch puts the uses in a later block than the writes, so that every value is followed.
    text += "    if flag {\n    }\n    eat(";
    for (std::size_t at = 0; at < kArguments; ++at) {
        std::format_to(std::back_inserter(text), "{}x{}", at == 0 ? "" : ", ", at);
    }
    text += ")\n}\n";
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

// The deepest nest of loops that the parser takes, and that nest again and again. Each level moves
// its var before the loops inside it and restores it after them, so that the moved value is
// followed through all of them. The body of the function is a level, and so are the call that moves
// and its argument.
TEST(OwnershipScaling, LoopsNestedToTheDepthLimit) {
    constexpr std::size_t kDeep = nex::kMaxDepth - 3;
    constexpr std::size_t kNests = 100;
    std::string text = "fn fresh() -> Buffer<u8> => fresh()\nfn g(n: usize) {\n";
    for (std::size_t nest = 0; nest < kNests; ++nest) {
        for (std::size_t at = 0; at < kDeep; ++at) {
            std::format_to(std::back_inserter(text),
                           "var x{0}_{1} = fresh()\nfor _ in 0..n {{\nconsume(x{0}_{1})\n", nest,
                           at);
        }
        for (std::size_t at = kDeep; at-- > 0;) {
            std::format_to(std::back_inserter(text), "x{}_{} = fresh()\n}}\n", nest, at);
        }
    }
    text += "}\n";
    std::println("depth: {}", kDeep);
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

// One report, at the first use in the source.
TEST(OwnershipScaling, OneMoveBeforeManyBranchesThatUseIt) {
    constexpr std::size_t kUses = 50'000;
    std::string text = "fn g(flag: bool, take p: Buffer<u8>) {\n    consume(p)\n";
    for (std::size_t at = 0; at < kUses; ++at) {
        text += "    if flag {\n        peek(p)\n    }\n";
    }
    text += "}\n";
    // The two lines of the helpers, then fn, consume and the first if.
    EXPECT_EQ(checked_in_time(text),
              (std::vector<Reported>{{.code = "NX0203", .module = "main", .line = 6}}));
}

// Every arm moves, and all the moves reach the one use: one report, there.
TEST(OwnershipScaling, ManyMovesOfOneValueInALongElseIfChain) {
    constexpr std::size_t kArms = 50'000;
    std::string text = "fn g(n: u32, take p: Buffer<u8>) {\n    if n == 0 {\n        consume(p)\n";
    for (std::size_t at = 1; at < kArms; ++at) {
        std::format_to(std::back_inserter(text), "    }} else if n == {} {{\n        consume(p)\n",
                       at);
    }
    text += "    }\n    peek(p)\n}\n";
    // The two lines of the helpers and fn, two lines for each arm, the closing brace, the use.
    EXPECT_EQ(
        checked_in_time(text),
        (std::vector<Reported>{{.code = "NX0203", .module = "main", .line = (2 * kArms) + 5}}));
}

}  // namespace
