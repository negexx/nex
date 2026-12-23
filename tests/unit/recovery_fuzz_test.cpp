// The recovery of the parser on text that is not a program (slice 3, step 10c): a seeded fuzz test.
//
// 20,000 inputs (four parts of 5,000) from std::mt19937_64 generators with a fixed seed, reduced by
// remainder (a standard distribution is not specified to the bit, so the same seed gives the same
// inputs on every standard library). Six families, in the proportions of kPlan:
//   - random bytes: every byte value, NUL, bytes that are not UTF-8;
//   - weird bytes: line breaks of every kind (LF, CR LF, a lone CR), a byte order mark in the
//     middle of the text, NUL, truncated, overlong and surrogate UTF-8, mixed with words;
//   - token soups: tokens of every kind of the lexer (keywords, reserved words, punctuation, names,
//     literals, malformed tokens, comments) in random order, joined by spaces and line breaks;
//   - shuffled programs: the tokens of a generated valid program (program_generator.hpp), shuffled,
//     so that valid-shaped fragments come in the wrong order;
//   - shuffled corpus: the files of the conformance corpus (tests/conformance/pass and fail) cut
//     into pieces of a few tokens, shuffled;
//   - shuffled lines: whole lines of a generated program or a corpus file, shuffled, dropped and
//     copied, so that every line is valid-shaped and the line breaks are as in a program.
// A last step, for every family, sometimes turns the line breaks into CR LF and puts a byte order
// mark or a NUL in the text.
//
// For every input the properties of parse_properties.hpp hold, which are the properties of the
// mutants of generated_program_test.cpp (analyse): the parse is a pure function of the text (two
// parses give equal trees and diagnostics), it stays within the step and node bounds of the
// generated tests (kStepsPerToken and kNodesPerToken), validate_syntax, validate_diagnostics and
// validate_recovery report nothing, each error node covers a token that is not a line break, the
// diagnostics are ascending and in the text, no more syntax diagnostics than error regions, the
// lexer's recovery breaks are at most the line breaks, and the text and JSON renderings are well
// formed (the JSON against its schema). Nothing throws. The distribution is printed and asserted,
// so the test cannot pass on inputs that never reach the recovery.
//
// The negative tests give analyse a parser that breaks one property on a soup, as the step 9
// harness tests do, and require the report: the fuzz can fail.
#include "file_text.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "parse_properties.hpp"
#include "program_generator.hpp"
#include "repo_root.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"
#include "support/utf8.hpp"
#include "syntax_check.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <print>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex_test::analyse;
using nex_test::Analysis;
using nex_test::joined;
using nex_test::kNodesPerToken;
using nex_test::kStepsPerToken;
using nex_test::kWorkSlack;
using nex_test::Renderers;
using nex_test::reports;

using Rng = std::mt19937_64;

// "NEX-" and "FUZZ": the seed of every run, as the two words that a seed_seq is made of. A seed_seq
// is specified to the bit, as mt19937_64 is, so the same words give the same inputs everywhere.
constexpr std::uint32_t kSeedHigh = 0x4E45582D;
constexpr std::uint32_t kSeedLow = 0x46555A5A;

// The generator of a run. A variant other than 0 is another sequence, for the test that a seed
// matters.
[[nodiscard]] Rng make_rng(std::uint32_t variant) {
    std::seed_seq seed{kSeedHigh, kSeedLow, variant};
    return Rng{seed};
}

// 20,000 inputs, in four parts of 5,000 with a sequence of their own (the variant of make_rng), so
// that CTest runs the four tests side by side: the run is a quarter of the time on a machine with
// cores to spare, and the same inputs whatever the order.
constexpr std::size_t kInputsPerPart = 5000;
constexpr std::uint32_t kParts = 4;
// At most this many failing inputs are listed, each with its text.
constexpr std::size_t kMostReported = 5;
// How many generated programs the shuffles draw from, seeds 1 to this.
constexpr std::uint64_t kPrograms = 200;

// The most that the three kinds of soup hold, in tokens, in lines and in bytes.
constexpr std::size_t kMostSoupTokens = 60;
constexpr std::size_t kMostWindowTokens = 100;
constexpr std::size_t kMostLines = 30;
constexpr std::size_t kMostBytes = 120;

// The least that each part must reach, so that it is not vacuous: error nodes in at least 30% of
// its inputs and two regions or more in at least 250 (1,000 in the four parts; each part reaches
// about twice as many).
constexpr std::size_t kLeastWithErrorNodes = kInputsPerPart * 30 / 100;
constexpr std::size_t kLeastWithTwoRegions = 250;
// And in each family: a diagnostic in at least this percentage of its inputs, an error node in at
// least the second percentage for the families made of tokens.
constexpr std::size_t kLeastDiagnosticsPercent = 20;
constexpr std::size_t kLeastErrorNodesPercent = 50;
// The codes that some input of each part must give. NX0104 needs 257 levels, which no soup has, and
// a part gives NX0103 once or not at all, by what the corpus files are: it has its own input below.
constexpr std::array<std::uint16_t, 2> kCodesReached{101, 102};

// ----- The pieces of a soup -----

