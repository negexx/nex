// The scaling gate of the front end (slice 3, step 14a). The families of generated_inputs.hpp, and
// the call chains, silent regions and recovery breaks of this file, are parsed at 200, 2,000 and
// 20,000 units, and every count of LexStats and ParseStats (the lexer's scan steps, bracket
// operations and recovery breaks; the parser's cursor steps, nodes created, tokens skipped, error
// regions and silent regions) must grow no faster than the units:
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
// a malformed token in each else, mixed levels, call arguments and struct literals, and blocks in
// argument values (a catch, a match and an if). For each, the steps for a token at depths 1, 16,
// 64, 256 and 1000 are bounded by a model fitted to the measurements, its regions and diagnostics
// are exact facts, and at depth 64 they agree within 5% at 2,000, 8,000 and 32,000 inner lines. A
// `for` needs a range (`for x in 0..n {`): `for x in y {` is NX0102 at its brace, so the shape uses
// the range.
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "generated_inputs.hpp"
#include "parse_fixture.hpp"
#include "parse_properties.hpp"
#include "source_fixture.hpp"
#include "storage_workloads.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <optional>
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
    // LexStats::recovery_breaks: how often recovery rule R of the lexer acted.
    std::uint64_t recovery_breaks = 0;
    // ParseStats::tokens_skipped, error_regions and silent_regions.
    std::uint64_t skipped = 0;
    std::uint64_t regions = 0;
    std::uint64_t silent = 0;
    std::uint64_t diagnostics = 0;
};

// Texts of at most this many tokens are parsed with parse_checked (every validator, and two parses
// that must agree); the largest are parsed once, and their tree is checked with validate_syntax.
constexpr std::uint64_t kCheckedTokens = 12000;

// Every count of LexStats and ParseStats. The bindings name every member, so a count added to
// either does not compile until it is named here, and it then needs a row in kCounters.
void take_counts(const nex::ParseResult& result, Measure& measured) {
    const auto& [bytes_examined, bracket_operations, recovery_breaks] = result.lex_stats;
    const auto& [cursor_steps, nodes_created, tokens_skipped, error_regions, silent_regions] =
        result.parse_stats;
    measured.scan_steps = bytes_examined;
    measured.brackets = bracket_operations;
    measured.recovery_breaks = recovery_breaks;
    measured.cursor_steps = cursor_steps;
    measured.nodes = nodes_created;
    measured.skipped = tokens_skipped;
    measured.regions = error_regions;
    measured.silent = silent_regions;
}

[[nodiscard]] Measure measure(std::string text) {
    Measure measured;
    measured.bytes = text.size();
    const nex_test::Fixture fixture = nex_test::make_fixture(text);
    measured.tokens = nex::lex(fixture.map, fixture.id).value().tokens.size();
    const bool checked = measured.tokens <= kCheckedTokens;
    const nex::ParseResult result =
        checked ? nex_test::parse_checked(std::move(text)).result
                : nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit).value();
    if (!checked) {
        nex_test::expect_valid_tree(fixture.map, fixture.id, result);
    }
    take_counts(result, measured);
    measured.diagnostics = result.diagnostics.size();
    return measured;
}

using Counter = std::uint64_t Measure::*;

struct NamedCounter {
    std::string_view name;
    Counter counter;
};

constexpr std::array<NamedCounter, 8> kCounters{{
    {.name = "lexer scan steps", .counter = &Measure::scan_steps},
    {.name = "lexer bracket operations", .counter = &Measure::brackets},
    {.name = "lexer recovery breaks", .counter = &Measure::recovery_breaks},
    {.name = "parser cursor steps", .counter = &Measure::cursor_steps},
    {.name = "nodes created", .counter = &Measure::nodes},
    {.name = "tokens skipped", .counter = &Measure::skipped},
    {.name = "error regions", .counter = &Measure::regions},
    {.name = "silent regions", .counter = &Measure::silent},
}};

static_assert(kCounters.size() * sizeof(std::uint64_t) ==
                  sizeof(nex::LexStats) + sizeof(nex::ParseStats),
              "every count of LexStats and ParseStats is gated");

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

// The slope allows a second marginal cost 5% above the first, and no more. The first is 1.0 a unit
// (1,800 more over 1,800 units); the second is 1.049 (18,882 more over 18,000 units) or 1.051.
TEST(ScalingCheck, TheSlopeAllowsFivePercentAndRefusesMore) {
    EXPECT_TRUE(slope_problems("within", Counts{0, 1800, 20682}, gate_sizes()).empty());
    EXPECT_FALSE(slope_problems("outside", Counts{0, 1800, 20718}, gate_sizes()).empty());
}

