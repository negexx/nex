// The harness of step 14b (nex_frontend_measure): the inputs by name, the arguments, the median and
// the spread, the counting allocator's new figures, and one measured run. The executable asserts
// nothing, so what it prints is only as good as these functions.
//
// This test is its own executable because it links the counting allocator (alloc_counter.cpp),
// which replaces the global allocation functions.
#include "alloc_counter.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/parser.hpp"
#include "generated_inputs.hpp"
#include "measure_core.hpp"
#include "parse_fixture.hpp"
#include "source_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex_test::Phase;

// The arguments, as the executable passes them.
[[nodiscard]] std::expected<nex_test::MeasureOptions, std::string>
arguments(std::vector<std::string_view> args) {
    return nex_test::parse_measure_arguments(args);
}

// One run of a phase on a generated input, with no limit on the diagnostics, so that the counts are
// those of the input.
[[nodiscard]] nex_test::Sample run_of(std::string_view input, std::size_t units, Phase phase) {
    const std::optional<std::string> text = nex_test::make_measure_input(input, units);
    EXPECT_TRUE(text.has_value()) << input;
    const nex_test::Fixture fixture = nex_test::make_fixture(text.value_or(""));
    const std::expected<nex_test::Sample, std::string> sample =
        nex_test::measure_run(fixture.map, fixture.id, phase, nex::kNoDiagnosticLimit);
    EXPECT_TRUE(sample.has_value()) << input;
    return sample.value_or(nex_test::Sample{});
}

[[nodiscard]] double value_of(const nex_test::Sample& sample, std::string_view key) {
    const std::optional<double> value = nex_test::field_of(sample, key);
    EXPECT_TRUE(value.has_value()) << key;
    return value.value_or(-1.0);
}

// ----- The inputs -----

TEST(MeasureInputs, EveryNamedInputMakesTextAndAnUnknownNameMakesNone) {
    for (const std::string& name : nex_test::measure_input_names()) {
        const std::optional<std::string> text = nex_test::make_measure_input(name, 20);
        ASSERT_TRUE(text.has_value()) << name;
        EXPECT_FALSE(text->empty()) << name;
    }
    EXPECT_FALSE(nex_test::make_measure_input("no-such-input", 20).has_value());
    EXPECT_EQ(nex_test::measure_input_names().size(), nex_test::kFamilies.size() + 4);
}

TEST(MeasureInputs, TheFamiliesOfStep14aAreTheOnesOfGenerate) {
    for (const nex_test::Family family : nex_test::kFamilies) {
        EXPECT_EQ(nex_test::make_measure_input(nex_test::family_name(family), 30),
                  nex_test::generate(family, 30))
            << nex_test::family_name(family);
    }
}

TEST(MeasureInputs, TheValidInputsParseWithNoDiagnostic) {
    for (const std::string_view name :
         {"many-small-items", "long-statement-list", "one-very-long-line", "long-binary-chain",
          "long-call-arguments", "nesting-under-limit"}) {
        const nex_test::Sample sample = run_of(name, 40, Phase::both);
        EXPECT_EQ(value_of(sample, "diagnostics"), 0) << name;
        EXPECT_EQ(value_of(sample, "regions"), 0) << name;
    }
    // Enough generated programs to hold some that begin with a byte order mark.
    const nex_test::Sample programs = run_of("valid-program", 300000, Phase::both);
    EXPECT_EQ(value_of(programs, "diagnostics"), 0);
    EXPECT_EQ(value_of(programs, "regions"), 0);
}

// The call chain and the method chain of scaling_test.cpp are families of generated_inputs.hpp, so
// the harness measures them by name, and their text parses with no diagnostic.
TEST(MeasureInputs, TheChainFamiliesAreMeasureInputsThatParseWithNoDiagnostic) {
    const std::vector<std::string> names = nex_test::measure_input_names();
    for (const std::string_view name : {"long-call-chain", "long-method-chain"}) {
        EXPECT_TRUE(std::ranges::contains(names, std::string{name})) << name;
        const nex_test::Sample sample = run_of(name, 40, Phase::both);
        EXPECT_EQ(value_of(sample, "diagnostics"), 0) << name;
        EXPECT_EQ(value_of(sample, "regions"), 0) << name;
    }
}

