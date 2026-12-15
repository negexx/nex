// The scaling gate of the front end (slice 3, step 14a). The families of generated_inputs.hpp are
// parsed at 200, 2,000 and 20,000 units, and the four work counters (the lexer's scan steps and
// bracket operations, the parser's cursor steps and the nodes created) must grow no faster than the
// units:
//   - the ratio, the plan's gate: count(kx) <= 1.5 * k * count(1x) + 1024 for k = 10 and 100, 1x
//     being 200 units;
//   - the slope, a second and more sensitive check: the marginal cost of a unit between 200 and
//     2,000 units and between 2,000 and 20,000 units agree within 5%. The ratio allows a quadratic
//     share of the work (a counter of 1,000 a unit plus u squared over 100 passes it, with a
//     quadratic share of 17 percent at 20,000 units), and the slope does not (1,021 a unit, then
//     1,220 a unit);
//   - the constants of parse_properties.hpp for the parser: at most kStepsPerToken cursor steps and
//     kNodesPerToken nodes for a token, each plus kWorkSlack. The lexer's constant is not applied
//     to these families (see constant_problems).
// The families are built so that every unit has the same number of bytes (fixed-width numbers), so
// a linear counter has the same marginal cost at every size, with no allowance for the file size.
//
// The families are not the 16 flat error families of recovery_scaling_test.cpp: its error in every
// item (`type T = [u8; ]`) and error in every statement (`let = 1`) are gated there, so the
// recovery families here are a stray `]` after an alias and an extra operand (`let x = 1 2`).
//
// The negative tests give the gate a counter that must fail it: a rescanning counter (quadratic), a
// counter that grows as n log n (it fails the ratio and passes at a looser ratio of 3), and a
// counter whose quadratic share passes the ratio and fails the slope.
//
// The nested shapes (the second part of the file) are the ones that step 10c left open: a `for`
// closed by `} junk`, bare blocks, `catch` blocks, match arms with block bodies, an unclosed nest,
// a malformed token in each else, mixed levels, call arguments and struct literals. For each, the
// steps for a token at depths 1, 16, 64, 256 and 1000 are bounded by a model fitted to the
// measurements, and at depth 64 they agree within 5% at 2,000, 8,000 and 32,000 inner lines. A
// `for` needs a range (`for x in 0..n {`): `for x in y {` is NX0102 at its brace, so the shape uses
// the range.
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "generated_inputs.hpp"
#include "parse_fixture.hpp"
#include "parse_properties.hpp"
#include "source_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex_test::expect_no_problems;

// ----- What one parse of one text costs -----

struct Measure {
    std::uint64_t bytes = 0;
    std::uint64_t tokens = 0;
    // LexStats::bytes_examined: every read of a source byte, including the reads of the UTF-8
    // adapter.
    std::uint64_t scan_steps = 0;
    // ParseStats::cursor_steps: every peek, advance and split of the token cursor.
    std::uint64_t cursor_steps = 0;
    // ParseStats::nodes_created: every node of every category, rolled-back nodes included.
    std::uint64_t nodes = 0;
    // LexStats::bracket_operations: every push and pop of the lexer's bracket stack.
    std::uint64_t brackets = 0;
    std::uint64_t regions = 0;
    std::uint64_t diagnostics = 0;
};

// Texts of at most this many tokens are parsed with parse_checked (every validator, and two parses
// that must agree); the largest are parsed once, since the validators are the same code and their
// time is the larger part of the test.
constexpr std::uint64_t kCheckedTokens = 12000;

[[nodiscard]] Measure measure(std::string text) {
    Measure measured;
    measured.bytes = text.size();
    const nex_test::Fixture fixture = nex_test::make_fixture(text);
    measured.tokens = nex::lex(fixture.map, fixture.id).value().tokens.size();
    const nex::ParseResult result = measured.tokens <= kCheckedTokens
                                        ? nex_test::parse_checked(std::move(text)).result
                                        : nex::parse(fixture.map, fixture.id).value();
    measured.scan_steps = result.lex_stats.bytes_examined;
    measured.brackets = result.lex_stats.bracket_operations;
    measured.cursor_steps = result.parse_stats.cursor_steps;
    measured.nodes = result.parse_stats.nodes_created;
    measured.regions = result.parse_stats.error_regions;
    measured.diagnostics = result.diagnostics.size();
    return measured;
}