// The check is two-sided: a marginal cost that falls by more than 5% is a problem, as one that
// rises is.
TEST(ScalingCheck, ASlopeThatFallsIsReportedAsWellAsOneThatRises) {
    // 2.0 a unit, then 1.0 a unit: the first is more than 5% above the second.
    EXPECT_FALSE(slope_problems("falling", Counts{0, 3600, 21600}, gate_sizes()).empty());
    // 1.0 a unit, then 2.0 a unit.
    EXPECT_FALSE(slope_problems("rising", Counts{0, 1800, 37800}, gate_sizes()).empty());
}

TEST(ScalingCheck, TheCountOfEachSizeIsTheCountOfThatMeasure) {
    std::array<Measure, 3> measures{};
    for (std::size_t index = 0; index < measures.size(); ++index) {
        measures.at(index).cursor_steps = 100 + index;
    }
    EXPECT_EQ(counts_of(measures, &Measure::cursor_steps), (Counts{100, 101, 102}));
}

// The parser's constants are bounds that the bound itself passes: kStepsPerToken cursor steps and
// kNodesPerToken nodes a token, each plus kWorkSlack, and one more is a problem.
TEST(ScalingCheck, TheConstantsOfTheParserAreBoundsOfEachToken) {
    constexpr std::uint64_t kTokens = 1000;
    const Measure at_bound{
        .tokens = kTokens,
        .cursor_steps = (nex_test::kStepsPerToken * kTokens) + nex_test::kWorkSlack,
        .nodes = (nex_test::kNodesPerToken * kTokens) + nex_test::kWorkSlack,
    };
    expect_no_problems(constant_problems(at_bound));
    Measure steps_over = at_bound;
    steps_over.cursor_steps += 1;
    EXPECT_FALSE(constant_problems(steps_over).empty());
    Measure nodes_over = at_bound;
    nodes_over.nodes += 1;
    EXPECT_FALSE(constant_problems(nodes_over).empty());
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

// Measures at the three sizes in which every counter is linear in the units (ten a unit), except
// the one given: that one is the square of the units. Without a counter, every counter is linear.
[[nodiscard]] std::array<Measure, 3> measures_by_units(std::optional<Counter> quadratic) {
    std::array<Measure, 3> measures{};
    for (std::size_t index = 0; index < measures.size(); ++index) {
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        Measure& one = measures.at(index);
        one.tokens = units;
        one.scan_steps = 10 * units;
        one.brackets = 10 * units;
        one.cursor_steps = 10 * units;
        one.nodes = 10 * units;
        one.recovery_breaks = 10 * units;
        one.skipped = 10 * units;
        one.regions = 10 * units;
        one.silent = 10 * units;
        if (quadratic.has_value()) {
            one.*quadratic.value() = units * units;
        }
    }
    return measures;
}

// The gate reports each of its eight counters under the counter's own name, and only that one when
// that one is quadratic. The linear measures pass.
TEST(ScalingGate, EachCounterOfTheGateIsReportedUnderItsOwnName) {
    constexpr std::array<std::pair<std::string_view, Counter>, 8> kGated{{
        {"lexer scan steps", &Measure::scan_steps},
        {"lexer bracket operations", &Measure::brackets},
        {"lexer recovery breaks", &Measure::recovery_breaks},
        {"parser cursor steps", &Measure::cursor_steps},
        {"nodes created", &Measure::nodes},
        {"tokens skipped", &Measure::skipped},
        {"error regions", &Measure::regions},
        {"silent regions", &Measure::silent},
    }};
    expect_no_problems(growth_problems_of(measures_by_units(std::nullopt)));
    for (const auto& [name, counter] : kGated) {
        SCOPED_TRACE(std::string{name});
        const std::vector<std::string> problems = growth_problems_of(measures_by_units(counter));
        EXPECT_FALSE(problems.empty());
        for (const std::string& problem : problems) {
            EXPECT_TRUE(problem.starts_with(name)) << problem;
        }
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

// ----- The call chains, the silent regions and the recovery breaks -----

// The families of generated_inputs.hpp have no chain of calls, no silent region and no recovery
// break, so those are generated here. Every unit has the same number of bytes.

// `const c = f()()()`: each unit is a call of what came before.
[[nodiscard]] std::string call_chain(std::size_t units) {
    return "const c = f" +
           nex_test::repeat_each(units, [](std::size_t) { return std::string{"()"}; }) + "\n";
}

// `const c = a.b().c()`: each unit is two members and two calls.
[[nodiscard]] std::string method_chain(std::size_t units) {
    return "const c = a" +
           nex_test::repeat_each(units, [](std::size_t) { return std::string{".b().c()"}; }) + "\n";
}

// A statement that is wrong, and more on the line of its function: the second region is silent.
[[nodiscard]] std::string silent_functions(std::size_t units) {
    return nex_test::repeat_each(units, [](std::size_t index) {
        return std::format("fn a{:05}() {{ let = 1 }}  garbage\n", index);
    });
}

// A call that is not closed before the next item: rule R of the lexer ends each but the last.
[[nodiscard]] std::string unclosed_calls(std::size_t units) {
    return nex_test::repeat_each(
        units, [](std::size_t index) { return std::format("const c{:05} = f(\n", index); });
}

using Generator = std::string (*)(std::size_t units);

[[nodiscard]] std::array<Measure, 3> measure_sizes(std::string_view name, Generator generate) {
    std::array<Measure, 3> measures{};
    for (std::size_t index = 0; index < measures.size(); ++index) {
        measures.at(index) = measure(generate(nex_test::kUnitCounts.at(index)));
        const Measure& one = measures.at(index);
        std::println("  {:<16} units={:>6} tokens={:>8} skipped={:>7} regions={:>6} silent={:>6} "
                     "breaks={:>6} brackets={:>6}",
                     name, nex_test::kUnitCounts.at(index), one.tokens, one.skipped, one.regions,
                     one.silent, one.recovery_breaks, one.brackets);
    }
    return measures;
}

// Whether the counter is larger at each size than at the one before: a count that stays is not
// gated by a family, whatever the gate says.
[[nodiscard]] bool grows(const std::array<Measure, 3>& measures, Counter counter) {
    const Counts counts = counts_of(measures, counter);
    return counts.at(0) < counts.at(1) && counts.at(1) < counts.at(2);
}

// Each of the counters grows from size to size.
void expect_growth_of(const std::array<Measure, 3>& measures,
                      std::initializer_list<Counter> counters) {
    for (const Counter counter : counters) {
        EXPECT_TRUE(grows(measures, counter));
    }
}

// One family of call chains: valid at every size, and linear.
void expect_linear_chain(Generator generate) {
    const std::array<Measure, 3> measures = measure_sizes("call chain", generate);
    for (std::size_t index = 0; index < measures.size(); ++index) {
        SCOPED_TRACE(nex_test::kUnitCounts.at(index));
        const Measure& one = measures.at(index);
        EXPECT_EQ(one.diagnostics, 0U);
        EXPECT_GE(one.nodes, nex_test::kUnitCounts.at(index));
        expect_no_problems(constant_problems(one));
    }
    expect_no_problems(growth_problems_of(measures));
    expect_growth_of(measures, {&Measure::scan_steps, &Measure::brackets, &Measure::cursor_steps,
                                &Measure::nodes});
}

TEST(ScalingFamilies, CallChainsAreValidAndLinear) {
    expect_linear_chain(call_chain);
    expect_linear_chain(method_chain);
}

TEST(ScalingFamilies, SilentRegionsAreLinear) {
    const std::array<Measure, 3> measures = measure_sizes("silent regions", silent_functions);
    for (std::size_t index = 0; index < measures.size(); ++index) {
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        SCOPED_TRACE(units);
        const Measure& one = measures.at(index);
        EXPECT_EQ(one.diagnostics, units);
        EXPECT_EQ(one.regions, 2 * units);
        EXPECT_EQ(one.silent, units);
        expect_no_problems(constant_problems(one));
    }
    expect_no_problems(growth_problems_of(measures));
    expect_growth_of(measures, {&Measure::skipped, &Measure::regions, &Measure::silent});
}

TEST(ScalingFamilies, RecoveryBreaksAreLinear) {
    const std::array<Measure, 3> measures = measure_sizes("recovery breaks", unclosed_calls);
    for (std::size_t index = 0; index < measures.size(); ++index) {
        const std::uint64_t units = nex_test::kUnitCounts.at(index);
        SCOPED_TRACE(units);
        const Measure& one = measures.at(index);
        EXPECT_EQ(one.recovery_breaks, units - 1);
        EXPECT_EQ(one.diagnostics, units);
        EXPECT_EQ(one.regions, units);
        expect_no_problems(constant_problems(one));
    }
    expect_no_problems(growth_problems_of(measures));
    EXPECT_TRUE(grows(measures, &Measure::recovery_breaks));
}

// The negative control of grows: a counter that stays is not one that a family gates.
TEST(ScalingCheck, ACountThatStaysDoesNotGrow) {
    std::array<Measure, 3> measures = measures_by_units(std::nullopt);
    EXPECT_TRUE(grows(measures, &Measure::silent));
    for (Measure& one : measures) {
        one.silent = 7;
    }
    EXPECT_FALSE(grows(measures, &Measure::silent));
}

// ----- The facts of the generated texts -----

// How many times `part` occurs in `text`, without overlaps.
[[nodiscard]] std::size_t occurrences(std::string_view text, std::string_view part) {
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string_view::npos;
         at = text.find(part, at + part.size())) {
        ++count;
    }
    return count;
}

// The depth of each line of a text of nested aliases: its `Option<` levels, and the leaf `u8` as
// one more level.
[[nodiscard]] std::vector<std::size_t> alias_depths(std::string_view text) {
    std::vector<std::size_t> depths;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        depths.push_back(occurrences(text.substr(start, end - start), "Option<") + 1);
        start = end + 1;
    }
    return depths;
}

// The nesting family has aliases of at most kNestingLevels (255) levels, one under the depth
// guard's limit of 256, and never 257. Its 200-unit size is one alias of 200 levels, a different
// structure from the 2,000 and 20,000 sizes, which are repeated aliases of 255 levels and a last
// one of the remainder. The baseline of the ratio is that one alias.
// The aliases of the nesting family at one size: every alias is at most kNestingLevels deep, the
// levels add up to the units, there are as many aliases as the levels need, and all but the last
// are full.
void expect_aliases_under_the_limit(std::size_t units) {
    SCOPED_TRACE(units);
    const std::vector<std::size_t> depths =
        alias_depths(nex_test::generate(nex_test::Family::nesting_under_limit, units));
    std::size_t levels = 0;
    for (const std::size_t depth : depths) {
        levels += depth;
        EXPECT_LE(depth, nex_test::kNestingLevels);
    }
    EXPECT_EQ(levels, units);
    EXPECT_EQ(depths.size(), (units + nex_test::kNestingLevels - 1) / nex_test::kNestingLevels);
    for (std::size_t index = 0; index + 1 < depths.size(); ++index) {
        EXPECT_EQ(depths.at(index), nex_test::kNestingLevels);
    }
}

TEST(ScalingGenerators, NestingAliasesHoldAtMostTheLevelsUnderTheLimit) {
    static_assert(nex_test::kNestingLevels < nex::kMaxDepth);
    for (const std::size_t units : nex_test::kUnitCounts) {
        expect_aliases_under_the_limit(units);
    }
}

// The repeated aliases at the two larger sizes: 2,000 units are 7 aliases of 255 and one of 215,
// and 20,000 units are 78 aliases of 255 and one of 110.
TEST(ScalingGenerators, TheLargerNestingSizesAreRepeatedAliasesOfTheLimit) {
    EXPECT_EQ(alias_depths(nex_test::generate(nex_test::Family::nesting_under_limit, 2000)).size(),
              8U);
    EXPECT_EQ(alias_depths(nex_test::generate(nex_test::Family::nesting_under_limit, 20000)).size(),
              79U);
}

// The one-line family is one line: its only line break is the last byte.
TEST(ScalingGenerators, OneVeryLongLineHasOneLineBreakAtTheEnd) {
    for (const std::size_t units : nex_test::kUnitCounts) {
        SCOPED_TRACE(units);
        const std::string text = nex_test::generate(nex_test::Family::one_very_long_line, units);
        EXPECT_EQ(occurrences(text, "\n"), 1U);
        EXPECT_EQ(text.find('\n'), text.size() - 1);
    }
}

// The binary chain is one expression of units + 1 operands: one `const` item whose operators are
// the units, and no diagnostic.
TEST(ScalingGenerators, TheBinaryChainIsOneExpressionOfTheUnitsOperators) {
    for (const std::size_t units : nex_test::kUnitCounts) {
        SCOPED_TRACE(units);
        const std::string text = nex_test::generate(nex_test::Family::long_binary_chain, units);
        EXPECT_EQ(occurrences(text, " + "), units);
        EXPECT_EQ(occurrences(text, "\n"), 1U);
        const nex_test::Fixture fixture = nex_test::make_fixture(text);
        const nex::ParseResult result = nex::parse(fixture.map, fixture.id).value();
        EXPECT_EQ(result.tree.items().size(), 1U);
        EXPECT_EQ(result.diagnostics.size(), 0U);
        nex_test::expect_valid_tree(fixture.map, fixture.id, result);
    }
}

// ----- The nested shapes beyond if/else -----

// The nested shapes of step 14a, beyond the if/else family of recovery_scaling_test.cpp. Each has
// `depth` levels of nesting around `inner_lines` lines of `g(1, 2, 3)`, and closes them with one
// failing line per level (except the unclosed shape, which is closed by the next item). The last
// three put a block in an argument value (`g(a catch {`, `g(match z {`, `g(if a {`); the match
// closes its arm and the match with `} }`, as its shape does).
//
// Which shapes cannot rescan by construction: call arguments, struct literals and call-if have one
// failing statement over the whole nest, so one region and one diagnostic whatever the depth. For,
// block and catch have a region per level, but only the innermost failure is a diagnostic, so the
// outer regions are silent and the work of a level is not repeated. The others rescan: a level
// whose statement fails scans its tokens again, and the model's per_level counts that.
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
    call_catch,
    call_match,
    call_if,
};