TEST(MeasureInputs, TheErrorInputsHaveARegionAndADiagnosticForEachUnit) {
    for (const std::string_view name :
         {"error-in-every-item", "error-in-every-statement", "error-in-every-member",
          "unclosed-bracket-in-every-item"}) {
        const nex_test::Sample sample = run_of(name, 40, Phase::both);
        EXPECT_EQ(value_of(sample, "regions"), 40) << name;
        EXPECT_EQ(value_of(sample, "diagnostics"), 40) << name;
    }
}

TEST(MeasureInputs, TheNestedFailureHasOneRegionForEachLevelAndTheSizeIsTheTarget) {
    const nex_test::Sample sample = run_of("nested-failure", 16, Phase::both);
    EXPECT_EQ(value_of(sample, "regions"), 16);
    const std::optional<std::string> text = nex_test::make_measure_input("valid-program", 40000);
    ASSERT_TRUE(text.has_value());
    EXPECT_GE(text->size(), 40000U);
    EXPECT_LT(text->size(), 40000U + 20000U);
    EXPECT_EQ(text, nex_test::make_measure_input("valid-program", 40000));
}

// ----- The arguments -----

TEST(MeasureArguments, AnInputUnitsAndRunsWithTheDefaults) {
    const auto options = arguments({"long-binary-chain", "200", "7"});
    ASSERT_TRUE(options.has_value());
    EXPECT_EQ(options->input, "long-binary-chain");
    EXPECT_EQ(options->units, 200U);
    EXPECT_EQ(options->runs, 7U);
    EXPECT_EQ(options->phase, Phase::both);
    EXPECT_FALSE(options->keep);
    EXPECT_TRUE(options->file.empty());
}

TEST(MeasureArguments, AFileAndTheOptions) {
    const auto options = arguments({"--file", "a.nex", "3", "--phase", "lex", "--keep"});
    ASSERT_TRUE(options.has_value());
    EXPECT_EQ(options->file, std::filesystem::path{"a.nex"});
    EXPECT_EQ(options->runs, 3U);
    EXPECT_EQ(options->phase, Phase::lex);
    EXPECT_TRUE(options->keep);
    const auto parse_only =
        arguments({"valid-program", "1000000", "3", "--keep", "--phase", "parse"});
    ASSERT_TRUE(parse_only.has_value());
    EXPECT_EQ(parse_only->phase, Phase::parse);
    EXPECT_EQ(parse_only->units, 1000000U);
    const auto json = arguments({"error-in-every-item", "1000", "3", "--phase", "json"});
    ASSERT_TRUE(json.has_value());
    EXPECT_EQ(json->phase, Phase::json);
    const auto text = arguments({"error-in-every-item", "1000", "3", "--phase", "text"});
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->phase, Phase::text);
    const auto none = arguments({"many-small-items", "1", "1", "--phase", "none"});
    ASSERT_TRUE(none.has_value());
    EXPECT_EQ(none->phase, Phase::none);
}

TEST(MeasureArguments, EveryPhaseNameRoundTrips) {
    for (const Phase phase :
         {Phase::none, Phase::lex, Phase::parse, Phase::both, Phase::text, Phase::json}) {
        EXPECT_EQ(nex_test::phase_of(nex_test::phase_name(phase)), phase);
    }
    EXPECT_FALSE(nex_test::phase_of("").has_value());
}

TEST(MeasureArguments, EveryBadCommandLineIsAnError) {
    const std::vector<std::vector<std::string_view>> bad{
        {},
        {"many-small-items"},
        {"many-small-items", "200"},
        {"no-such-input", "200", "3"},
        {"many-small-items", "0", "3"},
        {"many-small-items", "-1", "3"},
        {"many-small-items", "20x", "3"},
        {"many-small-items", "", "3"},
        {"many-small-items", "200", "0"},
        {"many-small-items", "200", "three"},
        {"--file", "a.nex"},
        {"--file", "a.nex", "0"},
        {"many-small-items", "200", "3", "--phase"},
        {"many-small-items", "200", "3", "--phase", "lexer"},
        {"many-small-items", "200", "3", "--unknown"},
        {"many-small-items", "200", "3", "extra"},
    };
    for (const std::vector<std::string_view>& args : bad) {
        EXPECT_FALSE(arguments(args).has_value()) << args.size();
    }
}

