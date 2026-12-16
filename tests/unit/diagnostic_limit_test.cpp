// The bounded diagnostics of lex and parse (slice 3, step 14c): with a limit, the list is the first
// diagnostics of the unlimited one in ascending order of offset, then one NX0105 note that says how
// many were left out and points at the first of them. The limit changes nothing else: the tokens,
// the tree and the counts are those of the unlimited run.
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax_codes.hpp"
#include "generated_inputs.hpp"
#include "parse_fixture.hpp"
#include "program_generator.hpp"
#include "program_mutator.hpp"
#include "source_fixture.hpp"
#include "storage_workloads.hpp"
#include "support/diagnostic.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

[[nodiscard]] std::uint32_t begin_of(const nex::Diagnostic& diagnostic) {
    return std::get<nex::Span>(diagnostic.primary).begin;
}

// Everything that a diagnostic holds, on one line.
[[nodiscard]] std::string line_of(const nex::Diagnostic& diagnostic) {
    const nex::Span span = std::get<nex::Span>(diagnostic.primary);
    return std::format("{} {} {}:{} {}..{} related={} help={} `{}`", diagnostic.code.text(),
                       nex::to_string(diagnostic.severity), span.file.index, span.file.revision,
                       span.begin, span.end, diagnostic.related.size(), diagnostic.help.has_value(),
                       diagnostic.message);
}

[[nodiscard]] std::vector<std::string> lines_of(std::span<const nex::Diagnostic> diagnostics) {
    std::vector<std::string> lines;
    lines.reserve(diagnostics.size());
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        lines.push_back(line_of(diagnostic));
    }
    return lines;
}

// What a run with the limit must give, from the unlimited list of the same text: the list itself
// when it is within the limit, and else its first `limit` in ascending order of begin offset (equal
// offsets in the order of the list) and the note at the first one left out.
[[nodiscard]] std::vector<std::string> capped(std::vector<nex::Diagnostic> all, std::size_t limit) {
    if (limit == nex::kNoDiagnosticLimit || all.size() <= limit) {
        return lines_of(all);
    }
    std::ranges::stable_sort(all, {}, begin_of);
    const std::size_t left_out = all.size() - limit;
    const nex::Diagnostic note{
        .code = nex::kErrorsNotReported,
        .severity = nex::Severity::note,
        .message = left_out == 1 ? std::string{"1 further error was not reported"}
                                 : std::format("{} further errors were not reported", left_out),
        .primary = all[limit].primary,
        .related = {},
        .help = std::nullopt};
    all.erase(all.begin() + static_cast<std::ptrdiff_t>(limit), all.end());
    all.push_back(note);
    return lines_of(all);
}

// The limits to try on a list of `size` diagnostics: the small ones, the default, and the ones
// around the size.
[[nodiscard]] std::vector<std::size_t> limits_for(std::size_t size) {
    std::vector<std::size_t> limits{1, 2, 10, nex::kDefaultMaxDiagnostics, size + 1};
    if (size > 0) {
        limits.push_back(size);
    }
    if (size > 1) {
        limits.push_back(size - 1);
    }
    return limits;
}

[[nodiscard]] auto counts_of(const nex::LexStats& stats) {
    return std::tuple{stats.bytes_examined, stats.bracket_operations, stats.recovery_breaks};
}

[[nodiscard]] auto counts_of(const nex::ParseStats& stats) {
    return std::tuple{stats.cursor_steps, stats.nodes_created, stats.tokens_skipped,
                      stats.error_regions, stats.silent_regions};
}

// The lexer at one limit against the unlimited lexer: the same tokens and counts, and the capped
// diagnostics.
void expect_lex_capped(const nex_test::Fixture& fixture, const nex::LexResult& all,
                       std::size_t limit) {
    const nex::LexResult some =
        nex::lex(fixture.map, fixture.id, nex::LexOptions{.max_diagnostics = limit}).value();
    EXPECT_EQ(some.tokens, all.tokens) << "limit " << limit;
    EXPECT_EQ(counts_of(some.stats), counts_of(all.stats)) << "limit " << limit;
    EXPECT_EQ(lines_of(some.diagnostics), capped(all.diagnostics, limit)) << "limit " << limit;
}

