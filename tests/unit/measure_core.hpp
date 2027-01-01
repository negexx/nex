// The core of nex_frontend_measure (slice 3, step 14b): the inputs by name, the arguments, one
// measured run and its line, and the median and the spread of a series. It is a header so that
// measure_frontend_test.cpp runs the same functions as the executable and the harness cannot break
// without a test failing. Nothing here is part of the compiler.
//
// A run measures, on a file that stays alive across the runs (the text and its source map):
//   - lex:   one call of nex::lex, the tokens alive until the clock stops;
//   - parse: one call of nex::parse, which lexes inside it, so its time includes the lexer's;
//   - free:  destroying the ParseResult, in two steps (the diagnostics, then the tree), so that the
//            bytes of each are known.
// The ParseResult is destroyed before the next run, as a real use would do. Allocation counts are
// read from alloc_counter.hpp and are present only in the build that counts; time and peak working
// set are the figures of the build that does not (see CMakeLists.txt and measure_frontend.ps1).
#pragma once

#include "alloc_counter.hpp"
#include "file_text.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "generated_inputs.hpp"
#include "program_generator.hpp"
#include "storage_workloads.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex_test {

// ----- The inputs -----

// The inputs besides the eight families of generated_inputs.hpp:
//   - error-in-every-member:          `struct S { a: u8, b }`, units times (a field with no type);
//   - unclosed-bracket-in-every-item: `fn f(` and a good function, units times;
//   - nested-failure:                 the family of storage_workloads.hpp with `units` levels of
//                                     failing `if` around kNestedFailureLines lines;
//   - valid-program:                  generated programs of the step 9 generator, seeds 1, 2, ...,
//                                     one after the other until the text has at least `units`
//                                     bytes (units is a size here, not a count).
inline constexpr std::string_view kMemberErrors = "error-in-every-member";
inline constexpr std::string_view kBracketErrors = "unclosed-bracket-in-every-item";
inline constexpr std::string_view kNestedFailure = "nested-failure";
inline constexpr std::string_view kValidProgram = "valid-program";

[[nodiscard]] inline std::vector<std::string> measure_input_names() {
    std::vector<std::string> names;
    names.reserve(kFamilies.size() + 4);
    for (const Family family : kFamilies) {
        names.emplace_back(family_name(family));
    }
    for (const std::string_view name :
         {kMemberErrors, kBracketErrors, kNestedFailure, kValidProgram}) {
        names.emplace_back(name);
    }
    return names;
}

[[nodiscard]] inline std::string valid_programs_of_size(std::size_t bytes) {
    Coverage coverage;
    std::string text;
    text.reserve(bytes + 4096);
    // Only the first program may begin with a byte order mark: one inside a file is an error. A
    // line feed after each keeps the last line of one program from joining the first of the next.
    constexpr std::string_view kMark = "\xEF\xBB\xBF";
    for (std::uint64_t seed = 1; text.size() < bytes; ++seed) {
        const std::string program = generate_program(seed, coverage).text;
        text +=
            (text.empty() || !program.starts_with(kMark)) ? program : program.substr(kMark.size());
        text += '\n';
    }
    return text;
}

// The text of the input that name says, or nullopt when there is none of that name.
[[nodiscard]] inline std::optional<std::string> make_measure_input(std::string_view name,
                                                                   std::size_t units) {
    for (const Family family : kFamilies) {
        if (family_name(family) == name) {
            return generate(family, units);
        }
    }
    if (name == kMemberErrors) {
        return repeat_each(units,
                           [](std::size_t) { return std::string{"struct S { a: u8, b }\n"}; });
    }
    if (name == kBracketErrors) {
        return repeat_each(units, [](std::size_t) { return std::string{"fn f(\nfn ok() { }\n"}; });
    }
    if (name == kNestedFailure) {
        return nested_failure_text(units, kNestedFailureLines);
    }
    if (name == kValidProgram) {
        return valid_programs_of_size(units);
    }
    return std::nullopt;
}

// ----- The arguments -----