// ----- The series -----

TEST(MeasureSpread, TheMedianOfAnOddAndAnEvenCountAndTheExtremes) {
    const nex_test::Spread odd = nex_test::spread_of({9.0, 1.0, 5.0});
    EXPECT_DOUBLE_EQ(odd.median, 5.0);
    EXPECT_DOUBLE_EQ(odd.min, 1.0);
    EXPECT_DOUBLE_EQ(odd.max, 9.0);
    const nex_test::Spread even = nex_test::spread_of({4.0, 10.0, 2.0, 8.0});
    EXPECT_DOUBLE_EQ(even.median, 6.0);
    EXPECT_DOUBLE_EQ(even.min, 2.0);
    EXPECT_DOUBLE_EQ(even.max, 10.0);
    EXPECT_DOUBLE_EQ(nex_test::spread_of({3.0}).median, 3.0);
    EXPECT_DOUBLE_EQ(nex_test::spread_of({}).median, 0.0);
}

TEST(MeasureSpread, ThePercentIsTheRangeOverTheMedianAndZeroForNoMedian) {
    EXPECT_DOUBLE_EQ(nex_test::spread_percent(nex_test::spread_of({8.0, 10.0, 12.0})), 40.0);
    EXPECT_DOUBLE_EQ(nex_test::spread_percent(nex_test::spread_of({5.0, 5.0, 5.0})), 0.0);
    EXPECT_DOUBLE_EQ(nex_test::spread_percent(nex_test::spread_of({})), 0.0);
}

TEST(MeasureLines, ARunLineAndTheSummaryLinesAreExact) {
    const nex_test::Sample first{{.key = "bytes", .value = 3600},
                                 {.key = "lex_ms", .value = 0.0214}};
    const nex_test::Sample second{{.key = "bytes", .value = 3600},
                                  {.key = "lex_ms", .value = 0.03}};
    const nex_test::Sample third{{.key = "bytes", .value = 3600},
                                 {.key = "lex_ms", .value = 0.0225}};
    EXPECT_EQ(nex_test::format_line(2, first), "run=2 bytes=3600 lex_ms=0.021");
    const std::vector<nex_test::Sample> samples{first, second, third};
    const std::vector<std::string> summary = nex_test::format_summary(samples);
    ASSERT_EQ(summary.size(), 2U);
    EXPECT_EQ(summary[0], "summary key=bytes median=3600 min=3600 max=3600 spread_pct=0.0");
    EXPECT_EQ(summary[1], "summary key=lex_ms median=0.022 min=0.021 max=0.030 spread_pct=38.2");
    EXPECT_TRUE(nex_test::format_summary({}).empty());
}

// ----- The counting allocator -----

// A compiler may drop an allocation that nothing observes. The address escapes through a volatile
// variable, which it must write, so the allocation stays (as in alloc_count_test.cpp).
void keep(const void* pointer) noexcept {
    const void* volatile escaped = pointer;
    static_cast<void>(escaped);
}

TEST(MeasureCounter, TheTotalAndThePeakAreCountedAndThePeakCanBeReset) {
    ASSERT_TRUE(nex_test::alloc_counting());
    nex_test::reset_peak();
    const nex_test::AllocStats start = nex_test::alloc_stats();
    EXPECT_EQ(start.peak_live_bytes, start.live_bytes);
    {
        const auto big = std::make_unique<std::array<char, 100000>>();
        const auto small = std::make_unique<std::array<char, 1000>>();
        keep(big.get());
        keep(small.get());
        const nex_test::AllocStats inside = nex_test::alloc_stats();
        EXPECT_EQ(inside.total_bytes - start.total_bytes, 101000U);
        EXPECT_EQ(inside.peak_live_bytes - start.live_bytes, 101000);
    }
    const nex_test::AllocStats end = nex_test::alloc_stats();
    EXPECT_EQ(end.live_bytes, start.live_bytes);
    EXPECT_EQ(end.total_bytes - start.total_bytes, 101000U);
    EXPECT_EQ(end.peak_live_bytes - start.live_bytes, 101000);
    nex_test::reset_peak();
    EXPECT_EQ(nex_test::alloc_stats().peak_live_bytes, end.live_bytes);
}