using Counter = std::uint64_t Measure::*;

struct NamedCounter {
    std::string_view name;
    Counter counter;
};

constexpr std::array<NamedCounter, 4> kCounters{{
    {.name = "lexer scan steps", .counter = &Measure::scan_steps},
    {.name = "lexer bracket operations", .counter = &Measure::brackets},
    {.name = "parser cursor steps", .counter = &Measure::cursor_steps},
    {.name = "nodes created", .counter = &Measure::nodes},
}};

// The values of one counter at kUnitCounts, in order.
using Counts = std::array<std::uint64_t, 3>;

[[nodiscard]] Counts counts_of(const std::array<Measure, 3>& measures, Counter counter) {
    Counts counts{};
    for (std::size_t index = 0; index < counts.size(); ++index) {
        counts.at(index) = measures.at(index).*counter;
    }
    return counts;
}

// ----- The gate -----

// The ratio of the gate: count(kx) <= 1.5 * k * count(1x) + 1024, with k = 10 and 100. In integers,
// 3 / 2 is written as 3 and 2, and 2 * count(kx) <= 3 * k * count(1x) + 2 * 1024.
constexpr std::uint64_t kRatioNumerator = 3;
constexpr std::uint64_t kRatioDenominator = 2;
constexpr std::uint64_t kRatioAllowance = 1024;

[[nodiscard]] constexpr bool within_ratio(std::uint64_t base, std::uint64_t scaled,
                                          std::uint64_t k) noexcept {
    return kRatioDenominator * scaled <=
           (kRatioNumerator * k * base) + (kRatioDenominator * kRatioAllowance);
}

[[nodiscard]] std::vector<std::string> ratio_problems(std::string_view name, const Counts& counts) {
    std::vector<std::string> problems;
    for (std::size_t index = 1; index < counts.size(); ++index) {
        const std::uint64_t base_units = nex_test::kUnitCounts.at(0);
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        const std::uint64_t k = units / base_units;
        if (!within_ratio(counts.at(0), counts.at(index), k)) {
            problems.push_back(std::format(
                "{}: {} at {} units is more than 1.5 x {} times the {} at {} units, plus 1024",
                name, counts.at(index), units, k, counts.at(0), base_units));
        }
    }
    return problems;
}

// The slope of the gate: the marginal cost of a unit between the first two sizes and between the
// last two agree within 5%, so the cost of a unit is the same at every size. The check is
// two-sided: a marginal cost that rises by more than 5% fails it, and so does one that falls by
// more than 5%. Detection threshold: a counter a unit + b unit^2 has the marginal costs a + 2,200 b
// (200 to 2,000 units) and a + 22,000 b (2,000 to 20,000 units), so it fails at b / a of
// about 2.5e-6, a quadratic share of about 5% at 20,000 units. A constant offset cancels in the
// differences, so it passes. A flat counter passes too: one-very-long-line has about no nodes, so
// its nodes are not gated by the slope (nor by the ratio, which they pass trivially).
constexpr double kSlopeTolerance = 0.05;

// The marginal cost of the units between two sizes: the growth of the count for one more unit.
[[nodiscard]] constexpr double marginal_cost(std::uint64_t smaller, std::uint64_t larger,
                                             std::uint64_t smaller_units,
                                             std::uint64_t larger_units) {
    return (static_cast<double>(larger) - static_cast<double>(smaller)) /
           (static_cast<double>(larger_units) - static_cast<double>(smaller_units));
}

