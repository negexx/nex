// The work of the recovery on error-dense input (slice 3, step 10c; plan Revision 2, item 9). The
// counters of ParseStats are the same on every machine, so a bound on them is a test of the
// algorithm: a cost that grows faster than the text fails, whatever the speed of the machine. Two
// kinds of family.
//
// Flat families: an error in every item, in every statement of one block, every kind of unclosed
// bracket, and two families whose errors are all on one line (the first error's region takes the
// rest of the line: 2 steps for a token), repeated 1,000, 4,000 and 16,000 times, and one of them
// 64,000 times. Each region is skipped once, so the work is linear in the tokens with a small
// constant: at most 4.90 cursor steps and 0.47 nodes created for a token were measured (the
// generated programs of step 9 give 4.00 and 0.71), and the asserted bounds are 6 steps and 0.6
// nodes, the same at 1,000 and at 16,000 repetitions: the measured constant is identical at the
// three sizes, to the digit.
//
// The nested-failure family (found by the reviewer of step 10b): `fn f() {`, then D lines
// `if a {`, then 2,000 lines `g(1, 2, 3)`, then D lines `} else 1`, then `}`. The `1` after `else`
// fails the innermost `if`, and then the one around it, and so on out to the function: each failing
// level rolls its statement back, scans the tokens inside it again to find where the region ends,
// and the level outside that does the same over all the tokens it holds. So each token is looked
// at about once for each level that encloses it and fails: the work is linear in the tokens for a
// fixed depth, with a constant that grows with the depth D, at most the 256 levels that the depth
// guard lets open. The measured steps for a token are about 5 + 0.98 D (5.9 at D = 1, 68.2 at 64,
// 122.5 at 120, 245.2 at 250, 249 at D = 1,000, where the guard has ended the nesting at 256); the
// asserted bound is 1.15 times (5 + 0.99 min(D, 256)), and never more than 256 steps for a token. A
// cost that grows with the length of the text at a fixed D (a quadratic scan) is caught by a second
// check: at D = 64 the steps for a token at 2,000, 8,000 and 32,000 inner lines agree within 5%.
//
// What is not covered is a deliberate attack on the constant: 256 steps for a token is the worst
// case of the design, and the memory of an error-dense file is the subject of alloc_count_test.cpp.
// The tests print their tables, for the ledger.
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "parse_fixture.hpp"
#include "source_fixture.hpp"
#include "storage_workloads.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex_test::expect_no_problems;

// ----- What a parse cost -----

struct Cost {
    std::uint64_t tokens = 0;
    std::uint64_t steps = 0;
    std::uint64_t nodes = 0;
    std::uint64_t regions = 0;
    std::uint64_t diagnostics = 0;
};

// Texts of at most this many tokens are parsed with parse_checked (every validator, and two parses
// that must agree); the largest are parsed once, and their tree is checked with validate_syntax.
constexpr std::uint64_t kCheckedTokens = 12000;

[[nodiscard]] Cost cost_of(std::string text) {
    const nex_test::Fixture counted = nex_test::make_fixture(text);
    const std::uint64_t tokens = nex::lex(counted.map, counted.id).value().tokens.size();
    const nex::ParseResult result = [&] {
        if (tokens <= kCheckedTokens) {
            return nex_test::parse_checked(std::move(text)).result;
        }
        nex::ParseResult once =
            nex::parse(counted.map, counted.id, nex::kNoDiagnosticLimit).value();
        nex_test::expect_valid_tree(counted.map, counted.id, once);
        return once;
    }();
    return Cost{.tokens = tokens,
                .steps = result.parse_stats.cursor_steps,
                .nodes = result.parse_stats.nodes_created,
                .regions = result.parse_stats.error_regions,
                .diagnostics = result.diagnostics.size()};
}

[[nodiscard]] constexpr double per_token(std::uint64_t count, const Cost& cost) noexcept {
    return static_cast<double>(count) / static_cast<double>(cost.tokens);
}

// ----- The bounds -----

// The flat families: at most 6 cursor steps and 3/5 of a node for a token, plus a constant.
constexpr std::uint64_t kFlatStepsPerToken = 6;
constexpr std::uint64_t kFlatNodesFifths = 3;
constexpr std::uint64_t kFlatSlack = 64;

// Between the smallest and the largest size of a family the work for a token may differ by this
// much, in percent: the constant is the same at every size.
constexpr std::uint64_t kSameConstantPercent = 105;