// A spelling of every kind of token that a source can have: the 27 keywords, the 12 reserved
// words, the contextual words, names, literals, every punctuation, and malformed tokens of each
// kind the lexer knows. Comments are separators, below.
constexpr std::array kPieces{
    "as",      "catch",  "comptime",  "const",    "else",     "enum",
    "false",   "fn",     "for",       "from",     "if",       "impl",
    "import",  "in",     "interface", "let",      "match",    "pub",
    "return",  "self",   "static",    "struct",   "throw",    "throws",
    "true",    "type",   "var",       "alignof",  "async",    "await",
    "dyn",     "init",   "meta",      "nameof",   "offsetof", "sizeof",
    "typeof",  "unsafe", "where",     "_",        "_x",       "a",
    "b",       "x",      "T",         "main",     "read",     "edit",
    "take",    "test",   "assert",    "u8",       "Option",   "0",
    "1",       "42",     "1_000",     "0xFF",     "0b101",    "2.5",
    "1e9",     R"("s")", R"("a\n")",  "(",        ")",        "[",
    "]",       "{",      "}",         ",",        ":",        ";",
    ".",       "..",     "->",        "=>",       "=",        "+=",
    "-=",      "*=",     "/=",        "%=",       "+",        "-",
    "*",       "/",      "%",         "==",       "!=",       "<",
    "<=",      ">",      ">=",        "!",        "&&",       "||",
    "?",       "@",      "|",         "^",        "$",        "#",
    "&",       "~",      "`",         "'a'",      "'",        R"("open)",
    R"("\q")", "1_",     "0x",        "0b102",    "10u8",     "1e",
    "/* open", "\xC3",   "\xFF",      "\xE2\x82", "\xC3\xA9", "\xF0\x9F\x98\x80",
    "\x01",    "fn",     "pub",       "struct",   "impl",     "import",
    "const",   "type",   "@",         "comptime", "enum",     "interface",
    "(",       "{",      "[",         ",",
};

// What goes between two pieces: blanks, line breaks of every kind, and comments. A lone CR is a
// malformed token, a CR LF is one line break.
constexpr std::array kSeparators{" ",          " ",         " ",    "\n",    "\n",
                                 "\n",         "\r\n",      "\n\n", "\t",    " // c\n",
                                 " /* c\n*/ ", " /* c */ ", "\r",   "\n    "};

// Pieces of bytes for the weird family: line breaks of every kind, a byte order mark, NUL, UTF-8
// that is truncated, overlong or a surrogate, and valid UTF-8, between words.
constexpr std::array kByteChunks{"\n",
                                 "\r\n",
                                 "\r",
                                 "\n\n",
                                 "\xEF\xBB\xBF",
                                 "\xC3",
                                 "\xE2\x82",
                                 "\xF0\x9F",
                                 "\xC0\x80",
                                 "\xED\xA0\x80",
                                 "\xF4\x90\x80\x80",
                                 "\x80",
                                 "\xBF",
                                 "\xFF",
                                 "\xC3\xA9",
                                 "\xE2\x82\xAC",
                                 "\xF0\x9F\x98\x80",
                                 " ",
                                 "  ",
                                 "\t",
                                 "/",
                                 "*",
                                 "/*",
                                 "*/",
                                 "//",
                                 "\"",
                                 "\\",
                                 "(",
                                 ")",
                                 "{",
                                 "}",
                                 "fn ",
                                 "let ",
                                 "x",
                                 "1"};

// A NUL cannot be written in a C string of the table above, so it is made here: a view of one byte.
constexpr std::string_view kNul{"\0", 1};
constexpr std::string_view kByteOrderMark{"\xEF\xBB\xBF"};

// A value below bound, by remainder: the reduction that every generator of this test uses.
[[nodiscard]] std::size_t below(Rng& rng, std::size_t bound) { return rng() % bound; }

[[nodiscard]] std::string_view pick_piece(Rng& rng) {
    return kPieces.at(below(rng, kPieces.size()));
}

[[nodiscard]] std::string_view pick_separator(Rng& rng) {
    return kSeparators.at(below(rng, kSeparators.size()));
}

// ----- The families -----

[[nodiscard]] std::string random_bytes(Rng& rng) {
    std::string text(below(rng, kMostBytes + 1), '\0');
    for (char& byte : text) {
        byte = static_cast<char>(below(rng, 256));
    }
    return text;
}

[[nodiscard]] std::string weird_bytes(Rng& rng) {
    std::string text;
    const std::size_t count = below(rng, (kMostBytes / 4) + 1);
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t choice = below(rng, kByteChunks.size() + 1);
        if (choice == kByteChunks.size()) {
            text += kNul;
        } else {
            text += kByteChunks.at(choice);
        }
    }
    return text;
}

[[nodiscard]] std::string token_soup(Rng& rng) {
    std::string text;
    const std::size_t count = below(rng, kMostSoupTokens + 1);
    for (std::size_t index = 0; index < count; ++index) {
        text += pick_piece(rng);
        text += pick_separator(rng);
    }
    return text;
}

// The text of each token of a source, but the line breaks and the end of the file, in order.
[[nodiscard]] std::vector<std::string> token_texts(std::string_view text) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{text});
    const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
    std::vector<std::string> words;
    for (const nex::Token& token : lexed.tokens) {
        if (token.kind != nex::TokenKind::nl && token.kind != nex::TokenKind::eof) {
            words.emplace_back(text.substr(token.begin, token.end - token.begin));
        }
    }
    return words;
}

template <typename Element> void fisher_yates(std::vector<Element>& elements, Rng& rng) {
    for (std::size_t index = elements.size(); index > 1; --index) {
        std::swap(elements.at(index - 1), elements.at(below(rng, index)));
    }
}

// At most `most` consecutive elements from a random place.
[[nodiscard]] std::vector<std::string> window_of(std::span<const std::string> all, std::size_t most,
                                                 Rng& rng) {
    if (all.size() <= most) {
        return {all.begin(), all.end()};
    }
    const std::size_t length = 1 + below(rng, most);
    const std::size_t first = below(rng, all.size() - length + 1);
    return {all.begin() + static_cast<std::ptrdiff_t>(first),
            all.begin() + static_cast<std::ptrdiff_t>(first + length)};
}