// The sizes of the gate as counts, in the order of kUnitCounts.
[[nodiscard]] Counts gate_sizes() {
    Counts sizes{};
    for (std::size_t index = 0; index < sizes.size(); ++index) {
        sizes.at(index) = nex_test::kUnitCounts.at(index);
    }
    return sizes;
}

// The slope check of one counter measured at three sizes, whose units are given in `units`.
[[nodiscard]] std::vector<std::string> slope_problems(std::string_view name, const Counts& counts,
                                                      const Counts& units) {
    const double first = marginal_cost(counts.at(0), counts.at(1), units.at(0), units.at(1));
    const double second = marginal_cost(counts.at(1), counts.at(2), units.at(1), units.at(2));
    std::vector<std::string> problems;
    if (second > (1 + kSlopeTolerance) * first || first > (1 + kSlopeTolerance) * second) {
        problems.push_back(
            std::format("{}: {:.3f} a unit from {} to {} units, {:.3f} a unit from {} to {} units",
                        name, first, units.at(0), units.at(1), second, units.at(1), units.at(2)));
    }
    return problems;
}

// Both checks, for one counter of the gate.
[[nodiscard]] std::vector<std::string> growth_problems(std::string_view name,
                                                       const Counts& counts) {
    std::vector<std::string> problems = ratio_problems(name, counts);
    for (std::string& problem : slope_problems(name, counts, gate_sizes())) {
        problems.push_back(std::move(problem));
    }
    return problems;
}

// The constants of parse_properties.hpp for the parser's work, for one parse: at most
// kStepsPerToken cursor steps and kNodesPerToken nodes for a token, each plus kWorkSlack. The
// binary chain reaches 1.00 nodes a token (its nodes are its tokens less 3), so for it the node
// bound holds only through the slack of kWorkSlack (64): that slack is the margin, not the ratio.
// The lexer has no constant here. parse_properties.hpp says a valid program costs at most
// kScanStepsPerByte (2) scan steps a byte, but the punctuation-dense families of this test read a
// byte 3.5 to 4 times (the binary chain and the call arguments) at every size. So this file gates
// the lexer's scan steps and bracket operations by their growth alone (the ratio and the slope).
[[nodiscard]] std::vector<std::string> constant_problems(const Measure& measured) {
    std::vector<std::string> problems;
    if (measured.cursor_steps >
        (nex_test::kStepsPerToken * measured.tokens) + nex_test::kWorkSlack) {
        problems.push_back(
            std::format("{} cursor steps for {} tokens", measured.cursor_steps, measured.tokens));
    }
    if (measured.nodes > (nex_test::kNodesPerToken * measured.tokens) + nex_test::kWorkSlack) {
        problems.push_back(std::format("{} nodes for {} tokens", measured.nodes, measured.tokens));
    }
    return problems;
}

// ----- Counts of the stubs of the negative tests -----

// A counter that rescans: at each unit it counts the earlier units again, so its count is the sum
// of the earlier units, quadratic in the units. The sum is taken in one loop over the units (the
// same value as the loop over the earlier units would give, which is 2 x 10^8 steps at 20,000
// units).
[[nodiscard]] Counts rescanning_counts() {
    Counts counts{};
    for (std::size_t index = 0; index < counts.size(); ++index) {
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        std::uint64_t steps = 0;
        for (std::uint64_t unit = 0; unit < units; ++unit) {
            steps += unit;
        }
        counts.at(index) = steps;
    }
    return counts;
}

// n log n: 100 x units x bits of the units, which grows 187.5 times from 200 to 20,000 units. The
// ratio of 1.5 fails it at 100 times the units (the bound is 150) and the ratio of 3 passes it.
[[nodiscard]] Counts n_log_n_counts() {
    Counts counts{};
    for (std::size_t index = 0; index < counts.size(); ++index) {
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        counts.at(index) = 100 * units * static_cast<std::uint64_t>(std::bit_width(units));
    }
    return counts;
}

// A linear counter with a constant allowance: 100 for a unit and 5,000 for the file.
[[nodiscard]] Counts linear_counts() {
    Counts counts{};
    for (std::size_t index = 0; index < counts.size(); ++index) {
        counts.at(index) = (100 * nex_test::kUnitCounts.at(index)) + 5000;
    }
    return counts;
}