// The nested family: steps for a token are at most 1.15 (5 + 0.99 D), D counted up to the 256
// levels that the guard allows, and never more than 256. In hundredths of hundredths: 115 x (500 +
// 99 D) / 10000.
constexpr std::uint64_t kNestedBase = 500;
constexpr std::uint64_t kNestedPerLevel = 99;
constexpr std::uint64_t kNestedSlackHundredths = 115;
constexpr std::uint64_t kNestedMostStepsPerToken = 256;
constexpr std::size_t kGuardLevels = 256;

// The problems of one flat cost, as messages; empty when it is within the bounds.
[[nodiscard]] std::vector<std::string> flat_problems(const Cost& cost) {
    std::vector<std::string> problems;
    if (cost.steps > (kFlatStepsPerToken * cost.tokens) + kFlatSlack) {
        problems.push_back(std::format("{} cursor steps for {} tokens ({:.2f} a token)", cost.steps,
                                       cost.tokens, per_token(cost.steps, cost)));
    }
    if (5 * cost.nodes > (kFlatNodesFifths * cost.tokens) + kFlatSlack) {
        problems.push_back(std::format("{} nodes created for {} tokens ({:.2f} a token)",
                                       cost.nodes, cost.tokens, per_token(cost.nodes, cost)));
    }
    return problems;
}

// The steps that a nested-failure text of depth D may take, for the given tokens.
[[nodiscard]] constexpr std::uint64_t nested_allowed(std::uint64_t tokens,
                                                     std::size_t depth) noexcept {
    const std::uint64_t levels = std::min<std::uint64_t>(depth, kGuardLevels);
    const std::uint64_t by_depth =
        tokens * kNestedSlackHundredths * (kNestedBase + (kNestedPerLevel * levels)) / 10000;
    return std::min(by_depth, tokens * kNestedMostStepsPerToken);
}

[[nodiscard]] std::vector<std::string> nested_problems(const Cost& cost, std::size_t depth) {
    std::vector<std::string> problems;
    if (cost.steps > nested_allowed(cost.tokens, depth)) {
        problems.push_back(std::format("D={}: {} cursor steps for {} tokens ({:.1f} a token), "
                                       "allowed {}",
                                       depth, cost.steps, cost.tokens, per_token(cost.steps, cost),
                                       nested_allowed(cost.tokens, depth)));
    }
    return problems;
}

// The steps for a token of the largest of the costs are no more than kSameConstantPercent percent
// of the smallest's, and no less than the other way: the cost is linear, not growing with the text.
[[nodiscard]] std::vector<std::string> same_constant_problems(std::span<const Cost> costs) {
    std::vector<std::string> problems;
    for (const Cost& small : costs) {
        for (const Cost& large : costs) {
            // large.steps / large.tokens <= 1.05 x small.steps / small.tokens
            if (large.steps * small.tokens * 100 >
                small.steps * large.tokens * kSameConstantPercent) {
                problems.push_back(
                    std::format("{:.2f} steps a token at {} tokens, {:.2f} at {} tokens",
                                per_token(small.steps, small), small.tokens,
                                per_token(large.steps, large), large.tokens));
            }
        }
    }
    return problems;
}

// ----- The flat families -----

// Each builds the text with n repetitions. The unclosed ones are followed by a good item, so that
// every repetition ends its region at the next item and the parse goes on.
struct FlatFamily {
    std::string_view name;
    std::string (*build)(std::size_t repetitions);
    // Whether each repetition is a region of its own. False for the family that one unclosed
    // bracket makes into a single region, and for the one whose items have no separator.
    bool region_each = true;
    // Whether each repetition has a diagnostic. False for the family whose first error leaves the
    // rest of the line to a region with no diagnostic of its own.
    bool diagnostic_each = true;
};

[[nodiscard]] std::string repeated(std::size_t repetitions, std::string_view piece) {
    std::string text;
    for (std::size_t index = 0; index < repetitions; ++index) {
        text += piece;
    }
    return text;
}

[[nodiscard]] std::string every_item(std::size_t n) { return repeated(n, "fn f(\n"); }

[[nodiscard]] std::string every_type_item(std::size_t n) {
    return repeated(n, "type T = [u8; ]\n");
}

[[nodiscard]] std::string every_member_item(std::size_t n) {
    return repeated(n, "struct S { a: u8, b }\n");
}

[[nodiscard]] std::string every_statement(std::size_t n) {
    return "fn f() {\n" + repeated(n, "    let = 1\n") + "}\n";
}