[[nodiscard]] std::string joined_words(std::span<const std::string> words, Rng& rng) {
    std::string text;
    for (const std::string& word : words) {
        text += word;
        text += pick_separator(rng);
    }
    return text;
}

// The tokens of a source, one by one, in random order.
[[nodiscard]] std::string shuffled_tokens(std::string_view source, Rng& rng) {
    std::vector<std::string> words = window_of(token_texts(source), kMostWindowTokens, rng);
    fisher_yates(words, rng);
    return joined_words(words, rng);
}

// The tokens of a source in runs of one to six, the runs in random order: valid-shaped pieces.
[[nodiscard]] std::string shuffled_runs(std::string_view source, Rng& rng) {
    const std::vector<std::string> words = window_of(token_texts(source), kMostWindowTokens, rng);
    std::vector<std::string> runs;
    for (std::size_t at = 0; at < words.size();) {
        const std::size_t length = std::min(1 + below(rng, 6), words.size() - at);
        std::string run;
        for (std::size_t index = at; index < at + length; ++index) {
            run += words.at(index) + std::string{pick_separator(rng)};
        }
        runs.push_back(std::move(run));
        at += length;
    }
    fisher_yates(runs, rng);
    std::string text;
    for (const std::string& run : runs) {
        text += run;
    }
    return text;
}

[[nodiscard]] std::vector<std::string> lines_of(std::string_view text) {
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = text.find('\n', at);
        const std::size_t stop = end == std::string::npos ? text.size() : end;
        lines.emplace_back(text.substr(at, stop - at));
        at = stop + 1;
    }
    return lines;
}

// Whole lines of a source, shuffled, each dropped or copied now and then.
[[nodiscard]] std::string shuffled_lines(std::string_view source, Rng& rng) {
    std::vector<std::string> lines = window_of(lines_of(source), kMostLines, rng);
    fisher_yates(lines, rng);
    std::string text;
    for (const std::string& line : lines) {
        const std::size_t dice = below(rng, 8);
        if (dice == 0) {
            continue;
        }
        text += line + "\n";
        text += dice == 1 ? line + "\n" : std::string{};
    }
    return text;
}

// ----- The sources of the shuffles -----

// The files of the conformance corpus, tests/conformance/pass and fail, sorted by path (the order
// of a directory is not specified). The fixtures of corpus_lint under tools/ are that tool's test
// data and not the corpus, so they are left out. The shuffled-corpus family, and the shuffled lines
// that draw from a corpus file, depend on these files: a new file or a changed one re-rolls those
// inputs (and the digest of the first inputs, below), so the digest is re-recorded on purpose then.
[[nodiscard]] const std::vector<std::string>& corpus_texts() {
    static const std::vector<std::string> texts = [] {
        std::vector<std::filesystem::path> paths;
        for (const std::string_view part : {"pass", "fail"}) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator{
                     nex_test::repo_root() / "tests" / "conformance" / part}) {
                if (entry.is_regular_file() && entry.path().extension() == ".nex") {
                    paths.push_back(entry.path());
                }
            }
        }
        std::ranges::sort(paths);
        std::vector<std::string> files;
        for (const std::filesystem::path& path : paths) {
            std::optional<std::string> text = nex_test::read_file_text(path);
            if (!text.has_value()) {
                // A file that cannot be read would silently change every input of the shuffled
                // corpus family, so the run stops here.
                throw std::runtime_error("cannot read the corpus file " + path.string());
            }
            files.push_back(std::move(*text));
        }
        return files;
    }();
    return texts;
}

// The generated valid programs of seeds 1 to kPrograms.
[[nodiscard]] const std::vector<std::string>& program_texts() {
    static const std::vector<std::string> texts = [] {
        nex_test::Coverage coverage;
        std::vector<std::string> programs;
        for (std::uint64_t seed = 1; seed <= kPrograms; ++seed) {
            programs.push_back(nex_test::generate_program(seed, coverage).text);
        }
        return programs;
    }();
    return texts;
}

[[nodiscard]] const std::string& any_program(Rng& rng) {
    return program_texts().at(below(rng, program_texts().size()));
}

[[nodiscard]] const std::string& any_corpus_file(Rng& rng) {
    return corpus_texts().at(below(rng, corpus_texts().size()));
}

// ----- The inputs -----

enum class Family : std::uint8_t {
    random_bytes,
    weird_bytes,
    token_soup,
    shuffled_programs,
    shuffled_corpus,
    shuffled_lines,
};

inline constexpr std::size_t kFamilyCount = 6;

constexpr std::array<std::string_view, kFamilyCount> kFamilyNames{
    "random bytes",      "weird bytes",     "token soups",
    "shuffled programs", "shuffled corpus", "shuffled lines",
};

// The family of each input by its index: twenty entries that repeat, so that each family is spread
// over the whole run (2,000 + 3,000 + 5,000 + 4,000 + 2,000 + 4,000 inputs).
constexpr std::array kPlan{
    Family::random_bytes,    Family::token_soup,        Family::shuffled_programs,
    Family::weird_bytes,     Family::shuffled_lines,    Family::token_soup,
    Family::shuffled_corpus, Family::shuffled_programs, Family::token_soup,
    Family::weird_bytes,     Family::shuffled_lines,    Family::shuffled_programs,
    Family::token_soup,      Family::shuffled_corpus,   Family::random_bytes,
    Family::shuffled_lines,  Family::shuffled_programs, Family::token_soup,
    Family::weird_bytes,     Family::shuffled_lines,
};