// A linear counter with a quadratic share: 1,000 for a unit and 1/100 of the square of the units.
// Measured against the bound: 2 x 24,000,000 = 48,000,000 at 20,000 units, under the bound of
// 3 x 100 x 200,400 + 2,048 = 60,122,048, so the ratio passes it; the quadratic share is 4,000,000
// of 24,000,000 at 20,000 units, and the slope fails it.
[[nodiscard]] Counts quadratic_share_counts() {
    Counts counts{};
    for (std::size_t index = 0; index < counts.size(); ++index) {
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        counts.at(index) = (1000 * units) + (units * units / 100);
    }
    return counts;
}

// ----- The gate on itself -----

TEST(ScalingCheck, ALinearCounterPasses) {
    expect_no_problems(growth_problems("linear", linear_counts()));
}

TEST(ScalingCheck, ARescanningStubFailsTheGate) {
    EXPECT_FALSE(growth_problems("rescanning", rescanning_counts()).empty());
    EXPECT_FALSE(ratio_problems("rescanning", rescanning_counts()).empty());
}

TEST(ScalingCheck, TheRatioReportsGrowthBeyondOnePointFiveTimesTheUnits) {
    EXPECT_FALSE(ratio_problems("n log n", n_log_n_counts()).empty());
    EXPECT_TRUE(ratio_problems("linear", linear_counts()).empty());
}

// At a base of 1,000 and k = 10 the bound is 1.5 x 10 x 1,000 + 1,024 = 16,024: that count passes
// and the next one fails.
TEST(ScalingCheck, TheRatioAllowsExactlyOnePointFiveTimesPlusTheAllowance) {
    EXPECT_TRUE(within_ratio(1000, 16024, 10));
    EXPECT_FALSE(within_ratio(1000, 16025, 10));
}

TEST(ScalingCheck, TheSlopeReportsAQuadraticShareThatTheRatioAllows) {
    const Counts counts = quadratic_share_counts();
    EXPECT_TRUE(ratio_problems("quadratic share", counts).empty());
    EXPECT_FALSE(growth_problems("quadratic share", counts).empty());
}

// ----- The families -----

// Each family at the three sizes of kUnitCounts.
[[nodiscard]] std::array<Measure, 3> measure_family(nex_test::Family family) {
    std::array<Measure, 3> measures{};
    for (std::size_t index = 0; index < measures.size(); ++index) {
        measures.at(index) = measure(nex_test::generate(family, nex_test::kUnitCounts.at(index)));
    }
    return measures;
}

[[nodiscard]] std::vector<std::string> growth_problems_of(const std::array<Measure, 3>& measures) {
    std::vector<std::string> problems;
    for (const NamedCounter& named : kCounters) {
        for (std::string& problem :
             growth_problems(named.name, counts_of(measures, named.counter))) {
            problems.push_back(std::move(problem));
        }
    }
    return problems;
}

void print_family(nex_test::Family family, const std::array<Measure, 3>& measures) {
    std::println("family {}", nex_test::family_name(family));
    for (std::size_t index = 0; index < measures.size(); ++index) {
        const Measure& one = measures.at(index);
        std::println("  units={:>6} tokens={:>8} bytes={:>9} scan/byte={:>5.2f} steps/tok={:>5.2f} "
                     "nodes/tok={:>5.2f} regions={:>6} diagnostics={:>6}",
                     nex_test::kUnitCounts.at(index), one.tokens, one.bytes,
                     static_cast<double>(one.scan_steps) / static_cast<double>(one.bytes),
                     static_cast<double>(one.cursor_steps) / static_cast<double>(one.tokens),
                     static_cast<double>(one.nodes) / static_cast<double>(one.tokens), one.regions,
                     one.diagnostics);
    }
}

