// Informational measurement of how the syntax tree is stored (slice 3, step 4a'): the time that
// lexing, parsing and destroying the tree take, on the generated files of
// tests/unit/storage_workloads.hpp. It is not a test and asserts nothing; a time is supporting
// evidence. The counts (allocations, bytes) come from tests/unit/alloc_count_test.cpp, which is
// the executable that counts: this one is linked with the default allocation functions, so the
// times are those of the code, not of a counting allocator.
//
// Build and run on a release preset (see bench/README.md for the comparison of two builds):
//   cmake --build --preset clang-cl-release --target parse_storage_bench
//   build/clang-cl-release/bench/parse_storage_bench.exe [rounds]
//
// Method. A round times each workload once, and the rounds rotate the order of the workloads, so
// that no workload always runs after the same other one. One sample is the mean of a number of
// repetitions that makes the sample last some twenty milliseconds. The table gives the median of
// the rounds and the minimum and maximum. At least 7 rounds run.
//   lex      lex(map, file), the token vector kept alive until the clock stops.
//   parser   parse(map, file) minus lex(map, file), of the same repetitions: there is no public
//            entry that takes tokens, and parse() runs the lexer inside it. The difference is taken
//            for each round before the median.
//   destroy  the destruction of the ParseResult (the tree and the diagnostics).
//   total    parse() and destroy of the same repetition (the lexer included): the number that a
//            storage change moves.
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "source_fixture.hpp"
#include "storage_workloads.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <memory>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] constexpr double seconds_between(Clock::time_point start,
                                               Clock::time_point stop) noexcept {
    return std::chrono::duration<double>(stop - start).count();
}

// One repetition of the three steps on one file. Returns the nodes of the tree, which the caller
// adds up: the result is read, so the work cannot be dropped.
struct Repetition {
    double lex{};
    double parse{};
    double destroy{};
    std::uint64_t nodes{};
};

[[nodiscard]] Repetition repeat_once(const nex_test::Fixture& fixture) {
    Repetition once;
    {
        const Clock::time_point start = Clock::now();
        const std::expected<nex::LexResult, nex::SourceError> lexed =
            nex::lex(fixture.map, fixture.id);
        const Clock::time_point stop = Clock::now();
        once.lex = seconds_between(start, stop);
        once.nodes += lexed->tokens.size();
    }
    std::optional<nex::ParseResult> result;
    const Clock::time_point start = Clock::now();
    result.emplace(nex::parse(fixture.map, fixture.id).value());
    const Clock::time_point parsed = Clock::now();
    once.nodes += result->tree.node_count();
    result.reset();
    const Clock::time_point destroyed = Clock::now();
    once.parse = seconds_between(start, parsed);
    once.destroy = seconds_between(parsed, destroyed);
    return once;
}

// What a sample measured, in seconds per repetition.
struct Sample {
    double lex{};
    double parse{};
    double destroy{};
};

// The mean of repetitions per repetition, added to checksum for what it read.
[[nodiscard]] Sample take_sample(const nex_test::Fixture& fixture, std::size_t repetitions,
                                 std::uint64_t& checksum) {
    Sample sample;
    for (std::size_t index = 0; index < repetitions; ++index) {
        const Repetition once = repeat_once(fixture);
        sample.lex += once.lex;
        sample.parse += once.parse;
        sample.destroy += once.destroy;
        checksum += once.nodes;
    }
    const auto count = static_cast<double>(repetitions);
    return Sample{.lex = sample.lex / count,
                  .parse = sample.parse / count,
                  .destroy = sample.destroy / count};
}

// How many repetitions make one sample last about twenty milliseconds, from one warm-up run.
[[nodiscard]] std::size_t repetitions_for(const nex_test::Fixture& fixture,
                                          std::uint64_t& checksum) {
    constexpr double kSampleSeconds = 0.02;
    constexpr std::size_t kMost = 2000;
    const Repetition warm = repeat_once(fixture);
    checksum += warm.nodes;
    const double one = warm.lex + warm.parse + warm.destroy;
    const auto wanted = static_cast<std::size_t>(kSampleSeconds / std::max(one, 1e-9));
    return std::clamp<std::size_t>(wanted, 1, kMost);
}

[[nodiscard]] double median_of(std::vector<double> values) {
    std::ranges::sort(values);
    const std::size_t middle = values.size() / 2;
    return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2.0;
}

// Microseconds: the median of the rounds, then the smallest and the largest.
struct Spread {
    double median{};
    double min{};
    double max{};
};