[[nodiscard]] std::string text_of_family(Family family, Rng& rng) {
    switch (family) {
        case Family::random_bytes:
            return random_bytes(rng);
        case Family::weird_bytes:
            return weird_bytes(rng);
        case Family::token_soup:
            return token_soup(rng);
        case Family::shuffled_programs:
            return shuffled_tokens(any_program(rng), rng);
        case Family::shuffled_corpus:
            return shuffled_runs(any_corpus_file(rng), rng);
        case Family::shuffled_lines:
            return shuffled_lines(below(rng, 2) == 0 ? any_program(rng) : any_corpus_file(rng),
                                  rng);
    }
    std::unreachable();
}

// The last step for every family: CR LF line breaks, a byte order mark or a NUL in the middle.
[[nodiscard]] std::string finished(std::string text, Rng& rng) {
    const std::size_t dice = below(rng, 20);
    if (dice < 2) {
        std::string crlf;
        for (const char character : text) {
            crlf += character == '\n' ? std::string{"\r\n"} : std::string(1, character);
        }
        return crlf;
    }
    if (dice == 2 || dice == 3) {
        const std::size_t at = below(rng, text.size() + 1);
        text.insert(at, dice == 2 ? kByteOrderMark : kNul);
    }
    return text;
}

struct Input {
    Family family;
    std::string text;
};

[[nodiscard]] Input input_at(std::size_t index, Rng& rng) {
    const Family family = kPlan.at(index % kPlan.size());
    return Input{.family = family, .text = finished(text_of_family(family, rng), rng)};
}

// ----- What the run saw -----

// One more than the most diagnostics counted by their own bucket.
constexpr std::size_t kDiagnosticBuckets = 4;
// The scan ratio is reported for texts of at least this many bytes: the constant slack of the bound
// would make a tiny text look expensive.
constexpr std::uint64_t kLeastBytesForScanRatio = 100;

class Ratio {
public:
    constexpr Ratio() = default;

    constexpr Ratio(std::uint64_t numerator, std::uint64_t denominator) noexcept
        : numerator_{numerator}, denominator_{denominator} {}

    // True when this ratio is below other's.
    [[nodiscard]] constexpr bool is_less_than(const Ratio& other) const noexcept {
        return numerator_ * other.denominator_ < other.numerator_ * denominator_;
    }

    [[nodiscard]] constexpr std::uint64_t numerator() const noexcept { return numerator_; }

    [[nodiscard]] constexpr std::uint64_t denominator() const noexcept { return denominator_; }

    [[nodiscard]] double value() const noexcept {
        return static_cast<double>(numerator_) / static_cast<double>(denominator_);
    }

private:
    std::uint64_t numerator_ = 0;
    std::uint64_t denominator_ = 1;
};

struct FamilySeen {
    std::size_t inputs = 0;
    std::size_t with_error_nodes = 0;
    std::size_t with_diagnostics = 0;
};

struct Seen {
    std::array<std::size_t, kDiagnosticBuckets> by_diagnostics{};
    std::size_t with_error_nodes = 0;
    std::size_t with_two_regions = 0;
    std::size_t with_recovery_breaks = 0;
    std::map<std::uint16_t, std::size_t> with_code;
    std::array<FamilySeen, kFamilyCount> by_family{};
    Ratio most_steps;
    Ratio most_nodes;
    Ratio most_scan;
    std::size_t failed = 0;
};

void note_codes(const Analysis& analysis, Seen& seen) {
    std::vector<std::uint16_t> codes = analysis.codes;
    std::ranges::sort(codes);
    const auto [first, last] = std::ranges::unique(codes);
    codes.erase(first, last);
    for (const std::uint16_t code : codes) {
        ++seen.with_code[code];
    }
}

void note(const Input& input, const Analysis& analysis, Seen& seen) {
    ++seen.by_diagnostics.at(std::min(analysis.codes.size(), kDiagnosticBuckets - 1));
    FamilySeen& family = seen.by_family.at(std::to_underlying(input.family));
    ++family.inputs;
    if (analysis.error_nodes > 0) {
        ++seen.with_error_nodes;
        ++family.with_error_nodes;
    }
    family.with_diagnostics += analysis.codes.empty() ? 0U : 1U;
    seen.with_two_regions += analysis.regions >= 2 ? 1U : 0U;
    seen.with_recovery_breaks += analysis.recovery_breaks > 0 ? 1U : 0U;
    note_codes(analysis, seen);
    const Ratio steps{analysis.steps, analysis.tokens};
    const Ratio nodes{analysis.nodes, analysis.tokens};
    if (seen.most_steps.is_less_than(steps)) {
        seen.most_steps = steps;
    }
    if (seen.most_nodes.is_less_than(nodes)) {
        seen.most_nodes = nodes;
    }
    const Ratio scan{analysis.scan_steps, analysis.bytes};
    if (analysis.bytes >= kLeastBytesForScanRatio && seen.most_scan.is_less_than(scan)) {
        seen.most_scan = scan;
    }
}

// The bytes of a text as one printable line: printable ASCII as it is, every other byte as \xNN.
[[nodiscard]] std::string escaped(std::string_view text) {
    std::string shown;
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        if (character == '\n') {
            shown += "\\n";
        } else if (byte >= 0x20U && byte < 0x7FU && character != '\\') {
            shown += character;
        } else {
            shown += std::format("\\x{:02x}", byte);
        }
    }
    return shown;
}

void report_failure(std::size_t index, const Input& input, const Analysis& analysis, Seen& seen) {
    if (++seen.failed <= kMostReported) {
        ADD_FAILURE() << std::format("input {} ({}, seed NEX-FUZZ): {}\ntext: {}", index,
                                     kFamilyNames.at(std::to_underlying(input.family)),
                                     joined(analysis.problems), escaped(input.text));
    }
}