TEST(ScalingFamilies, ValidFamiliesHaveNoDiagnosticAndLinearWork) {
    for (const nex_test::Family family : nex_test::kFamilies) {
        if (nex_test::is_error_dense(family)) {
            continue;
        }
        SCOPED_TRACE(std::string{nex_test::family_name(family)});
        const std::array<Measure, 3> measures = measure_family(family);
        print_family(family, measures);
        for (std::size_t index = 0; index < measures.size(); ++index) {
            SCOPED_TRACE(nex_test::kUnitCounts.at(index));
            EXPECT_EQ(measures.at(index).diagnostics, 0U);
            EXPECT_GE(measures.at(index).tokens, nex_test::kUnitCounts.at(index));
            expect_no_problems(constant_problems(measures.at(index)));
        }
        expect_no_problems(growth_problems_of(measures));
    }
}

TEST(ScalingFamilies, ErrorFamiliesHaveOneRegionAndOneDiagnosticPerUnit) {
    for (const nex_test::Family family : nex_test::kFamilies) {
        if (!nex_test::is_error_dense(family)) {
            continue;
        }
        SCOPED_TRACE(std::string{nex_test::family_name(family)});
        const std::array<Measure, 3> measures = measure_family(family);
        print_family(family, measures);
        for (std::size_t index = 0; index < measures.size(); ++index) {
            SCOPED_TRACE(nex_test::kUnitCounts.at(index));
            const Measure& one = measures.at(index);
            EXPECT_EQ(one.regions, one.diagnostics);
            EXPECT_GE(one.diagnostics, nex_test::kUnitCounts.at(index));
            expect_no_problems(constant_problems(one));
        }
        expect_no_problems(growth_problems_of(measures));
    }
}

// ----- The nested shapes beyond if/else -----

// The nested shapes of step 14a, beyond the if/else family of recovery_scaling_test.cpp. Each has
// `depth` levels of nesting around `inner_lines` lines of `g(1, 2, 3)`, and closes them with one
// failing line per level (except the unclosed shape, which is closed by the next item).
enum class Shape {
    for_then_junk,
    block_then_junk,
    catch_then_junk,
    match_arm_then_junk,
    unclosed_if,
    malformed_else,
    mixed_levels,
    call_arguments,
    struct_literal,
};

constexpr std::array<Shape, 9> kShapes{
    Shape::for_then_junk,       Shape::block_then_junk, Shape::catch_then_junk,
    Shape::match_arm_then_junk, Shape::unclosed_if,     Shape::malformed_else,
    Shape::mixed_levels,        Shape::call_arguments,  Shape::struct_literal,
};

[[nodiscard]] constexpr std::string_view shape_name(Shape shape) noexcept {
    switch (shape) {
        case Shape::for_then_junk:
            return "for-then-junk";
        case Shape::block_then_junk:
            return "block-then-junk";
        case Shape::catch_then_junk:
            return "catch-then-junk";
        case Shape::match_arm_then_junk:
            return "match-arm-then-junk";
        case Shape::unclosed_if:
            return "unclosed-if";
        case Shape::malformed_else:
            return "malformed-else";
        case Shape::mixed_levels:
            return "mixed-levels";
        case Shape::call_arguments:
            return "call-arguments";
        case Shape::struct_literal:
            return "struct-literal";
    }
    std::unreachable();
}

[[nodiscard]] std::string repeated_text(std::size_t count, std::string_view piece) {
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += piece;
    }
    return text;
}

// The opener and the closer of the level `level` of the mixed shape: an if (closed by an else with
// a value), a for, or a bare block (closed by a junk token that fails the statement after it).
[[nodiscard]] constexpr std::string_view mixed_opener(std::size_t level) noexcept {
    switch (level % 3) {
        case 0:
            return "if a {\n";
        case 1:
            return "for x in 0..n {\n";
        default:
            return "{\n";
    }
}

[[nodiscard]] constexpr std::string_view mixed_closer(std::size_t level) noexcept {
    return level % 3 == 0 ? "} else 1\n" : "} junk\n";
}