// The parser at one limit against the unlimited parser: the same tree and counts, and the capped
// diagnostics.
void expect_parse_capped(const nex_test::Fixture& fixture, const nex::ParseResult& all,
                         std::size_t limit) {
    const nex::ParseResult some = nex::parse(fixture.map, fixture.id, limit).value();
    nex_test::expect_valid_tree(fixture.map, fixture.id, some);
    EXPECT_EQ(nex_test::digest(some.tree), nex_test::digest(all.tree)) << "limit " << limit;
    if (all.tree.node_count() <= nex_test::kFullDumpNodeLimit) {
        const std::string_view source = fixture.map.text(fixture.id).value();
        EXPECT_EQ(nex_test::dump(some.tree, source), nex_test::dump(all.tree, source))
            << "limit " << limit;
    }
    EXPECT_EQ(counts_of(some.lex_stats), counts_of(all.lex_stats)) << "limit " << limit;
    EXPECT_EQ(counts_of(some.parse_stats), counts_of(all.parse_stats)) << "limit " << limit;
    EXPECT_EQ(lines_of(some.diagnostics), capped(all.diagnostics, limit)) << "limit " << limit;
}

// lex and parse of the text at every limit of limits_for, against the unlimited run.
void expect_capped_at_every_limit(std::string_view text) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{text});
    const nex::LexResult lexed =
        nex::lex(fixture.map, fixture.id,
                 nex::LexOptions{.max_diagnostics = nex::kNoDiagnosticLimit})
            .value();
    const nex::ParseResult parsed =
        nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit).value();
    nex_test::expect_valid_tree(fixture.map, fixture.id, parsed);
    for (const std::size_t limit : limits_for(lexed.diagnostics.size())) {
        expect_lex_capped(fixture, lexed, limit);
    }
    for (const std::size_t limit : limits_for(parsed.diagnostics.size())) {
        expect_parse_capped(fixture, parsed, limit);
    }
}

// lex and parse of the text at a few small limits, for the inputs of which there are many.
void expect_capped_at_small_limits(std::string_view text) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{text});
    const nex::LexResult lexed =
        nex::lex(fixture.map, fixture.id,
                 nex::LexOptions{.max_diagnostics = nex::kNoDiagnosticLimit})
            .value();
    const nex::ParseResult parsed =
        nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit).value();
    nex_test::expect_valid_tree(fixture.map, fixture.id, parsed);
    for (const std::size_t limit : {std::size_t{1}, std::size_t{3}}) {
        expect_lex_capped(fixture, lexed, limit);
        expect_parse_capped(fixture, parsed, limit);
    }
}

[[nodiscard]] std::string repeated(std::string_view line, std::size_t count) {
    return nex_test::repeat_each(count, [line](std::size_t) { return std::string{line}; });
}

// An expression statement that is no call, with errors in a block inside it: its NX0103 is found
// after them and points before them.
constexpr std::string_view kLateStatement{
    "    1 + (a catch {\n        let\n        1 + (b catch {\n            let\n        })\n"
    "        let\n    })\n"};

[[nodiscard]] std::string late_statements(std::size_t count) {
    return "fn f() {\n" + repeated(kLateStatement, count) + "}\n";
}

// Texts with lexical errors only, syntax errors only and both, with the two orders that a single
// pass does not give: an unterminated string or comment is found after the ill-formed byte inside
// it, and an expression statement after the errors inside it.
[[nodiscard]] std::vector<std::string> inputs() {
    return {
        "",
        "const a = 1\n",
        "$ $ $ $ $ $ $ $ $ $ $ $\n",
        repeated("$\n", nex::kDefaultMaxDiagnostics + 1),
        "$ $\n\"\xFF\n$ $\n",
        "$ $ /* \xFF $ $",
        "const x = \"\\q\xFF\" $ '\n$ 1x\n",
        repeated("const = 1\n", 12),
        repeated("const = 1\n", nex::kDefaultMaxDiagnostics + 1),
        late_statements(1),
        late_statements(30),
        "$\n$\n" + late_statements(3),
        repeated("const = $\n", 12),
        repeated("type T = $ ]\n$\nconst = 4\n", 9),
        "const a = 1\nconst = 2\nfn f() {\n    1 + 2\n}\nconst c = \xFF\nconst = 4\n",
        repeated("const = 1\n$\n", nex::kDefaultMaxDiagnostics),
        // The lexer fills the list from the end of the file, and every syntax error before it takes
        // a place there.
        repeated("const = 1\n", 40) + repeated("$\n", 40),
    };
}