constexpr std::array<Shape, 12> kShapes{
    Shape::for_then_junk,       Shape::block_then_junk, Shape::catch_then_junk,
    Shape::match_arm_then_junk, Shape::unclosed_if,     Shape::malformed_else,
    Shape::mixed_levels,        Shape::call_arguments,  Shape::struct_literal,
    Shape::call_catch,          Shape::call_match,      Shape::call_if,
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
        case Shape::call_catch:
            return "call-catch";
        case Shape::call_match:
            return "call-match";
        case Shape::call_if:
            return "call-if";
    }
    std::unreachable();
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

// The text of a shape at `depth` levels, around `inner_lines` lines of calls. `for_opener` is the
// header of each level of the for shape: the valid one is a range (the default), and the negative
// test gives one that fails at its first level.
[[nodiscard]] std::string shape_text(Shape shape, std::size_t depth, std::size_t inner_lines,
                                     std::string_view for_opener = "for x in 0..n {\n") {
    // `piece` repeated `count` times, through repeat_each of storage_workloads.hpp.
    const auto times = [](std::size_t count, std::string_view piece) {
        return nex_test::repeat_each(count, [piece](std::size_t) { return std::string{piece}; });
    };
    const std::string inner = times(inner_lines, "g(1, 2, 3)\n");
    switch (shape) {
        case Shape::for_then_junk:
            return "fn f() {\n" + times(depth, for_opener) + inner + times(depth, "} junk\n") +
                   "}\n";
        case Shape::block_then_junk:
            return "fn f() {\n" + times(depth, "{\n") + inner + times(depth, "} junk\n") + "}\n";
        case Shape::catch_then_junk:
            return "fn f() {\n" + times(depth, "let a = g() catch {\n") + inner +
                   times(depth, "} junk\n") + "}\n";
        case Shape::match_arm_then_junk:
            return "fn f() {\n" + times(depth, "match z {\n.a => {\n") + inner +
                   times(depth, "} } junk\n") + "}\n";
        case Shape::unclosed_if:
            return "fn f() {\n" + times(depth, "if a {\n") + inner + "fn ok() { }\n";
        case Shape::malformed_else:
            return "fn f() {\n" + times(depth, "if a {\n") + inner + times(depth, "} else $\n") +
                   "}\n";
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
            return "fn f() {\n    x = " + times(depth, "g(") + "\n" +
                   times(inner_lines, "        1,\n") + "        2" + times(depth, ")") +
                   " junk\n}\n";
        case Shape::struct_literal:
            return "fn f() {\n    x = " + times(depth, "S { a: ") + "\n" +
                   times(inner_lines, "        b: 1,\n") + "        c: 2" + times(depth, " }") +
                   " junk\n}\n";
        case Shape::call_catch:
            return "fn f() {\n" + times(depth, "    x = g(a catch {\n") + inner +
                   times(depth, "} junk\n") + "}\n";
        case Shape::call_match:
            return "fn f() {\n" + times(depth, "    x = g(match z {\n.a => {\n") + inner +
                   times(depth, "} } junk\n") + "}\n";
        case Shape::call_if:
            return "fn f() {\n" + times(depth, "    x = g(if a {\n") + inner +
                   times(depth, "} junk\n") + "}\n";
    }
    std::unreachable();
}