[[nodiscard]] std::string shape_text(Shape shape, std::size_t depth, std::size_t inner_lines) {
    const std::string inner = repeated_text(inner_lines, "g(1, 2, 3)\n");
    switch (shape) {
        case Shape::for_then_junk:
            return "fn f() {\n" + repeated_text(depth, "for x in 0..n {\n") + inner +
                   repeated_text(depth, "} junk\n") + "}\n";
        case Shape::block_then_junk:
            return "fn f() {\n" + repeated_text(depth, "{\n") + inner +
                   repeated_text(depth, "} junk\n") + "}\n";
        case Shape::catch_then_junk:
            return "fn f() {\n" + repeated_text(depth, "let a = g() catch {\n") + inner +
                   repeated_text(depth, "} junk\n") + "}\n";
        case Shape::match_arm_then_junk:
            return "fn f() {\n" + repeated_text(depth, "match z {\n.a => {\n") + inner +
                   repeated_text(depth, "} } junk\n") + "}\n";
        case Shape::unclosed_if:
            return "fn f() {\n" + repeated_text(depth, "if a {\n") + inner + "fn ok() { }\n";
        case Shape::malformed_else:
            return "fn f() {\n" + repeated_text(depth, "if a {\n") + inner +
                   repeated_text(depth, "} else $\n") + "}\n";
        case Shape::mixed_levels: {
            std::string text = "fn f() {\n";
            for (std::size_t level = 0; level < depth; ++level) {
                text += mixed_opener(level);
            }
            text += inner;
            for (std::size_t level = depth; level > 0; --level) {
                text += mixed_closer(level - 1);
            }
            return text + "}\n";
        }
        case Shape::call_arguments:
            return "fn f() {\n    x = " + repeated_text(depth, "g(") + "\n" +
                   repeated_text(inner_lines, "        1,\n") + "        2" +
                   repeated_text(depth, ")") + " junk\n}\n";
        case Shape::struct_literal:
            return "fn f() {\n    x = " + repeated_text(depth, "S { a: ") + "\n" +
                   repeated_text(inner_lines, "        b: 1,\n") + "        c: 2" +
                   repeated_text(depth, " }") + " junk\n}\n";
    }
    std::unreachable();
}

// The depths of the table, and the lines of the body (about 2,000, as in recovery_scaling_test).
constexpr std::array<std::size_t, 5> kNestDepths{1, 16, 64, 256, 1000};
constexpr std::size_t kNestInnerLines = 2000;

// The bound of a shape: the steps for a token at depth D are at most 1.15 x (base + per_level x
// min(D, 256)), and never more than 256, the line that this gate keeps for a token (the depth guard
// stops the nesting at 256 levels). The model is a rescan of the tokens of each failing level:
// per_level is the steps a token gains from each level whose statement fails and is rolled back.
// The values are read from the table of the measurements (2,000 inner lines):
//   - base 5 is the cost of a token with no failing level (4.0 to 4.9 measured, 5.9 at D = 1 for
//     the shapes that rescan);
//   - for, block, catch, unclosed if, call arguments and struct literal do not rescan: their
//     measured steps are flat from D = 1 to D = 64, so per_level is 0;
//   - match arm: 20.8 at D = 16 and 67.8 at D = 64, a slope of 0.978 a level, rounded up to 0.98;
//   - malformed else: 20.8 at D = 16 and 68.2 at D = 64, so 0.99 a level (the same as the if/else
//     family of recovery_scaling_test, whose per-level cost is 0.99);
//   - mixed levels: one in three levels rescans (an if, closed by an else with a value):
//     10.9 at D = 16 and 26.6 at D = 64, so 0.33 a level.
struct NestModel {
    Shape shape;
    double base;
    double per_level;
};