// ----- The clock -----

TEST(MeasureClock, TheMillisecondsBetweenTwoFixedTimePoints) {
    const nex_test::Clock::time_point start{};
    EXPECT_DOUBLE_EQ(nex_test::milliseconds_between(start, start), 0.0);
    EXPECT_DOUBLE_EQ(nex_test::milliseconds_between(start, start + std::chrono::microseconds{1500}),
                     1.5);
    EXPECT_DOUBLE_EQ(nex_test::milliseconds_between(start, start + std::chrono::seconds{2}),
                     2000.0);
}

// ----- One run -----

TEST(MeasureRun, ThePhaseSaysWhichFieldsExist) {
    const nex_test::Sample none = run_of("many-small-items", 50, Phase::none);
    EXPECT_EQ(none.size(), 1U);
    EXPECT_EQ(value_of(none, "bytes"), static_cast<double>(50 * 17));
    const nex_test::Sample lex = run_of("many-small-items", 50, Phase::lex);
    EXPECT_TRUE(nex_test::field_of(lex, "lex_ms").has_value());
    EXPECT_TRUE(nex_test::field_of(lex, "lex_allocs").has_value());
    EXPECT_FALSE(nex_test::field_of(lex, "parse_ms").has_value());
    const nex_test::Sample parse = run_of("many-small-items", 50, Phase::parse);
    EXPECT_TRUE(nex_test::field_of(parse, "parse_ms").has_value());
    EXPECT_TRUE(nex_test::field_of(parse, "free_ms").has_value());
    EXPECT_FALSE(nex_test::field_of(parse, "lex_ms").has_value());
    EXPECT_FALSE(nex_test::field_of(parse, "tokens").has_value());
    const nex_test::Sample both = run_of("many-small-items", 50, Phase::both);
    EXPECT_TRUE(nex_test::field_of(both, "lex_ms").has_value());
    EXPECT_TRUE(nex_test::field_of(both, "parse_ms").has_value());
}

TEST(MeasureRun, TheRenderingPhasesRenderEveryDiagnosticAndTheOthersDoNot) {
    EXPECT_FALSE(nex_test::field_of(run_of("error-in-every-item", 50, Phase::both), "render_ms")
                     .has_value());
    const nex_test::Sample text = run_of("error-in-every-item", 50, Phase::text);
    const nex_test::Sample json = run_of("error-in-every-item", 50, Phase::json);
    // Each diagnostic is a header, a location with a snippet and a note: well over 100 bytes.
    EXPECT_GT(value_of(text, "render_bytes"), 50 * 100.0);
    EXPECT_GT(value_of(json, "render_bytes"), 50 * 100.0);
    EXPECT_NE(value_of(text, "render_bytes"), value_of(json, "render_bytes"));
    EXPECT_GE(value_of(text, "render_live_bytes"), value_of(text, "render_bytes"));
    EXPECT_GE(value_of(json, "render_ms"), 0.0);
    EXPECT_EQ(value_of(text, "diagnostics"), 50);
    // A parse with nothing to report renders a document that is not empty (the JSON) or nothing.
    EXPECT_EQ(value_of(run_of("many-small-items", 50, Phase::text), "render_bytes"), 0);
    EXPECT_GT(value_of(run_of("many-small-items", 50, Phase::json), "render_bytes"), 0);
}

TEST(MeasureRun, TheTextIsTheTerminalFormAndTheJsonIsTheDocument) {
    const std::optional<std::string> input = nex_test::make_measure_input("error-in-every-item", 3);
    ASSERT_TRUE(input.has_value());
    const nex_test::Fixture fixture = nex_test::make_fixture(*input);
    const auto parsed = nex::parse(fixture.map, fixture.id);
    ASSERT_TRUE(parsed.has_value());
    nex_test::expect_valid_tree(fixture.map, fixture.id, *parsed);
    const std::string text = nex_test::render_of(fixture.map, parsed->diagnostics, Phase::text);
    const std::string json = nex_test::render_of(fixture.map, parsed->diagnostics, Phase::json);
    EXPECT_TRUE(json.starts_with('{'));
    EXPECT_FALSE(text.starts_with('{'));
    EXPECT_TRUE(text.contains("NX0102"));
    EXPECT_TRUE(json.contains("NX0102"));
}