// The regions and the diagnostics a shape shows at a depth, as measured with 2,000 inner lines. The
// depth guard stops every nest at nex::kMaxDepth levels: a shape that takes two levels a nest stops
// at 128 nests (the match arm and the catch), and one that takes three stops at 86 (the calls with
// a catch or a match, as measured). The facts are exact: a shape
// that rescanned, or that failed at a level it should not, would show other regions or diagnostics.
struct ShapeFacts {
    std::size_t regions;
    std::size_t diagnostics;
};

// The nests that the depth guard holds for a shape that takes `levels_per_nest` levels a nest: the
// guard's kMaxDepth levels, divided and rounded up (256 for one level, 128 for two, 86 for three).
[[nodiscard]] constexpr std::size_t nests_under_guard(std::size_t levels_per_nest) noexcept {
    return (nex::kMaxDepth + levels_per_nest - 1) / levels_per_nest;
}

[[nodiscard]] ShapeFacts expected_facts(Shape shape, std::size_t depth) noexcept {
    const std::size_t levels = std::min<std::size_t>(depth, nex::kMaxDepth);
    switch (shape) {
        case Shape::for_then_junk:
        case Shape::block_then_junk:
            // Every level is a region, and only the innermost failure is a diagnostic.
            return {.regions = levels, .diagnostics = 1};
        case Shape::catch_then_junk:
            return {.regions = std::min<std::size_t>(depth, nests_under_guard(2)),
                    .diagnostics = 1};
        case Shape::match_arm_then_junk: {
            const std::size_t nests = std::min<std::size_t>(depth, nests_under_guard(2));
            return {.regions = nests, .diagnostics = nests};
        }
        case Shape::unclosed_if: {
            // The next item closes the nest, so one region, and two once the guard is reached.
            const std::size_t regions = depth < nex::kMaxDepth ? 1 : 2;
            return {.regions = regions, .diagnostics = regions};
        }
        case Shape::malformed_else:
            // One diagnostic per `$`, and one more where the guard is reached.
            return {.regions = levels, .diagnostics = depth < nex::kMaxDepth ? depth : depth + 1};
        case Shape::mixed_levels:
            // The if levels (one in three) each give a diagnostic at their else.
            return {.regions = levels, .diagnostics = (levels + 2) / 3};
        case Shape::call_arguments:
        case Shape::struct_literal:
        case Shape::call_if:
            // One failing statement holds the whole nest: one region, one diagnostic.
            return {.regions = 1, .diagnostics = 1};
        case Shape::call_catch:
        case Shape::call_match: {
            // Each level takes three guard levels (the call, and the catch or the match with its
            // block), so the nests stop at 86, and each nest gives one region and one diagnostic.
            const std::size_t nests = std::min<std::size_t>(depth, nests_under_guard(3));
            return {.regions = nests, .diagnostics = nests};
        }
    }
    std::unreachable();
}