void print_seen(std::uint32_t part, const Seen& seen) {
    std::println("recovery fuzz, part {} of {}: {} inputs, seed NEX-FUZZ", part + 1, kParts,
                 kInputsPerPart);
    std::println("  diagnostics per input: 0: {}, 1: {}, 2: {}, 3 or more: {}",
                 seen.by_diagnostics.at(0), seen.by_diagnostics.at(1), seen.by_diagnostics.at(2),
                 seen.by_diagnostics.at(3));
    std::println("  inputs with error nodes: {} ({:.1f}%), with 2 or more regions: {}, with "
                 "recovery breaks of the lexer: {}",
                 seen.with_error_nodes,
                 100.0 * static_cast<double>(seen.with_error_nodes) /
                     static_cast<double>(kInputsPerPart),
                 seen.with_two_regions, seen.with_recovery_breaks);
    for (const auto& [code, count] : seen.with_code) {
        std::println("  inputs with NX{:04}: {}", code, count);
    }
    for (std::size_t family = 0; family < kFamilyCount; ++family) {
        const FamilySeen& one = seen.by_family.at(family);
        std::println("  {:<18} inputs {:>5}, with error nodes {:>5}, with diagnostics {:>5}",
                     kFamilyNames.at(family), one.inputs, one.with_error_nodes,
                     one.with_diagnostics);
    }
    std::println("  most cursor steps for a token: {:.2f} (bound {}), most nodes created for a "
                 "token: {:.2f} (bound {})",
                 seen.most_steps.value(), kStepsPerToken, seen.most_nodes.value(), kNodesPerToken);
    std::println("  most lexer scan steps for a byte (texts of {} bytes or more): {:.2f} (bound {} "
                 "a byte, {} inside malformed tokens)",
                 kLeastBytesForScanRatio, seen.most_scan.value(), nex_test::kScanStepsPerByte,
                 nex_test::kScanStepsPerMalformedByte);
}

// ----- The fuzz -----

void run_fuzz(std::uint32_t part, Seen& seen) {
    Rng rng = make_rng(part);
    for (std::size_t index = 0; index < kInputsPerPart; ++index) {
        const Input input = input_at(index, rng);
        const Analysis analysis = analyse(input.text, nex_test::ScanBound::any_bytes);
        note(input, analysis, seen);
        if (!analysis.problems.empty()) {
            report_failure(index, input, analysis, seen);
        }
    }
}

// A part reaches the recovery: error nodes in at least 30% of the inputs, two regions or more in
// at least 250, every count of diagnostics, every family, and the codes that a soup can give.
void expect_the_counts_reach_the_recovery(const Seen& seen) {
    const std::size_t total =
        std::ranges::fold_left(seen.by_diagnostics, std::size_t{0}, std::plus<>{});
    EXPECT_EQ(total, kInputsPerPart);
    EXPECT_GE(seen.with_error_nodes, kLeastWithErrorNodes);
    EXPECT_GE(seen.with_two_regions, kLeastWithTwoRegions);
    EXPECT_GT(seen.with_recovery_breaks, 0U);
    EXPECT_TRUE(
        std::ranges::all_of(seen.by_diagnostics, [](std::size_t bucket) { return bucket > 0; }));
}

// The families whose text is made of tokens or of the lines of programs: most of their inputs have
// error nodes. The two families of bytes need not.
[[nodiscard]] constexpr bool is_made_of_tokens(std::size_t family) noexcept {
    return family != std::to_underlying(Family::random_bytes) &&
           family != std::to_underlying(Family::weird_bytes);
}

// Every family reaches a diagnostic in at least 20% of its inputs, and each family made of tokens
// an error node in at least half.
void expect_every_family_reaches_the_recovery(const Seen& seen) {
    for (std::size_t family = 0; family < kFamilyCount; ++family) {
        const FamilySeen& one = seen.by_family.at(family);
        EXPECT_GE(one.with_diagnostics * 100, one.inputs * kLeastDiagnosticsPercent)
            << kFamilyNames.at(family);
        if (is_made_of_tokens(family)) {
            EXPECT_GE(one.with_error_nodes * 100, one.inputs * kLeastErrorNodesPercent)
                << kFamilyNames.at(family);
        }
    }
}

void expect_every_family_and_code_is_reached(const Seen& seen) {
    for (const std::uint16_t code : kCodesReached) {
        const auto found = seen.with_code.find(code);
        EXPECT_TRUE(found != seen.with_code.end() && found->second > 0) << code;
    }
    expect_every_family_reaches_the_recovery(seen);
}

void expect_the_run_is_not_vacuous(const Seen& seen) {
    expect_the_counts_reach_the_recovery(seen);
    expect_every_family_and_code_is_reached(seen);
}

// The work stays inside the bounds of the generated tests (analyse checks each input; these are the
// largest of the part).
void expect_the_work_is_bounded(const Seen& seen) {
    EXPECT_LE(seen.most_steps.numerator(),
              (kStepsPerToken * seen.most_steps.denominator()) + kWorkSlack);
    EXPECT_LE(seen.most_nodes.numerator(),
              (kNodesPerToken * seen.most_nodes.denominator()) + kWorkSlack);
}

// Runs the part into what it saw. Nothing may throw.
void run_part(std::uint32_t part, Seen& seen) { EXPECT_NO_THROW(run_fuzz(part, seen)); }

void expect_part_keeps_every_property(std::uint32_t part) {
    ASSERT_FALSE(corpus_texts().empty());
    ASSERT_EQ(program_texts().size(), kPrograms);
    Seen seen;
    run_part(part, seen);
    print_seen(part, seen);
    EXPECT_EQ(seen.failed, 0U);
    expect_the_run_is_not_vacuous(seen);
    expect_the_work_is_bounded(seen);
}