// Which steps a run does. both is lex, then parse, then free, as the benchmark of step 4a' did; lex
// and parse alone are for the timing questions of the lexer (is its time the same when nothing else
// runs?) and for the peak working set of one step; none builds the input only, which is the
// baseline of the peak working set. text and json are lex, parse and free as well, and between
// them the rendering of every diagnostic of the result, in the text form or in the JSON document,
// which is what the cost of reporting a million errors is.
enum class Phase { none, lex, parse, both, text, json };

struct MeasureOptions {
    // The input: a name of measure_input_names with units, or a file.
    std::string input;
    std::size_t units = 0;
    std::filesystem::path file;
    std::size_t runs = 0;
    Phase phase = Phase::both;
    // Parse once before the first run and keep that result alive through all the runs.
    bool keep = false;
    // The most diagnostics that lex and parse keep (nex::kNoDiagnosticLimit: all).
    std::size_t max_errors = nex::kDefaultMaxDiagnostics;
};

[[nodiscard]] constexpr std::optional<Phase> phase_of(std::string_view name) noexcept {
    if (name == "none") {
        return Phase::none;
    }
    if (name == "lex") {
        return Phase::lex;
    }
    if (name == "parse") {
        return Phase::parse;
    }
    if (name == "both") {
        return Phase::both;
    }
    if (name == "text") {
        return Phase::text;
    }
    if (name == "json") {
        return Phase::json;
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view phase_name(Phase phase) noexcept {
    switch (phase) {
        case Phase::none:
            return "none";
        case Phase::lex:
            return "lex";
        case Phase::parse:
            return "parse";
        case Phase::both:
            return "both";
        case Phase::text:
            return "text";
        case Phase::json:
            return "json";
    }
    std::unreachable();
}

// A whole number of at least `least`, written in decimal digits only.
[[nodiscard]] constexpr std::optional<std::size_t> count_of(std::string_view text,
                                                            std::size_t least) noexcept {
    std::size_t value = 0;
    const char* const end = std::to_address(text.end());
    const auto [stop, error] = std::from_chars(std::to_address(text.begin()), end, value);
    if (error != std::errc{} || stop != end || text.empty() || value < least) {
        return std::nullopt;
    }
    return value;
}

inline constexpr std::string_view kUsage =
    "usage: nex_frontend_measure <input> <units> <runs> [--phase none|lex|parse|both|text|json] "
    "[--keep] [--max-errors <n>]\n"
    "       nex_frontend_measure --file <path> <runs> [--phase none|lex|parse|both|text|json] "
    "[--keep] [--max-errors <n>]";

// The positional part: `<input> <units> <runs>` or `--file <path> <runs>`.
[[nodiscard]] inline std::expected<std::size_t, std::string>
parse_positional(std::span<const std::string_view> args, MeasureOptions& options) {
    constexpr std::size_t kCount = 3;
    if (args.size() < kCount) {
        return std::unexpected{"too few arguments"};
    }
    const bool file = args.front() == "--file";
    const std::optional<std::size_t> runs = count_of(args[2], 1);
    if (!runs) {
        return std::unexpected{
            std::format("runs must be a number of at least 1, not `{}`", args[2])};
    }
    options.runs = *runs;
    if (file) {
        options.file = std::filesystem::path{args[1]};
        return kCount;
    }
    const std::vector<std::string> names = measure_input_names();
    if (!std::ranges::contains(names, std::string{args[0]})) {
        return std::unexpected{std::format("unknown input `{}`", args[0])};
    }
    const std::optional<std::size_t> units = count_of(args[1], 1);
    if (!units) {
        return std::unexpected{
            std::format("units must be a number of at least 1, not `{}`", args[1])};
    }
    options.input = std::string{args[0]};
    options.units = *units;
    return kCount;
}

[[nodiscard]] inline std::expected<MeasureOptions, std::string>
parse_measure_arguments(std::span<const std::string_view> args) {
    MeasureOptions options;
    const std::expected<std::size_t, std::string> used = parse_positional(args, options);
    if (!used) {
        return std::unexpected{used.error()};
    }
    for (std::size_t index = *used; index < args.size(); ++index) {
        if (args[index] == "--keep") {
            options.keep = true;
        } else if (args[index] == "--phase" && index + 1 < args.size()) {
            const std::optional<Phase> phase = phase_of(args[++index]);
            if (!phase) {
                return std::unexpected{std::format("unknown phase `{}`", args[index])};
            }
            options.phase = *phase;
        } else if (args[index] == "--max-errors" && index + 1 < args.size()) {
            const std::optional<std::size_t> max_errors = count_of(args[++index], 0);
            if (!max_errors) {
                return std::unexpected{
                    std::format("--max-errors must be a number, not `{}`", args[index])};
            }
            options.max_errors = *max_errors;
        } else {
            return std::unexpected{std::format("unknown option `{}`", args[index])};
        }
    }
    return options;
}

// ----- Series -----

struct Spread {
    double median = 0;
    double min = 0;
    double max = 0;
};

// The median (the mean of the two in the middle for an even count), the least and the most. All
// zero for no values.
[[nodiscard]] inline Spread spread_of(std::vector<double> values) {
    if (values.empty()) {
        return {};
    }
    std::ranges::sort(values);
    const std::size_t middle = values.size() / 2;
    const double median =
        values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2.0;
    return Spread{.median = median, .min = values.front(), .max = values.back()};
}

// How wide the series is against its median, in percent: (max - min) / median. Zero when the
// median is not positive.
[[nodiscard]] constexpr double spread_percent(const Spread& spread) noexcept {
    return spread.median > 0 ? 100.0 * (spread.max - spread.min) / spread.median : 0.0;
}

// ----- One run -----

// One number of a run. The key ends in _ms for a time in milliseconds, and a count otherwise.
struct Field {
    std::string key;
    double value;
};

using Sample = std::vector<Field>;

using Clock = std::chrono::steady_clock;

[[nodiscard]] inline double milliseconds_between(Clock::time_point start, Clock::time_point stop) {
    return std::chrono::duration<double, std::milli>(stop - start).count();
}

[[nodiscard]] inline std::optional<double> field_of(const Sample& sample, std::string_view key) {
    const auto found = std::ranges::find(sample, key, &Field::key);
    return found == sample.end() ? std::nullopt : std::optional<double>{found->value};
}

[[nodiscard]] inline bool is_time(std::string_view key) noexcept { return key.ends_with("_ms"); }

[[nodiscard]] inline std::string format_value(const Field& field) {
    return is_time(field.key) ? std::format("{:.3f}", field.value)
                              : std::format("{:.0f}", field.value);
}

// `run=3 bytes=3600 tokens=1000 ...`, one run on one line.
[[nodiscard]] inline std::string format_line(std::size_t run, const Sample& sample) {
    std::string line = std::format("run={}", run);
    for (const Field& field : sample) {
        line += std::format(" {}={}", field.key, format_value(field));
    }
    return line;
}

// For each key of the first run: `summary key=lex_ms median=0.021 min=0.019 max=0.030
// spread_pct=52.4`. A key that a later run lacks has a shorter series. Counts are the same in every
// run, so their median, least and most agree.
[[nodiscard]] inline std::vector<std::string> format_summary(std::span<const Sample> samples) {
    std::vector<std::string> lines;
    if (samples.empty()) {
        return lines;
    }
    for (const Field& field : samples.front()) {
        std::vector<double> series;
        for (const Sample& sample : samples) {
            if (const std::optional<double> value = field_of(sample, field.key)) {
                series.push_back(*value);
            }
        }
        const Spread spread = spread_of(std::move(series));
        const Field median{.key = field.key, .value = spread.median};
        const Field least{.key = field.key, .value = spread.min};
        const Field most{.key = field.key, .value = spread.max};
        lines.push_back(std::format("summary key={} median={} min={} max={} spread_pct={:.1f}",
                                    field.key, format_value(median), format_value(least),
                                    format_value(most), spread_percent(spread)));
    }
    return lines;
}

// What the counting allocator saw between two readings, under a prefix: the allocations, the
// bytes asked for, the bytes still live (the result's), and the highest live bytes in between
// above those that were live at the start. Nothing when the build does not count. The peak is
// meant to be taken after reset_peak() and before the first reading.
inline void add_alloc_fields(Sample& sample, std::string_view prefix, const AllocStats& before,
                             const AllocStats& after) {
    if (!alloc_counting()) {
        return;
    }
    const auto count = [](std::int64_t value) { return static_cast<double>(value); };
    sample.push_back({.key = std::format("{}_allocs", prefix),
                      .value = static_cast<double>(after.allocations - before.allocations)});
    sample.push_back({.key = std::format("{}_alloc_bytes", prefix),
                      .value = static_cast<double>(after.total_bytes - before.total_bytes)});
    sample.push_back({.key = std::format("{}_live_bytes", prefix),
                      .value = count(after.live_bytes - before.live_bytes)});
    sample.push_back({.key = std::format("{}_peak_bytes", prefix),
                      .value = count(after.peak_live_bytes - before.live_bytes)});
}

// The lexer alone: time, tokens, lexical diagnostics and allocations. The tokens are freed at the
// end, after the clock stops.
[[nodiscard]] inline std::expected<void, std::string>
measure_lex(const nex::SourceMap& map, nex::FileId file, std::size_t max_errors, Sample& sample) {
    reset_peak();
    const AllocStats before = alloc_stats();
    const Clock::time_point start = Clock::now();
    const std::expected<nex::LexResult, nex::SourceError> lexed =
        nex::lex(map, file, nex::LexOptions{.max_diagnostics = max_errors});
    const Clock::time_point stop = Clock::now();
    const AllocStats after = alloc_stats();
    if (!lexed) {
        return std::unexpected{std::string{nex::to_string(lexed.error())}};
    }
    sample.push_back({.key = "tokens", .value = static_cast<double>(lexed->tokens.size())});
    sample.push_back(
        {.key = "lex_diagnostics", .value = static_cast<double>(lexed->diagnostics.size())});
    sample.push_back({.key = "lex_ms", .value = milliseconds_between(start, stop)});
    add_alloc_fields(sample, "lex", before, after);
    return {};
}

// The counts of a parse: the nodes the tree keeps and the nodes made, the recovery regions, the
// diagnostics and the steps of the parser.
inline void add_parse_counts(Sample& sample, const nex::ParseResult& result) {
    const auto count = [](std::uint64_t value) { return static_cast<double>(value); };
    sample.push_back({.key = "nodes", .value = count(result.tree.node_count())});
    sample.push_back({.key = "nodes_created", .value = count(result.parse_stats.nodes_created)});
    sample.push_back({.key = "regions", .value = count(result.parse_stats.error_regions)});
    sample.push_back({.key = "silent_regions", .value = count(result.parse_stats.silent_regions)});
    sample.push_back(
        {.key = "diagnostics", .value = static_cast<double>(result.diagnostics.size())});
    sample.push_back({.key = "cursor_steps", .value = count(result.parse_stats.cursor_steps)});
}

// The diagnostics in the form that the phase says: the text of the terminal for text, the JSON
// document for json.
[[nodiscard]] inline std::string
render_of(const nex::SourceMap& map, std::span<const nex::Diagnostic> diagnostics, Phase phase) {
    return phase == Phase::text ? nex::render_text(map, diagnostics)
                                : nex::render_json(map, diagnostics);
}

// The rendering of every diagnostic: time, the bytes of the output, and the allocations. The
// output is freed at the end, after the clock stops.
inline void measure_render(const nex::SourceMap& map, const nex::ParseResult& result, Phase phase,
                           Sample& sample) {
    reset_peak();
    const AllocStats before = alloc_stats();
    const Clock::time_point start = Clock::now();
    const std::string output = render_of(map, result.diagnostics, phase);
    const Clock::time_point stop = Clock::now();
    const AllocStats after = alloc_stats();
    sample.push_back({.key = "render_ms", .value = milliseconds_between(start, stop)});
    sample.push_back({.key = "render_bytes", .value = static_cast<double>(output.size())});
    add_alloc_fields(sample, "render", before, after);
}

// The whole parse, the rendering when the phase asks for it, then the destruction of the result in
// two steps: the diagnostics, then the rest (the tree). The live bytes that each step releases are
// the bytes that each held.
[[nodiscard]] inline std::expected<void, std::string> measure_parse(const nex::SourceMap& map,
                                                                    nex::FileId file, Phase phase,
                                                                    std::size_t max_errors,
                                                                    Sample& sample) {
    reset_peak();
    const AllocStats before = alloc_stats();
    const Clock::time_point start = Clock::now();
    std::expected<nex::ParseResult, nex::SourceError> parsed =
        nex::parse(map, file, max_errors, nex::DropBlocks::accepted);
    const Clock::time_point stop = Clock::now();
    const AllocStats after = alloc_stats();
    if (!parsed) {
        return std::unexpected{std::string{nex::to_string(parsed.error())}};
    }
    std::optional<nex::ParseResult> result{std::move(*parsed)};
    sample.push_back({.key = "parse_ms", .value = milliseconds_between(start, stop)});
    add_parse_counts(sample, *result);
    add_alloc_fields(sample, "parse", before, after);
    if (phase == Phase::text || phase == Phase::json) {
        measure_render(map, *result, phase, sample);
    }

    // The harness's own allocations (the fields above) are done: nothing allocates between the
    // readings below, so the bytes that each step frees are exact.
    const AllocStats alive = alloc_stats();
    const Clock::time_point free_start = Clock::now();
    {
        const std::vector<nex::Diagnostic> diagnostics = std::move(result->diagnostics);
    }
    const Clock::time_point free_middle = Clock::now();
    const AllocStats without_diagnostics = alloc_stats();
    result.reset();
    const Clock::time_point free_stop = Clock::now();
    const AllocStats without_tree = alloc_stats();
    sample.push_back({.key = "free_ms", .value = milliseconds_between(free_start, free_stop)});
    sample.push_back(
        {.key = "free_diagnostics_ms", .value = milliseconds_between(free_start, free_middle)});
    if (alloc_counting()) {
        const auto count = [](std::int64_t value) { return static_cast<double>(value); };
        sample.push_back({.key = "diagnostics_live_bytes",
                          .value = count(alive.live_bytes - without_diagnostics.live_bytes)});
        sample.push_back(
            {.key = "tree_live_bytes",
             .value = count(without_diagnostics.live_bytes - without_tree.live_bytes)});
    }
    return {};
}

// One run of the phase on the file. The first field is the size of the file.
[[nodiscard]] inline std::expected<Sample, std::string>
measure_run(const nex::SourceMap& map, nex::FileId file, Phase phase,
            std::size_t max_errors = nex::kDefaultMaxDiagnostics) {
    Sample sample;
    const std::expected<std::string_view, nex::SourceError> text = map.text(file);
    if (!text) {
        return std::unexpected{std::string{nex::to_string(text.error())}};
    }
    sample.push_back({.key = "bytes", .value = static_cast<double>(text->size())});
    if (phase == Phase::lex || phase == Phase::both || phase == Phase::text ||
        phase == Phase::json) {
        if (const auto lexed = measure_lex(map, file, max_errors, sample); !lexed) {
            return std::unexpected{lexed.error()};
        }
    }
    if (phase != Phase::none && phase != Phase::lex) {
        if (const auto parsed = measure_parse(map, file, phase, max_errors, sample); !parsed) {
            return std::unexpected{parsed.error()};
        }
    }
    return sample;
}

// The text of the input that the options name: a generated input or the bytes of a file. An error
// says why there is none.
[[nodiscard]] inline std::expected<std::string, std::string>
measure_text_of(const MeasureOptions& options) {
    if (!options.file.empty()) {
        std::optional<std::string> text = read_file_text(options.file);
        if (!text) {
            return std::unexpected{std::format("cannot read {}", options.file.string())};
        }
        return std::move(*text);
    }
    std::optional<std::string> text = make_measure_input(options.input, options.units);
    if (!text) {
        return std::unexpected{std::format("unknown input `{}`", options.input)};
    }
    return std::move(*text);
}

}  // namespace nex_test