// The regions and the diagnostics of one parse, against the facts of its shape at the depth.
[[nodiscard]] std::vector<std::string> facts_problems(Shape shape, std::size_t depth,
                                                      const Measure& one) {
    const ShapeFacts expected = expected_facts(shape, depth);
    std::vector<std::string> problems;
    if (one.regions != expected.regions) {
        problems.push_back(std::format("{} at depth {}: {} regions, expected {}", shape_name(shape),
                                       depth, one.regions, expected.regions));
    }
    if (one.diagnostics != expected.diagnostics) {
        problems.push_back(std::format("{} at depth {}: {} diagnostics, expected {}",
                                       shape_name(shape), depth, one.diagnostics,
                                       expected.diagnostics));
    }
    return problems;
}

// The depths of the table, and the lines of the body (about 2,000, as in recovery_scaling_test).
constexpr std::array<std::size_t, 5> kNestDepths{1, 16, 64, 256, 1000};
constexpr std::size_t kNestInnerLines = 2000;

// The bound of a shape: the steps for a token at depth D are at most 1.15 x (base + per_level x
// nests), where nests is min(D, kMaxDepth / levels_per_nest): the depth guard stops the nesting at
// kMaxDepth levels, and a shape whose nest takes two levels is stopped at half as many nests. The
// bound is never more than 256 steps a token, the line that this gate keeps for a token. The model
// is a rescan of the tokens of each failing nest: per_level is the steps a token gains from each
// nest whose statement fails and is rolled back. The values are read from the table of the
// measurements (2,000 inner lines):
//   - base 5 is the cost of a token with no failing level (4.0 to 4.9 measured, 5.9 at D = 1 for
//     the shapes that rescan);
//   - for, block, catch, unclosed if, call arguments and struct literal do not rescan: their
//     measured steps are flat from D = 1 to D = 64, so per_level is 0;
//   - match arm: 20.8 at D = 16 and 67.8 at D = 64, a slope of 0.978 a nest, rounded up to 0.98.
//     It saturates at 128 nests (two levels each, as its regions show): 125.2 steps a token at
//     D = 256, against a bound of 150.0. A doubling of its cost at the cap would fail that bound;
//   - malformed else: 20.8 at D = 16 and 68.2 at D = 64, so 0.99 a nest (the same as the if/else
//     family of recovery_scaling_test, whose per-level cost is 0.99);
//   - mixed levels: one in three levels rescans (an if, closed by an else with a value):
//     10.9 at D = 16 and 26.6 at D = 64, so 0.33 a nest (one level each);
//   - call-catch and call-match: 20.8 and 20.8 at D = 16, 67.9 and 67.4 at D = 64, so 0.99 a nest,
//     and three levels a nest, so they stop at 86 nests (85.5 and 84.8 steps a token at D = 256);
//   - call-if: one region and 2.00 steps a token at every depth, so per_level is 0.
struct NestModel {
    Shape shape{};
    double base{};
    double per_level{};
    // The guard levels that one nest takes, as the regions show where they saturate: 2 for the
    // match arm and the catch (128 nests), 3 for the call with a catch or a match (86 nests), and 1
    // for the others.
    std::size_t levels_per_nest = 1;
};