TEST(RecoveryFuzz, TheFirstFiveThousandInputsKeepEveryPropertyOfTheParser) {
    expect_part_keeps_every_property(0);
}

TEST(RecoveryFuzz, TheSecondFiveThousandInputsKeepEveryPropertyOfTheParser) {
    expect_part_keeps_every_property(1);
}

TEST(RecoveryFuzz, TheThirdFiveThousandInputsKeepEveryPropertyOfTheParser) {
    expect_part_keeps_every_property(2);
}

TEST(RecoveryFuzz, TheFourthFiveThousandInputsKeepEveryPropertyOfTheParser) {
    expect_part_keeps_every_property(3);
}

TEST(RecoveryFuzz, AStatementThatIsNotACallIsRecoveredFrom) {
    const Analysis analysis = analyse("fn f() {\n    1 + 2\n}\n", nex_test::ScanBound::any_bytes);
    EXPECT_TRUE(analysis.problems.empty());
    EXPECT_TRUE(std::ranges::contains(analysis.codes, std::uint16_t{103}));
}

// ----- The inputs themselves -----

TEST(RecoveryFuzzInputs, TheSameSeedGivesTheSameInputs) {
    ASSERT_FALSE(corpus_texts().empty());
    Rng first = make_rng(0);
    Rng second = make_rng(0);
    for (std::size_t index = 0; index < 500; ++index) {
        const Input one = input_at(index, first);
        const Input other = input_at(index, second);
        EXPECT_EQ(one.text, other.text);
    }
    Rng elsewhere = make_rng(1);
    Rng again = make_rng(0);
    std::size_t different = 0;
    for (std::size_t index = 0; index < 200; ++index) {
        different += input_at(index, elsewhere).text == input_at(index, again).text ? 0U : 1U;
    }
    EXPECT_GT(different, 150U);
}

// The first twenty inputs of part 0, hashed, with the same chain of FNV-1a as the pin of the
// generator in generated_program_test.cpp. The inputs use only std::mt19937_64, std::seed_seq and
// remainders, so the same number is expected from every compiler and standard library; a difference
// between the presets is a portability bug of the fuzz, and an edit of the families, the pieces or
// the plan, of the generated programs (they are the source of the shuffles) or of the files of the
// conformance corpus changes it on purpose.
TEST(RecoveryFuzzInputs, TheFirstTwentyInputsOfPartZeroHaveTheRecordedDigest) {
    ASSERT_FALSE(corpus_texts().empty());
    Rng rng = make_rng(0);
    std::uint64_t hash = nex_test::kFnvOffsetBasis;
    for (std::size_t index = 0; index < 20; ++index) {
        hash = nex_test::fnv1a_of(input_at(index, rng).text, hash);
    }
    EXPECT_EQ(hash, 0x77ab932e27121938ULL) << std::format("{:#x}", hash);
}

// The pieces cover every kind of token of the lexer (the line break and the end of the file are
// made by the lexer, not spelled), and the plan holds every family.
TEST(RecoveryFuzzInputs, ThePiecesHoldEveryKindOfTokenAndThePlanEveryFamily) {
    std::map<nex::TokenKind, std::size_t> kinds;
    for (const std::string_view piece : kPieces) {
        const nex_test::Fixture fixture = nex_test::make_fixture(std::string{piece});
        ++kinds[nex::lex(fixture.map, fixture.id).value().tokens.front().kind];
    }
    for (int value = 0; value <= std::to_underlying(nex::TokenKind::eof); ++value) {
        const auto kind = static_cast<nex::TokenKind>(value);
        if (kind != nex::TokenKind::nl && kind != nex::TokenKind::eof) {
            EXPECT_GT(kinds[kind], 0U) << "no piece of token kind " << value;
        }
    }
    std::array<std::size_t, kFamilyCount> planned{};
    for (const Family family : kPlan) {
        ++planned.at(std::to_underlying(family));
    }
    EXPECT_EQ(kPlan.size(), 20U);
    for (const std::size_t count : planned) {
        EXPECT_GT(count, 0U);
    }
}

// The inputs hold what the family says: bytes that are not UTF-8, NUL, a byte order mark in the
// middle, all three kinds of line break.
struct BytesSeen {
    bool not_utf8 = false;
    bool nul = false;
    bool bom_inside = false;
    bool crlf = false;
    bool lone_cr = false;
    bool lf = false;
};

// Whether a CR has no LF after it.
[[nodiscard]] bool has_lone_cr(std::string_view text) {
    for (std::size_t at = text.find('\r'); at != std::string_view::npos;
         at = text.find('\r', at + 1)) {
        if (!text.substr(at + 1).starts_with('\n')) {
            return true;
        }
    }
    return false;
}

void note_bytes(std::string_view text, BytesSeen& seen) {
    seen.not_utf8 = seen.not_utf8 || nex::first_invalid_utf8(text).has_value();
    seen.nul = seen.nul || text.contains(kNul);
    seen.bom_inside = seen.bom_inside || text.find(kByteOrderMark, 1) != std::string::npos;
    seen.crlf = seen.crlf || text.contains("\r\n");
    seen.lone_cr = seen.lone_cr || has_lone_cr(text);
    seen.lf = seen.lf || text.contains('\n');
}