[[nodiscard]] std::string every_malformed_statement(std::size_t n) {
    return "fn f() {\n" + repeated(n, "    let x = $ 1\n") + "}\n";
}

[[nodiscard]] std::string one_unclosed_statement_swallows_the_body(std::size_t n) {
    return "fn f() {\n    g(1 +\n" + repeated(n, "    let x = $\n") + "}\n";
}

// Many errors on ONE line, with no line break between them: the items follow each other with no
// separator, and each function has a statement that fails. A region ends at a line break, so the
// first error's region takes the rest of the line (the text of every repetition after it), and the
// family is 2 regions and 1 diagnostic whatever its size: the cost is that of skipping the tokens
// once, 2 steps for a token.
[[nodiscard]] std::string every_error_on_one_line(std::size_t n) {
    return repeated(n, "fn a() { let = 1 } ");
}

// The same on one line inside one function: each statement ends with a semicolon, and the region of
// the first takes all the others.
[[nodiscard]] std::string every_statement_on_one_line(std::size_t n) {
    return "fn f() { " + repeated(n, "let = 1; ") + "}\n";
}

[[nodiscard]] std::string unclosed_paren(std::size_t n) {
    return repeated(n, "fn f(\nfn ok() { }\n");
}

[[nodiscard]] std::string unclosed_bracket(std::size_t n) {
    return repeated(n, "const c = [1, 2\nfn ok() { }\n");
}

[[nodiscard]] std::string unclosed_struct_brace(std::size_t n) {
    return repeated(n, "struct S {\nfn ok() { }\n");
}

[[nodiscard]] std::string unclosed_literal_brace(std::size_t n) {
    return repeated(n, "const c = Foo {\nfn ok() { }\n");
}

[[nodiscard]] std::string unclosed_match_brace(std::size_t n) {
    return repeated(n, "const c = match x {\nfn ok() { }\n");
}

[[nodiscard]] std::string unclosed_impl_brace(std::size_t n) {
    return repeated(n, "impl I for S {\nfn ok() { }\n");
}

[[nodiscard]] std::string unclosed_attribute(std::size_t n) {
    return repeated(n, "@repr(C\nstruct S { }\n");
}

[[nodiscard]] std::string unclosed_function_body(std::size_t n) {
    return repeated(n, "fn f() {\n    g(1)\nfn ok() { }\n");
}

constexpr std::array<FlatFamily, 16> kFlatFamilies{{
    {.name = "error-in-every-item", .build = &every_item},
    {.name = "error-in-every-type-item", .build = &every_type_item},
    {.name = "error-in-every-member-item", .build = &every_member_item},
    {.name = "error-in-every-statement", .build = &every_statement},
    {.name = "error-in-every-function-on-one-line",
     .build = &every_error_on_one_line,
     .region_each = false,
     .diagnostic_each = false},
    {.name = "error-in-every-statement-on-one-line",
     .build = &every_statement_on_one_line,
     .region_each = false,
     .diagnostic_each = false},
    {.name = "malformed-token-in-every-statement", .build = &every_malformed_statement},
    {.name = "one-unclosed-paren-swallows-the-body",
     .build = &one_unclosed_statement_swallows_the_body,
     .region_each = false},
    {.name = "unclosed-paren", .build = &unclosed_paren},
    {.name = "unclosed-bracket", .build = &unclosed_bracket},
    {.name = "unclosed-struct-brace", .build = &unclosed_struct_brace},
    {.name = "unclosed-literal-brace", .build = &unclosed_literal_brace},
    {.name = "unclosed-match-brace", .build = &unclosed_match_brace},
    {.name = "unclosed-impl-brace", .build = &unclosed_impl_brace},
    {.name = "unclosed-attribute", .build = &unclosed_attribute},
    {.name = "unclosed-function-body", .build = &unclosed_function_body},
}};

constexpr std::array<std::size_t, 3> kFlatSizes{1000, 4000, 16000};

// How the costs of every family were measured, once each: a flat family at its three sizes.
[[nodiscard]] std::vector<Cost> flat_costs(const FlatFamily& family) {
    std::vector<Cost> costs;
    costs.reserve(kFlatSizes.size());
    for (const std::size_t size : kFlatSizes) {
        costs.push_back(cost_of(family.build(size)));
    }
    return costs;
}

void print_flat_row(const FlatFamily& family, std::size_t size, const Cost& cost) {
    std::println("  {:<38} n={:>6} tokens={:>8} steps/tok={:>5.2f} nodes/tok={:>4.2f} "
                 "regions={:>6} diagnostics={:>6}",
                 family.name, size, cost.tokens, per_token(cost.steps, cost),
                 per_token(cost.nodes, cost), cost.regions, cost.diagnostics);
}