constexpr std::array<NestModel, 12> kNestModels{{
    {.shape = Shape::for_then_junk, .base = 5, .per_level = 0},
    {.shape = Shape::block_then_junk, .base = 5, .per_level = 0},
    {.shape = Shape::catch_then_junk, .base = 5, .per_level = 0, .levels_per_nest = 2},
    {.shape = Shape::match_arm_then_junk, .base = 5, .per_level = 0.98, .levels_per_nest = 2},
    {.shape = Shape::unclosed_if, .base = 5, .per_level = 0},
    {.shape = Shape::malformed_else, .base = 5, .per_level = 0.99},
    {.shape = Shape::mixed_levels, .base = 5, .per_level = 0.33},
    {.shape = Shape::call_arguments, .base = 5, .per_level = 0},
    {.shape = Shape::struct_literal, .base = 5, .per_level = 0},
    {.shape = Shape::call_catch, .base = 5, .per_level = 0.99, .levels_per_nest = 3},
    {.shape = Shape::call_match, .base = 5, .per_level = 0.99, .levels_per_nest = 3},
    {.shape = Shape::call_if, .base = 5, .per_level = 0},
}};

constexpr double kNestSlack = 1.15;
constexpr double kStepsPerTokenLine = 256.0;
// The slope of a rescanning shape is fitted up to depth 64, before the guard truncates the cost,
// and there its bound is 1.04 to 1.17 times the steps measured (the table of the nested shapes).
constexpr std::size_t kFittedDepth = 64;
constexpr double kFitFactor = 1.5;