TEST(RecoveryFuzzInputs, TheInputsHoldTheBytesTheFamiliesPromise) {
    ASSERT_FALSE(corpus_texts().empty());
    BytesSeen seen;
    for (std::uint32_t part = 0; part < kParts; ++part) {
        Rng rng = make_rng(part);
        for (std::size_t index = 0; index < kInputsPerPart; ++index) {
            note_bytes(input_at(index, rng).text, seen);
        }
    }
    const std::array<std::pair<std::string_view, bool>, 6> promised{{
        {"bytes that are not UTF-8", seen.not_utf8},
        {"a NUL", seen.nul},
        {"a byte order mark in the middle", seen.bom_inside},
        {"a CR LF", seen.crlf},
        {"a lone CR", seen.lone_cr},
        {"an LF", seen.lf},
    }};
    for (const auto& [what, found] : promised) {
        EXPECT_TRUE(found) << "no input has " << what;
    }
}

// ----- The fuzz can fail -----

constexpr std::string_view kSoup = "fn f( struct\nlet = 1 }\nimport a.*\n{ ) fn g() { let = 2 }\n";

using ParseResultOrError = std::expected<nex::ParseResult, nex::SourceError>;

TEST(RecoveryFuzzHarness, ASoupIsNotReportedAndHasErrorNodes) {
    const Analysis analysis = analyse(std::string{kSoup});
    EXPECT_TRUE(analysis.problems.empty()) << joined(analysis.problems);
    EXPECT_GE(analysis.error_nodes, 2U);
    EXPECT_GE(analysis.regions, 2U);
}

TEST(RecoveryFuzzHarness, ADifferentSecondParseOfASoupIsReported) {
    int calls = 0;
    const auto stub = [&calls](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id, nex::kNoDiagnosticLimit).value();
        if (calls++ > 0) {
            result.diagnostics.pop_back();
        }
        return result;
    };
    EXPECT_TRUE(reports(analyse(std::string{kSoup}, stub), "different diagnostics"));
}

TEST(RecoveryFuzzHarness, ARunawayParseOfASoupIsReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id, nex::kNoDiagnosticLimit).value();
        result.parse_stats.cursor_steps *= 100;
        result.parse_stats.nodes_created *= 100;
        return result;
    };
    const Analysis analysis = analyse(std::string{kSoup}, stub);
    EXPECT_TRUE(reports(analysis, "cursor steps"));
    EXPECT_TRUE(reports(analysis, "nodes created"));
}

// A tree with an error node that covers a line break only, and nothing else: the node of a region
// that took no token. The text has two functions on two lines, so the first line break is a real
// `nl` token (a line break inside brackets makes none); the node is placed exactly over it.
constexpr std::string_view kTwoFunctions = "fn f() { }\nfn g() { }\n";
constexpr std::uint32_t kFirstLineBreak = 10;

TEST(RecoveryFuzzHarness, AnErrorNodeThatCoversOnlyALineBreakIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kTwoFunctions});
    const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
    const auto line_break = std::ranges::find_if(lexed.tokens, [](const nex::Token& token) {
        return token.kind == nex::TokenKind::nl && token.begin == kFirstLineBreak;
    });
    ASSERT_NE(line_break, lexed.tokens.end());
    EXPECT_EQ(line_break->end, kFirstLineBreak + 1);

    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id, nex::kNoDiagnosticLimit).value();
        nex::SyntaxTree tree{id};
        tree.add_item(
            tree.add(nex::DeclNode{.span = nex_test::range_in(kFirstLineBreak, kFirstLineBreak + 1),
                                   .data = nex::ErrorDecl{}}));
        result.tree = std::move(tree);
        result.parse_stats.error_regions = 1;
        result.parse_stats.tokens_skipped = 1;
        return result;
    };
    EXPECT_FALSE(reports(analyse(std::string{kTwoFunctions}), "covers no token but line breaks"));
    EXPECT_TRUE(
        reports(analyse(std::string{kTwoFunctions}, stub), "covers no token but line breaks"));
}

TEST(RecoveryFuzzHarness, ErrorNodesThatTheCountersDoNotKnowAreReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id, nex::kNoDiagnosticLimit).value();
        result.parse_stats.error_regions = 0;
        result.parse_stats.silent_regions = 0;
        return result;
    };
    const Analysis analysis = analyse(std::string{kSoup}, stub);
    EXPECT_TRUE(reports(analysis, "recovery: "));
    EXPECT_TRUE(reports(analysis, "syntax diagnostics for 0 error regions"));
}

TEST(RecoveryFuzzHarness, MoreRecoveryBreaksThanLineBreaksAreReported) {
    // The lexer's counters are read from the lexer itself, which no stub of the parse can change,
    // so the check is called on a text with one line break and two recovery breaks.
    Analysis analysis;
    nex_test::check_recovery_breaks("a\nb", nex::LexStats{.recovery_breaks = 1}, analysis);
    EXPECT_TRUE(analysis.problems.empty());
    nex_test::check_recovery_breaks("a\nb", nex::LexStats{.recovery_breaks = 2}, analysis);
    EXPECT_TRUE(reports(analysis, "2 recovery breaks for 1 line breaks"));
    // A CR LF is one line break (its LF); a CR that no LF follows is a malformed token.
    EXPECT_EQ(nex_test::line_breaks_of("a\r\nb\rc\nd\r"), 2U);
    EXPECT_EQ(nex_test::line_breaks_of("\r\r"), 0U);
}

TEST(RecoveryFuzzHarness, DiagnosticsOutOfOrderOrOutsideTheTextAreReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id, nex::kNoDiagnosticLimit).value();
        std::ranges::reverse(result.diagnostics);
        result.diagnostics.push_back(
            nex::Diagnostic{.code = nex::codes::kMalformedToken,
                            .severity = nex::Severity::error,
                            .message = "planted",
                            .primary = nex::Span{.file = id, .begin = 5, .end = 99999},
                            .related = {},
                            .help = std::nullopt});
        return result;
    };
    const Analysis analysis = analyse(std::string{kSoup}, stub);
    EXPECT_TRUE(reports(analysis, "ascending"));
    EXPECT_TRUE(reports(analysis, "diagnostic: "));
}