TEST(RecoveryScalingFlat, EveryFamilyIsLinearWithTheSameConstantAtEverySize) {
    std::println("flat families: cursor steps and nodes created for a token, regions, diagnostics");
    for (const FlatFamily& family : kFlatFamilies) {
        SCOPED_TRACE(std::string{family.name});
        const std::vector<Cost> costs = flat_costs(family);
        for (std::size_t index = 0; index < costs.size(); ++index) {
            const std::size_t size = kFlatSizes.at(index);
            const Cost& cost = costs.at(index);
            print_flat_row(family, size, cost);
            SCOPED_TRACE(size);
            expect_no_problems(flat_problems(cost));
            // Every repetition has a diagnostic, and a region of its own where the family says so.
            EXPECT_GE(cost.diagnostics, family.diagnostic_each ? size : 1U);
            EXPECT_GE(cost.regions, family.region_each ? size : 1U);
        }
        expect_no_problems(same_constant_problems(costs));
    }
}

// One flat family at 64,000 repetitions (512,000 tokens, counters only: the parse is not checked by
// the validators): the constant for a token is the one of 1,000 repetitions.
TEST(RecoveryScalingFlat, AFamilyAtSixtyFourThousandRepetitionsHasTheSameConstant) {
    constexpr std::size_t kRepetitions = 64000;
    const FlatFamily& family = kFlatFamilies.at(1);
    ASSERT_EQ(family.name, "error-in-every-type-item");
    std::vector<Cost> costs;
    costs.push_back(cost_of(family.build(1000)));
    costs.push_back(cost_of(family.build(kRepetitions)));
    print_flat_row(family, 1000, costs.front());
    print_flat_row(family, kRepetitions, costs.back());
    expect_no_problems(flat_problems(costs.back()));
    expect_no_problems(same_constant_problems(costs));
    EXPECT_GE(costs.back().regions, kRepetitions);
    EXPECT_GE(costs.back().tokens, 500000U);
}

// ----- The nested-failure family -----

[[nodiscard]] std::string nested_failure(std::size_t depth, std::size_t inner_lines) {
    return nex_test::nested_failure_text(depth, inner_lines);
}

constexpr std::size_t kInnerLines = 2000;
constexpr std::array<std::size_t, 9> kDepths{1, 4, 16, 64, 120, 250, 255, 300, 1000};

TEST(RecoveryScalingNested, StepsForATokenAreBoundedByTheDepthOfTheFailingLevels) {
    std::println("nested failure, {} inner lines: steps for a token and the bound for it, the "
                 "multiplier of a level ((steps/tok at D - steps/tok at D=1) / (D - 1))",
                 kInnerLines);
    const Cost first = cost_of(nested_failure(1, kInnerLines));
    for (const std::size_t depth : kDepths) {
        SCOPED_TRACE(depth);
        const Cost cost = cost_of(nested_failure(depth, kInnerLines));
        const double level = depth == 1
                                 ? 0.0
                                 : (per_token(cost.steps, cost) - per_token(first.steps, first)) /
                                       static_cast<double>(depth - 1);
        std::println("  D={:>4} tokens={:>6} steps/tok={:>7.2f} per level={:>5.3f} "
                     "bound/tok={:>7.2f} nodes/tok={:>4.2f} regions={:>5}",
                     depth, cost.tokens, per_token(cost.steps, cost), level,
                     per_token(nested_allowed(cost.tokens, depth), cost),
                     per_token(cost.nodes, cost), cost.regions);
        expect_no_problems(nested_problems(cost, depth));
        // The family does what it says: a region for each level the guard allows. (The work for a
        // token grows with the depth today, one step for each level; no lower bound is asserted on
        // it, since a rescan that is improved would only make it smaller.)
        EXPECT_GE(cost.regions, std::min<std::uint64_t>(depth, 250));
        EXPECT_LE(cost.nodes, cost.tokens);
    }
}

TEST(RecoveryScalingNested, AtAFixedDepthTheStepsForATokenDoNotGrowWithTheText) {
    std::vector<Cost> costs;
    std::println("nested failure at D=64 by the number of inner lines:");
    for (const std::size_t inner : {2000U, 8000U, 32000U}) {
        costs.push_back(cost_of(nested_failure(64, inner)));
        std::println("  inner={:>6} tokens={:>8} steps/tok={:>6.2f}", inner, costs.back().tokens,
                     per_token(costs.back().steps, costs.back()));
        expect_no_problems(nested_problems(costs.back(), 64));
    }
    expect_no_problems(same_constant_problems(costs));
    EXPECT_GT(costs.back().tokens, 250000U);
}