TEST(MeasureRun, TheCountsOfALineAreThoseOfTheParse) {
    // `type T00000 = u8` and an LF: type, name, =, u8 and a line break, 5 tokens a unit, but the
    // last line break gives way to the eof.
    const nex_test::Sample sample = run_of("many-small-items", 50, Phase::both);
    EXPECT_EQ(value_of(sample, "tokens"), 50 * 5);
    EXPECT_EQ(value_of(sample, "diagnostics"), 0);
    EXPECT_GT(value_of(sample, "nodes"), 50);
    EXPECT_LE(value_of(sample, "nodes"), value_of(sample, "nodes_created"));
    // Recorded, and not negative: a short run may take less than a step of the clock.
    EXPECT_GE(value_of(sample, "lex_ms"), 0.0);
    EXPECT_GE(value_of(sample, "parse_ms"), 0.0);
}

// The counts that are the same on every run of one input.
void expect_same_counts(const nex_test::Sample& first, const nex_test::Sample& second) {
    for (const std::string_view key :
         {"tokens", "nodes", "regions", "lex_allocs", "lex_alloc_bytes", "lex_live_bytes",
          "lex_peak_bytes", "parse_allocs", "parse_alloc_bytes", "parse_live_bytes",
          "parse_peak_bytes", "diagnostics_live_bytes", "tree_live_bytes"}) {
        EXPECT_EQ(value_of(first, key), value_of(second, key)) << key;
    }
}

TEST(MeasureRun, TheAllocationsAreThoseOfTheCallAndAreTheSameOnEveryRun) {
    const std::optional<std::string> text =
        nex_test::make_measure_input("error-in-every-item", 100);
    ASSERT_TRUE(text.has_value());
    const nex_test::Fixture fixture = nex_test::make_fixture(*text);
    const nex_test::AllocStats before = nex_test::alloc_stats();
    {
        const auto parsed = nex::parse(fixture.map, fixture.id);
        ASSERT_TRUE(parsed.has_value());
    }
    const nex_test::AllocStats after = nex_test::alloc_stats();
    const auto first = nex_test::measure_run(fixture.map, fixture.id, Phase::both);
    const auto second = nex_test::measure_run(fixture.map, fixture.id, Phase::both);
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(value_of(*first, "parse_allocs"),
              static_cast<double>(after.allocations - before.allocations));
    EXPECT_EQ(value_of(*first, "parse_alloc_bytes"),
              static_cast<double>(after.total_bytes - before.total_bytes));
    expect_same_counts(*first, *second);
}

TEST(MeasureRun, TheDiagnosticsAndTheTreeAreTheWholeResultAndThePeakIsAboveIt) {
    const nex_test::Sample sample = run_of("error-in-every-statement", 300, Phase::both);
    const double result = value_of(sample, "parse_live_bytes");
    EXPECT_GT(result, 0.0);
    EXPECT_GT(value_of(sample, "diagnostics_live_bytes"), 300 * 100.0);
    EXPECT_GT(value_of(sample, "tree_live_bytes"), 0.0);
    EXPECT_EQ(value_of(sample, "diagnostics_live_bytes") + value_of(sample, "tree_live_bytes"),
              result);
    EXPECT_GE(value_of(sample, "parse_peak_bytes"), result);
    // The tokens are alive in the lexer's result, 12 bytes each, and the vector keeps its capacity.
    EXPECT_GE(value_of(sample, "lex_live_bytes"), value_of(sample, "tokens") * 12);
    EXPECT_GE(value_of(sample, "parse_alloc_bytes"), value_of(sample, "lex_alloc_bytes"));
}