// Sixty pieces chosen by the seed, half of the soups inside a function.
[[nodiscard]] std::string soup_of(std::uint64_t seed) {
    constexpr std::array<std::string_view, 24> kPieces{
        "fn", "const", "let", "catch", "match",  "a",  "1",  "=",  "(",  ")", "{", "}",
        "[",  "]",     "+",   "$",     "\"\xFF", "/*", "\n", "\n", "1x", "|", ".", "if",
    };
    std::mt19937_64 random{seed};
    std::string text{seed % 2 == 0 ? "fn f() {\n" : ""};
    for (int piece = 0; piece < 60; ++piece) {
        text += kPieces.at(random() % kPieces.size());
        text += ' ';
    }
    return text;
}

}  // namespace

TEST(DiagnosticLimit, TheDefaultIsOneThousand) {
    static_assert(nex::kDefaultMaxDiagnostics == 1000);
    static_assert(nex::kNoDiagnosticLimit == 0);
    static_assert(nex::LexOptions{}.max_diagnostics == nex::kDefaultMaxDiagnostics);

    const nex_test::Fixture at = nex_test::make_fixture(repeated("const = 1\n", 1000));
    const nex::ParseResult all = nex::parse(at.map, at.id).value();
    ASSERT_EQ(all.diagnostics.size(), 1000U);
    EXPECT_EQ(all.diagnostics.back().code, nex::kUnexpectedToken);
    nex_test::expect_valid_tree(at.map, at.id, all);

    const nex_test::Fixture over = nex_test::make_fixture(repeated("const = 1\n", 1001));
    const nex::ParseResult some = nex::parse(over.map, over.id).value();
    ASSERT_EQ(some.diagnostics.size(), 1001U);
    nex_test::expect_valid_tree(over.map, over.id, some);
    const nex::Diagnostic& note = some.diagnostics.back();
    EXPECT_EQ(note.code, nex::kErrorsNotReported);
    EXPECT_EQ(note.severity, nex::Severity::note);
    EXPECT_EQ(note.message, "1 further error was not reported");
    EXPECT_EQ(begin_of(note), 10006U);
    EXPECT_EQ(std::get<nex::Span>(note.primary).end, 10007U);

    const nex_test::Fixture bytes = nex_test::make_fixture(repeated("$\n", 1002));
    const nex::LexResult lexed = nex::lex(bytes.map, bytes.id).value();
    ASSERT_EQ(lexed.diagnostics.size(), 1001U);
    EXPECT_EQ(lexed.diagnostics.back().message, "2 further errors were not reported");
}

TEST(DiagnosticLimit, TheFirstByOffsetAreKeptThenTheNote) {
    for (const std::string& text : inputs()) {
        SCOPED_TRACE(text.substr(0, 200));
        expect_capped_at_every_limit(text);
    }
}

TEST(DiagnosticLimit, ZeroKeepsEveryDiagnostic) {
    const nex_test::Fixture fixture = nex_test::make_fixture(repeated("const = 1\n$\n", 3000));
    const nex::ParseResult all =
        nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit).value();
    EXPECT_EQ(all.diagnostics.size(), 6000U);
    nex_test::expect_valid_tree(fixture.map, fixture.id, all);
    const nex::LexResult lexed =
        nex::lex(fixture.map, fixture.id,
                 nex::LexOptions{.max_diagnostics = nex::kNoDiagnosticLimit})
            .value();
    EXPECT_EQ(lexed.diagnostics.size(), 3000U);
}

// The unterminated string is reported after the ill-formed byte that it holds, and starts before
// it: with a limit of one, it is the one that stays.
TEST(DiagnosticLimit, AnEarlierLexicalDiagnosticFoundLaterTakesThePlaceOfALaterOne) {
    const nex_test::Fixture fixture = nex_test::make_fixture("\"\x80");
    const nex::LexResult lexed =
        nex::lex(fixture.map, fixture.id, nex::LexOptions{.max_diagnostics = 1}).value();
    ASSERT_EQ(lexed.diagnostics.size(), 2U);
    EXPECT_EQ(lexed.diagnostics[0].message, "unterminated string");
    EXPECT_EQ(begin_of(lexed.diagnostics[0]), 0U);
    EXPECT_EQ(lexed.diagnostics[1].code, nex::kErrorsNotReported);
    EXPECT_EQ(begin_of(lexed.diagnostics[1]), 1U);
}