constexpr std::array<NestModel, 9> kNestModels{{
    {.shape = Shape::for_then_junk, .base = 5, .per_level = 0},
    {.shape = Shape::block_then_junk, .base = 5, .per_level = 0},
    {.shape = Shape::catch_then_junk, .base = 5, .per_level = 0},
    {.shape = Shape::match_arm_then_junk, .base = 5, .per_level = 0.98},
    {.shape = Shape::unclosed_if, .base = 5, .per_level = 0},
    {.shape = Shape::malformed_else, .base = 5, .per_level = 0.99},
    {.shape = Shape::mixed_levels, .base = 5, .per_level = 0.33},
    {.shape = Shape::call_arguments, .base = 5, .per_level = 0},
    {.shape = Shape::struct_literal, .base = 5, .per_level = 0},
}};

constexpr double kNestSlack = 1.15;
constexpr double kStepsPerTokenLine = 256.0;

[[nodiscard]] double allowed_steps_per_token(const NestModel& model, std::size_t depth) noexcept {
    const double levels = static_cast<double>(std::min<std::size_t>(depth, nex::kMaxDepth));
    return std::min(kStepsPerTokenLine, kNestSlack * (model.base + (model.per_level * levels)));
}

[[nodiscard]] double steps_per_token(const Measure& one) noexcept {
    return static_cast<double>(one.cursor_steps) / static_cast<double>(one.tokens);
}

void print_shape_row(Shape shape, std::size_t depth, const Measure& one, double allowed) {
    std::println("  {:<20} D={:>4} tokens={:>7} steps/tok={:>7.2f} bound/tok={:>7.2f} "
                 "nodes/tok={:>5.2f} regions={:>5} diagnostics={:>5}",
                 shape_name(shape), depth, one.tokens, steps_per_token(one), allowed,
                 static_cast<double>(one.nodes) / static_cast<double>(one.tokens), one.regions,
                 one.diagnostics);
}

// The steps for a token of every pair of measures agree within 5%: the cost of a token does not
// depend on the size of the file.
[[nodiscard]] std::vector<std::string> same_rate_problems(const std::vector<Measure>& measures) {
    std::vector<std::string> problems;
    for (const Measure& small : measures) {
        for (const Measure& large : measures) {
            if (steps_per_token(large) > (1 + kSlopeTolerance) * steps_per_token(small)) {
                problems.push_back(std::format("{:.2f} steps a token at {} tokens, {:.2f} at {}",
                                               steps_per_token(small), small.tokens,
                                               steps_per_token(large), large.tokens));
            }
        }
    }
    return problems;
}

TEST(ScalingNested, StepsPerTokenStayWithinTheModelOfEachShape) {
    std::println("nested shapes, {} inner lines: steps for a token, the bound of the model and "
                 "the nodes and regions",
                 kNestInnerLines);
    for (const NestModel& model : kNestModels) {
        SCOPED_TRACE(std::string{shape_name(model.shape)});
        for (const std::size_t depth : kNestDepths) {
            SCOPED_TRACE(depth);
            const Measure one = measure(shape_text(model.shape, depth, kNestInnerLines));
            const double allowed = allowed_steps_per_token(model, depth);
            print_shape_row(model.shape, depth, one, allowed);
            EXPECT_LE(steps_per_token(one), allowed);
            EXPECT_GE(one.diagnostics, 1U);
        }
    }
}

TEST(ScalingNested, EachShapeIsLinearInTheFileAtDepth64) {
    constexpr std::size_t kDepth = 64;
    constexpr std::array<std::size_t, 3> kInner{2000, 8000, 32000};
    std::println("nested shapes at D = {}: steps for a token by the number of inner lines", kDepth);
    for (const Shape shape : kShapes) {
        SCOPED_TRACE(std::string{shape_name(shape)});
        std::vector<Measure> measures;
        for (const std::size_t inner : kInner) {
            measures.push_back(measure(shape_text(shape, kDepth, inner)));
            std::println("  {:<20} inner={:>6} tokens={:>8} steps/tok={:>7.2f}", shape_name(shape),
                         inner, measures.back().tokens, steps_per_token(measures.back()));
        }
        expect_no_problems(same_rate_problems(measures));
    }
}

}  // namespace