[[nodiscard]] Spread spread_of(std::span<const double> seconds) {
    const auto [low, high] = std::ranges::minmax(seconds);
    const double median = median_of(std::vector<double>(seconds.begin(), seconds.end()));
    return Spread{.median = median * 1e6, .min = low * 1e6, .max = high * 1e6};
}

// What one parse of a workload gives, which does not depend on how the tree is stored: the tokens
// and the nodes of the tree. Two builds that disagree on it were not given the same input, or do
// not parse alike, and their times are not comparable.
struct Check {
    std::uint64_t tokens{};
    std::uint64_t nodes{};
};

[[nodiscard]] Check check_of(const nex_test::Fixture& fixture) {
    const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
    const nex::ParseResult parsed = nex::parse(fixture.map, fixture.id).value();
    return Check{.tokens = lexed.tokens.size(), .nodes = parsed.tree.node_count()};
}

}  // namespace

int main(int argc, char** argv) {
    constexpr std::size_t kDefaultRounds = 21;
    constexpr std::size_t kLeastRounds = 7;
    std::size_t rounds = kDefaultRounds;
    const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
    if (arguments.size() > 1) {
        const std::string_view argument{arguments[1]};
        const char* const first = std::to_address(argument.begin());
        const char* const last = std::to_address(argument.end());
        const std::from_chars_result parsed = std::from_chars(first, last, rounds);
        if (parsed.ec != std::errc{} || parsed.ptr != last) {
            std::println(stderr, "parse_storage_bench: the rounds must be a number, not '{}'",
                         argument);
            return 2;
        }
    }
    rounds = std::max(rounds, kLeastRounds);

    const std::vector<nex_test::Workload> workloads = nex_test::storage_workloads();
    std::vector<nex_test::Fixture> fixtures;
    fixtures.reserve(workloads.size());
    for (const nex_test::Workload& workload : workloads) {
        fixtures.push_back(nex_test::make_fixture(workload.text));
    }

    std::println(
        "parse_storage_bench: {} rounds, rotated; node sizes: decl {} type {} expr {} bytes",
        rounds, sizeof(nex::DeclNode), sizeof(nex::TypeNode), sizeof(nex::ExprNode));

    std::uint64_t checksum = 0;
    std::vector<std::size_t> repetitions;
    repetitions.reserve(fixtures.size());
    for (const nex_test::Fixture& fixture : fixtures) {
        repetitions.push_back(repetitions_for(fixture, checksum));
    }
    std::vector<std::vector<double>> lex(workloads.size());
    std::vector<std::vector<double>> parser(workloads.size());
    std::vector<std::vector<double>> destroy(workloads.size());
    std::vector<std::vector<double>> total(workloads.size());
    for (std::size_t round = 0; round < rounds; ++round) {
        for (std::size_t step = 0; step < workloads.size(); ++step) {
            const std::size_t index = (step + round) % workloads.size();
            const Sample sample = take_sample(fixtures[index], repetitions[index], checksum);
            lex[index].push_back(sample.lex);
            parser[index].push_back(sample.parse - sample.lex);
            destroy[index].push_back(sample.destroy);
            total[index].push_back(sample.parse + sample.destroy);
        }
    }

    // One row for each phase of each workload. bench/compare_parse_storage.ps1 reads these rows.
    std::println("\nTimes in microseconds per run: median [min .. max] of {} rounds", rounds);
    const auto print_row = [](std::string_view name, std::string_view what, const Spread& spread) {
        std::println("{:<22} {:<8} {:>12.1f} [{:>12.1f} ..{:>12.1f}]", name, what, spread.median,
                     spread.min, spread.max);
    };
    for (std::size_t index = 0; index < workloads.size(); ++index) {
        const std::string& name = workloads[index].name;
        print_row(name, "lex", spread_of(lex[index]));
        print_row(name, "parser", spread_of(parser[index]));
        print_row(name, "destroy", spread_of(destroy[index]));
        print_row(name, "total", spread_of(total[index]));
    }
    // One row for each workload, the same for every build and every run. The script that compares
    // two builds refuses to compare them when these rows differ.
    std::println("\nWhat a parse of each workload gives (the same for any layout)");
    for (const auto [workload, fixture] : std::views::zip(workloads, fixtures)) {
        const Check check = check_of(fixture);
        std::println("check {:<22} tokens {} nodes {}", workload.name, check.tokens, check.nodes);
    }
    // The sum depends on how many repetitions the clock chose, so it differs from run to run: it is
    // printed only so that the work is read and cannot be dropped.
    std::println("\nchecksum {} (read so that the work is not dropped)", checksum);
    return 0;
}