// The NX0103 of a statement is found after the errors inside the statement, when the list is long
// full: it is kept all the same, and the note points at the first of the others.
TEST(DiagnosticLimit, AnEarlierSyntaxDiagnosticFoundLaterTakesThePlaceOfALaterOne) {
    const nex_test::Fixture fixture = nex_test::make_fixture(
        "fn f() {\n    1 + (a catch {\n        let\n        let\n        let\n    })\n}\n");
    const nex::ParseResult parsed = nex::parse(fixture.map, fixture.id, 1).value();
    ASSERT_EQ(parsed.diagnostics.size(), 2U);
    nex_test::expect_valid_tree(fixture.map, fixture.id, parsed);
    EXPECT_EQ(parsed.diagnostics[0].code, nex::kExpressionStatement);
    EXPECT_EQ(begin_of(parsed.diagnostics[0]), 13U);
    EXPECT_EQ(parsed.diagnostics[1].code, nex::kErrorsNotReported);
    EXPECT_EQ(parsed.diagnostics[1].message, "3 further errors were not reported");
    EXPECT_GT(begin_of(parsed.diagnostics[1]), 13U);
}

// Two at one begin offset, offered to a list of one: the earlier offer stays, and the note is at
// the other.
TEST(DiagnosticLimit, AtOneBeginOffsetTheEarlierOfferIsKept) {
    const auto at = [](nex::Span span) {
        return nex::Diagnostic{.code = nex::codes::kMalformedToken,
                               .severity = nex::Severity::error,
                               .message = "one",
                               .primary = span,
                               .related = {},
                               .help = std::nullopt};
    };
    const nex::Span first{.file = {}, .begin = 4, .end = 5};
    const nex::Span second{.file = {}, .begin = 4, .end = 9};
    nex::DiagnosticList list{1};
    ASSERT_TRUE(list.admit(first));
    list.add(at(first));
    EXPECT_FALSE(list.admit(second));
    const std::vector<nex::Diagnostic> kept = std::move(list).take();
    ASSERT_EQ(kept.size(), 2U);
    EXPECT_EQ(std::get<nex::Span>(kept[0].primary).end, 5U);
    EXPECT_EQ(kept[1].code, nex::kErrorsNotReported);
    EXPECT_EQ(std::get<nex::Span>(kept[1].primary).end, 9U);
}

TEST(DiagnosticLimit, TheTreeAndTheCountsAreThoseOfEveryLimitOnErrorDenseInput) {
    std::vector<std::string> texts{
        nex_test::generate(nex_test::Family::error_in_every_item, 1500),
        nex_test::generate(nex_test::Family::error_in_every_statement, 1500),
        nex_test::nested_failure_text(64, 40),
        repeated("fn f(\nfn ok() { }\n", 1200),
        repeated("$ ", 1500),
    };
    for (nex_test::Workload& workload : nex_test::recovery_workloads()) {
        texts.push_back(std::move(workload.text));
    }
    for (const std::string& text : texts) {
        SCOPED_TRACE(text.substr(0, 100));
        expect_capped_at_every_limit(text);
    }
}

TEST(DiagnosticLimit, MutantsOfGeneratedProgramsAreCappedAlike) {
    nex_test::Coverage coverage;
    for (std::uint64_t seed = 1; seed <= 150; ++seed) {
        const std::string program = nex_test::generate_program(seed, coverage).text;
        for (const nex_test::MutationKind kind : nex_test::kMutationKinds) {
            SCOPED_TRACE(std::format("seed {} {}", seed, nex_test::name_of(kind)));
            // Two mutations, so that there are often two diagnostics or more.
            expect_capped_at_small_limits(
                nex_test::mutate(nex_test::mutate(program, kind, seed), kind, seed + 1000));
        }
    }
}

TEST(DiagnosticLimit, SoupsOfPiecesAreCappedAlike) {
    for (std::uint64_t seed = 1; seed <= 600; ++seed) {
        const std::string text = soup_of(seed);
        SCOPED_TRACE(std::format("seed {}: {}", seed, text));
        expect_capped_at_small_limits(text);
    }
}