// ----- The checks fail when they must -----

TEST(RecoveryScalingHarness, ACostThatIsQuadraticInTheTextIsReported) {
    std::vector<Cost> costs;
    for (const std::uint64_t tokens : {4000U, 16000U, 64000U}) {
        costs.push_back(Cost{.tokens = tokens, .steps = 4 * tokens, .nodes = tokens / 4});
    }
    expect_no_problems(same_constant_problems(costs));
    expect_no_problems(flat_problems(costs.back()));
    // The same texts with a cost that grows with the tokens: tokens squared over 1,000.
    std::vector<Cost> quadratic;
    for (const std::uint64_t tokens : {4000U, 16000U, 64000U}) {
        quadratic.push_back(Cost{.tokens = tokens, .steps = tokens * tokens / 1000, .nodes = 0});
    }
    EXPECT_FALSE(same_constant_problems(quadratic).empty());
    EXPECT_FALSE(flat_problems(quadratic.back()).empty());
    // A constant 4% above the others is within the 5%, and 6% is not.
    EXPECT_TRUE(same_constant_problems(std::array{Cost{.tokens = 1000, .steps = 4000},
                                                  Cost{.tokens = 4000, .steps = 16640}})
                    .empty());
    EXPECT_FALSE(same_constant_problems(std::array{Cost{.tokens = 1000, .steps = 4000},
                                                   Cost{.tokens = 4000, .steps = 16960}})
                     .empty());
}

TEST(RecoveryScalingHarness, TooManyNodesOrStepsForAFlatFamilyAreReported) {
    EXPECT_TRUE(flat_problems(Cost{.tokens = 1000, .steps = 6000, .nodes = 600}).empty());
    EXPECT_TRUE(flat_problems(Cost{.tokens = 100000, .steps = 600064, .nodes = 60012}).empty());
    EXPECT_EQ(flat_problems(Cost{.tokens = 100000, .steps = 600065, .nodes = 60000}).size(), 1U);
    EXPECT_EQ(flat_problems(Cost{.tokens = 100000, .steps = 600000, .nodes = 60013}).size(), 1U);
    EXPECT_EQ(flat_problems(Cost{.tokens = 100000, .steps = 700000, .nodes = 90000}).size(), 2U);
}

TEST(RecoveryScalingHarness, ADepthBoundThatIsExceededOrNeverReachedIsReported) {
    // At D = 64 the bound is 1.15 x (5 + 0.99 x 64) = 78.6 steps a token, and at D = 1 it is 6.9.
    EXPECT_EQ(nested_allowed(1000, 64), 78614U);
    EXPECT_EQ(nested_allowed(1000, 1), 6888U);
    // From 256 levels on the depth no longer counts, and a token never costs more than 256 steps.
    EXPECT_EQ(nested_allowed(1000, 300), 256000U);
    EXPECT_EQ(nested_allowed(1000, 1000), nested_allowed(1000, 300));
    EXPECT_EQ(nested_allowed(1000, 120), 142370U);
    EXPECT_TRUE(nested_problems(Cost{.tokens = 1000, .steps = 68200}, 64).empty());
    EXPECT_FALSE(nested_problems(Cost{.tokens = 1000, .steps = 79000}, 64).empty());
    // A cost that grows with the depth beyond the guard's 256 is reported at a small D.
    EXPECT_FALSE(nested_problems(Cost{.tokens = 1000, .steps = 128000}, 16).empty());
    EXPECT_FALSE(nested_problems(Cost{.tokens = 1000, .steps = 257000}, 1000).empty());
}

// The families are what they claim: the nested text of D levels has D failing levels and its
// tokens are the 2,000 lines of nine tokens (and a line break) each.
TEST(RecoveryScalingHarness, TheNestedFamilyHasTheShapeOfTheReviewersFamily) {
    const Cost small = cost_of(nested_failure(1, kInnerLines));
    EXPECT_EQ(small.regions, 1U);
    EXPECT_EQ(small.diagnostics, 1U);
    EXPECT_GE(small.tokens, 18000U);
    const Cost deep = cost_of(nested_failure(64, kInnerLines));
    EXPECT_EQ(deep.regions, 64U);
    EXPECT_EQ(deep.diagnostics, 64U);
}

}  // namespace
