// nex_frontend_measure (slice 3, step 14b): lexes and parses one input many times and prints one
// line per run, then a summary line per number. See measure_core.hpp for what a run measures and
// kUsage for the arguments. Exit status 0 when it measured, 1 when the input could not be made or
// read, 2 for a usage error. It asserts nothing: it is a measurement, not a test, and CTest does
// not run it.
//
// Two executables are built from this file: nex_frontend_measure links the counting allocator
// (allocations and bytes, the numbers that are the same on every run) and
// nex_frontend_measure_timing links the switched-off one, so that its times and its peak working
// set are those of the code. The line `config` says which one printed it.
#include "alloc_counter.hpp"
#include "frontend/parser.hpp"
#include "measure_core.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdio>
#include <expected>
#include <format>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// Prints and flushes, so that a wrapper that reads the pipe sees each run as it ends.
void print_line(std::string_view line) {
    std::println("{}", line);
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> raw{argv, static_cast<std::size_t>(argc)};
    std::vector<std::string_view> args;
    for (const char* const argument : raw.subspan(1)) {
        args.emplace_back(argument);
    }
    const std::expected<nex_test::MeasureOptions, std::string> options =
        nex_test::parse_measure_arguments(args);
    if (!options) {
        std::println(stderr, "nex_frontend_measure: {}\n{}", options.error(), nex_test::kUsage);
        return 2;
    }
    std::expected<std::string, std::string> text = nex_test::measure_text_of(*options);
    if (!text) {
        std::println(stderr, "nex_frontend_measure: {}", text.error());
        return 1;
    }
    nex::SourceMap map;
    const std::expected<nex::FileId, nex::SourceError> file =
        map.add("measure.nex", std::move(*text));
    if (!file) {
        std::println(stderr, "nex_frontend_measure: {}", nex::to_string(file.error()));
        return 1;
    }
    print_line(std::format("config input={} units={} phase={} keep={} counting={} max_errors={}",
                           options->file.empty() ? options->input : options->file.string(),
                           options->units, nex_test::phase_name(options->phase),
                           options->keep ? 1 : 0, nex_test::alloc_counting() ? 1 : 0,
                           options->max_errors));

    // A parse result that stays alive through every run, when asked: the state of a process that
    // holds an earlier tree while it lexes again.
    std::optional<nex::ParseResult> kept;
    if (options->keep) {
        std::expected<nex::ParseResult, nex::SourceError> first =
            nex::parse(map, *file, options->max_errors, nex::DropBlocks::accepted);
        if (!first) {
            std::println(stderr, "nex_frontend_measure: {}", nex::to_string(first.error()));
            return 1;
        }
        kept.emplace(std::move(*first));
    }

    std::vector<nex_test::Sample> samples;
    for (std::size_t run = 1; run <= options->runs; ++run) {
        std::expected<nex_test::Sample, std::string> sample =
            nex_test::measure_run(map, *file, options->phase, options->max_errors);
        if (!sample) {
            std::println(stderr, "nex_frontend_measure: {}", sample.error());
            return 1;
        }
        print_line(nex_test::format_line(run, *sample));
        samples.push_back(std::move(*sample));
    }
    for (const std::string& line : nex_test::format_summary(samples)) {
        print_line(line);
    }
    return 0;
}