constexpr nex_test::Render kBrokenJson = [](const nex::SourceMap& /*map*/,
                                            std::span<const nex::Diagnostic> /*diagnostics*/) {
    return std::string{"{\"diagnostics\": [}\n"};
};
constexpr nex_test::Render kUnterminatedText = [](const nex::SourceMap& map,
                                                  std::span<const nex::Diagnostic> diagnostics) {
    std::string text = nex::render_text(map, diagnostics);
    text.pop_back();
    return text;
};
constexpr nex_test::Render kTextWithAControl = [](const nex::SourceMap& map,
                                                  std::span<const nex::Diagnostic> diagnostics) {
    return nex::render_text(map, diagnostics) + std::string{"\x01\n"};
};
constexpr nex_test::Render kJsonWithoutDiagnostics =
    [](const nex::SourceMap& /*map*/, std::span<const nex::Diagnostic> /*diagnostics*/) {
        return std::string{"{\"schema_version\": 1, \"diagnostics\": []}\n"};
    };

TEST(RecoveryFuzzHarness, ARenderingThatIsNotWellFormedIsReported) {
    const auto real = [](const nex::SourceMap& map, nex::FileId id) {
        return nex::parse(map, id, nex::kNoDiagnosticLimit);
    };
    const std::string soup{kSoup};
    const auto broken = [&](Renderers renderers) {
        return reports(analyse(soup, real, renderers), "not well formed");
    };
    EXPECT_FALSE(broken(Renderers{}));
    EXPECT_TRUE(broken(Renderers{.text = &nex::render_text, .json = kBrokenJson}));
    EXPECT_TRUE(broken(Renderers{.text = &nex::render_text, .json = kJsonWithoutDiagnostics}));
    EXPECT_TRUE(broken(Renderers{.text = kUnterminatedText, .json = &nex::render_json}));
    EXPECT_TRUE(broken(Renderers{.text = kTextWithAControl, .json = &nex::render_json}));
}

// The diagnostics of the soup, and the document that the renderer writes for them.
struct SoupDocument {
    std::vector<nex::Diagnostic> diagnostics;
    std::string json;
};

[[nodiscard]] SoupDocument soup_document() {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kSoup});
    SoupDocument made;
    made.diagnostics =
        nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit).value().diagnostics;
    made.json = nex::render_json(fixture.map, made.diagnostics);
    return made;
}

// Whether the soup's JSON document, with every entry of its diagnostics replaced by `entry`, is
// well formed (the schema is not sampled: only the structure is looked at).
[[nodiscard]] bool is_well_formed_with_every_entry(const SoupDocument& made,
                                                   const nlohmann::json& entry) {
    nlohmann::json document = nlohmann::json::parse(made.json);
    for (nlohmann::json& one : document["diagnostics"]) {
        one = entry;
    }
    return nex_test::json_is_well_formed(document.dump() + "\n", made.diagnostics, UINT64_MAX);
}

// The entries of a document that are not what the renderer writes: each must be reported, and none
// may throw. The entries that this returns are the ones that were not (as text, for the message).
[[nodiscard]] std::vector<std::string> malformed_entries_not_reported(const SoupDocument& made) {
    const std::array<nlohmann::json, 4> entries{nlohmann::json(7), nlohmann::json::object(),
                                                nlohmann::json{{"code", 101}},
                                                nlohmann::json{{"code", "NX9999"}}};
    std::vector<std::string> failures;
    for (const nlohmann::json& entry : entries) {
        try {
            if (is_well_formed_with_every_entry(made, entry)) {
                failures.push_back("accepted: " + entry.dump());
            }
        } catch (const std::exception& thrown) {
            failures.push_back("threw " + std::string{thrown.what()} + ": " + entry.dump());
        }
    }
    return failures;
}

// A malformed entry of the JSON document is a problem that is reported, not an exception that
// loses the input.
TEST(RecoveryFuzzHarness, AMalformedEntryOfTheJsonDocumentIsReportedAndNothingThrows) {
    const SoupDocument made = soup_document();
    ASSERT_GE(made.diagnostics.size(), 2U);
    EXPECT_TRUE(nex_test::json_is_well_formed(made.json, made.diagnostics, UINT64_MAX));
    EXPECT_TRUE(malformed_entries_not_reported(made).empty())
        << joined(malformed_entries_not_reported(made));
}

// A document of the right structure that breaks the schema (the version is 2): the schema check is
// the one that reports it, when the sample selects the document. Sample 1 selects every document;
// a sample as large as can be selects none.
TEST(RecoveryFuzzHarness, ADocumentThatBreaksTheSchemaIsReportedWhenTheSampleSelectsIt) {
    constexpr std::string_view kWrongVersion = "{\"schema_version\": 2, \"diagnostics\": []}\n";
    constexpr std::string_view kRightVersion = "{\"schema_version\": 1, \"diagnostics\": []}\n";
    EXPECT_TRUE(nex_test::json_is_well_formed(kRightVersion, {}, 1));
    EXPECT_FALSE(nex_test::json_is_well_formed(kWrongVersion, {}, 1));
    EXPECT_TRUE(nex_test::json_is_well_formed(kWrongVersion, {}, UINT64_MAX));
    const SoupDocument made = soup_document();
    EXPECT_TRUE(nex_test::json_is_well_formed(made.json, made.diagnostics, 1));
}

}  // namespace