[[nodiscard]] double allowed_steps_per_token(const NestModel& model, std::size_t depth) noexcept {
    const std::size_t nests =
        std::min<std::size_t>(depth, nests_under_guard(model.levels_per_nest));
    const auto counted = static_cast<double>(nests);
    return std::min(kStepsPerTokenLine, kNestSlack * (model.base + (model.per_level * counted)));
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

// The same-rate check allows 4% between the steps a token of two sizes, and refuses 6%.
TEST(ScalingNested, SameRateAllowsFourPercentAndRefusesSixPercent) {
    const auto rate = [](std::uint64_t tokens, std::uint64_t steps) {
        return Measure{.tokens = tokens, .cursor_steps = steps};
    };
    // 4.00 and 4.16 steps a token.
    expect_no_problems(same_rate_problems({rate(1000, 4000), rate(4000, 16640)}));
    // 4.00 and 4.24 steps a token.
    EXPECT_FALSE(same_rate_problems({rate(1000, 4000), rate(4000, 16960)}).empty());
}

// The bound of a model that does not rescan is 1.15 times its base at every depth, and a bound that
// rises with the depth is capped at 256 steps a token.
TEST(ScalingNested, TheBoundOfTheModelIsItsSlackOverTheBaseAndCappedAt256) {
    const NestModel flat{.shape = Shape::for_then_junk, .base = 5, .per_level = 0};
    EXPECT_NEAR(allowed_steps_per_token(flat, 1), 5.75, 1e-9);
    EXPECT_NEAR(allowed_steps_per_token(flat, 64), 5.75, 1e-9);
    EXPECT_NEAR(allowed_steps_per_token(flat, 256), 5.75, 1e-9);
    const NestModel malformed{.shape = Shape::malformed_else, .base = 5, .per_level = 0.99};
    EXPECT_NEAR(allowed_steps_per_token(malformed, 64), 1.15 * (5 + (0.99 * 64)), 1e-9);
    // 1.15 x (5 + 0.99 x 256) is 297.1, above the cap, and so is every deeper bound.
    EXPECT_NEAR(allowed_steps_per_token(malformed, 256), 256.0, 1e-9);
    EXPECT_NEAR(allowed_steps_per_token(malformed, 1000), 256.0, 1e-9);
    // The match arm takes two levels a nest, so its bound stops at 128 nests, not at 256 levels.
    const NestModel match_arm{
        .shape = Shape::match_arm_then_junk, .base = 5, .per_level = 0.98, .levels_per_nest = 2};
    EXPECT_NEAR(allowed_steps_per_token(match_arm, 64), 1.15 * (5 + (0.98 * 64)), 1e-9);
    EXPECT_NEAR(allowed_steps_per_token(match_arm, 256), 1.15 * (5 + (0.98 * 128)), 1e-9);
    EXPECT_NEAR(allowed_steps_per_token(match_arm, 1000), 1.15 * (5 + (0.98 * 128)), 1e-9);
}

// One shape at one depth: its steps for a token within the bound of its model, the bound fitted (a
// rescanning shape up to kFittedDepth), and its regions and diagnostics as facts.
void expect_shape_at_depth(const NestModel& model, std::size_t depth) {
    SCOPED_TRACE(depth);
    const Measure one = measure(shape_text(model.shape, depth, kNestInnerLines));
    const double allowed = allowed_steps_per_token(model, depth);
    print_shape_row(model.shape, depth, one, allowed);
    EXPECT_LE(steps_per_token(one), allowed);
    // The per-nest slope is fitted: up to kFittedDepth the bound of a rescanning shape is at most
    // kFitFactor times the steps measured, so a slope that is loose is a failure.
    if (model.per_level > 0 && depth <= kFittedDepth) {
        EXPECT_LE(allowed, kFitFactor * steps_per_token(one));
    }
    EXPECT_GE(one.diagnostics, 1U);
    expect_no_problems(facts_problems(model.shape, depth, one));
}

TEST(ScalingNested, StepsPerTokenStayWithinTheModelOfEachShape) {
    std::println("nested shapes, {} inner lines: steps for a token, the bound of the model and "
                 "the nodes and regions",
                 kNestInnerLines);
    for (const NestModel& model : kNestModels) {
        SCOPED_TRACE(std::string{shape_name(model.shape)});
        for (const std::size_t depth : kNestDepths) {
            expect_shape_at_depth(model, depth);
        }
    }
}

// A `for` whose header is `for x in y {` fails at its first level (NX0102 at the brace: the header
// needs a range). Its regions and diagnostics are not the facts of the valid shape, so the facts
// report it: a shape that is rejected at its first level is not the shape that the gate measures.
TEST(ScalingNested, TheFactsReportAShapeThatFailsAtItsFirstLevel) {
    constexpr std::size_t kDepth = 16;
    const Measure valid = measure(shape_text(Shape::for_then_junk, kDepth, kNestInnerLines));
    expect_no_problems(facts_problems(Shape::for_then_junk, kDepth, valid));
    const Measure broken =
        measure(shape_text(Shape::for_then_junk, kDepth, kNestInnerLines, "for x in y {\n"));
    std::println("for-then-junk with `for x in y {{` at D = {}: {} regions, {} diagnostics", kDepth,
                 broken.regions, broken.diagnostics);
    EXPECT_FALSE(facts_problems(Shape::for_then_junk, kDepth, broken).empty());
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
        // The slope too: the cursor steps against the tokens, the units of the three sizes. The
        // steps of a shape of the table are linear in the tokens, so the marginal cost agrees
        // within 5%.
        Counts steps{};
        Counts tokens{};
        for (std::size_t index = 0; index < measures.size(); ++index) {
            steps.at(index) = measures.at(index).cursor_steps;
            tokens.at(index) = measures.at(index).tokens;
        }
        expect_no_problems(slope_problems(shape_name(shape), steps, tokens));
    }
}

}  // namespace