TEST(MeasureRun, ThePeakFiguresAreThoseOfTheCallAndNotOfEarlierWork) {
    // A block far larger than anything these runs need, freed before the run: a peak that was not
    // reset at the start of a call would still show it.
    constexpr std::size_t kBlock = std::size_t{64} * 1024 * 1024;
    const auto after_a_large_block = [](std::string_view input, std::size_t units, Phase phase) {
        {
            const std::vector<char> block(kBlock);
            keep(block.data());
        }
        return run_of(input, units, phase);
    };
    const nex_test::Sample lex = after_a_large_block("many-small-items", 2000, Phase::lex);
    EXPECT_LT(value_of(lex, "lex_peak_bytes"), kBlock / 2);
    const nex_test::Sample parse = after_a_large_block("many-small-items", 2000, Phase::parse);
    EXPECT_LT(value_of(parse, "parse_peak_bytes"), kBlock / 2);
    // The rendering comes after the parse, whose peak holds the tokens, 12 bytes each. With no
    // diagnostic the rendering itself needs next to nothing.
    const nex_test::Sample text = after_a_large_block("many-small-items", 2000, Phase::text);
    EXPECT_LT(value_of(text, "render_peak_bytes"), value_of(text, "tokens") * 12);
}

TEST(MeasureRun, AnUnknownFileIdIsAnError) {
    const nex::SourceMap map;
    EXPECT_FALSE(nex_test::measure_run(map, nex::FileId{}, Phase::both).has_value());
    EXPECT_FALSE(nex_test::measure_run(map, nex::FileId{}, Phase::none).has_value());
}

// ----- The text of an input -----

// A path in the temporary directory that no other run of this test uses.
[[nodiscard]] std::filesystem::path temporary_input_path() {
    std::random_device random;
    return std::filesystem::temp_directory_path() /
           std::format("nex_measure_frontend_test_{:08x}{:08x}.nex", random(), random());
}

TEST(MeasureText, TwoRunsDoNotShareTheTemporaryFile) {
    EXPECT_NE(temporary_input_path(), temporary_input_path());
}

TEST(MeasureText, AFileIsReadAsItIsAndAMissingFileIsAnError) {
    const std::filesystem::path path = temporary_input_path();
    {
        std::ofstream stream{path, std::ios::binary};
        stream << "const a = 1\r\n";
    }
    nex_test::MeasureOptions options;
    options.file = path;
    const std::expected<std::string, std::string> text = nex_test::measure_text_of(options);
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(*text, "const a = 1\r\n");
    std::filesystem::remove(path);
    EXPECT_FALSE(nex_test::measure_text_of(options).has_value());
    nex_test::MeasureOptions unknown;
    unknown.input = "no-such-input";
    EXPECT_FALSE(nex_test::measure_text_of(unknown).has_value());
}

// ----- The limit on diagnostics -----

TEST(MeasureArguments, TheLimitOfDiagnosticsIsTheCompilersDefaultOrTheOneNamed) {
    const auto plain = arguments({"long-binary-chain", "200", "7"});
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(plain->max_errors, nex::kDefaultMaxDiagnostics);
    const auto none = arguments({"long-binary-chain", "200", "7", "--max-errors", "0"});
    ASSERT_TRUE(none.has_value());
    EXPECT_EQ(none->max_errors, nex::kNoDiagnosticLimit);
    const auto five = arguments({"--file", "a.nex", "1", "--max-errors", "5", "--keep"});
    ASSERT_TRUE(five.has_value());
    EXPECT_EQ(five->max_errors, 5U);
    EXPECT_FALSE(arguments({"long-binary-chain", "200", "7", "--max-errors", "x"}).has_value());
    EXPECT_FALSE(arguments({"long-binary-chain", "200", "7", "--max-errors", "-1"}).has_value());
    EXPECT_FALSE(arguments({"long-binary-chain", "200", "7", "--max-errors"}).has_value());
}

TEST(MeasureRun, TheLimitReachesTheLexerAndTheParser) {
    const std::optional<std::string> text = nex_test::make_measure_input("error-in-every-item", 50);
    ASSERT_TRUE(text.has_value());
    const nex_test::Fixture fixture = nex_test::make_fixture(*text + std::string(30, '$'));
    const auto diagnostics_of = [&fixture](std::size_t limit) {
        const auto sample =
            nex_test::measure_run(fixture.map, fixture.id, Phase::both, limit).value();
        return std::pair{value_of(sample, "lex_diagnostics"), value_of(sample, "diagnostics")};
    };
    EXPECT_EQ(diagnostics_of(10), (std::pair{11.0, 11.0}));
    const auto [lex_diagnostics, diagnostics] = diagnostics_of(nex::kNoDiagnosticLimit);
    EXPECT_EQ(lex_diagnostics, 30.0);
    EXPECT_GT(diagnostics, 50.0);
}

}  // namespace
