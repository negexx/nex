// Generated programs and mutations of them (slice 3, step 9, Revision 2 item 9).
//
// program_generator.hpp makes valid programs from the grammar, seeded and bounded. Four things are
// checked here:
//   - the generator itself: the same seed gives the same text (a digest of the first twenty is
//     pinned, so it also holds across standard libraries), its bounds hold, and each production of
//     the grammar (115, less reserved_word, which no valid program holds) is used often;
//   - P1: every generated program parses with no diagnostic, and its tree validates;
//   - P2: parsing a program twice gives the same tree and the same diagnostics (the digests);
//   - P3: mutations of the programs (program_mutator.hpp) never break the properties of the parser
//     on bad input: it terminates within a step bound that is linear in the tokens (a); two parses
//     agree (b); the tree validates and every diagnostic lies in the text on a boundary even when
//     there are diagnostics (c); there is no cascade of errors (d); both renderers accept the
//     diagnostics (e).
//
// The properties are one function, analyse, that takes the parse as a parameter. The negative tests
// give it parsers that break one property each and require the report, as the tests of
// parse_checked do.
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "frontend/token.hpp"
#include "grammar_productions.hpp"
#include "program_generator.hpp"
#include "program_mutator.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"
#include "syntax_check.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

// How many programs and mutants a run uses. The seeds are fixed, so a failure names the seed and
// the program or the mutant can be made again.
constexpr std::size_t kPrograms = 2000;
constexpr std::size_t kMutantsPerProgram = 5;
constexpr std::uint64_t kProgramSeedBase = 1;
constexpr std::uint64_t kMutationSeedBase = 1'000'003;

// Each production but reserved_word is used at least this many times in the programs.
constexpr std::uint64_t kMinUses = 20;

// The bounds of the parser's own work, in units of tokens (the tokens of the lexer, the eof
// included). The step counter is linear in the tokens, each token being looked at a small fixed
// number of times; the bounds are about twice the largest ratio measured on these programs and
// their mutants (printed by the tests), plus a constant for tiny inputs.
constexpr std::uint64_t kStepsPerToken = 12;
constexpr std::uint64_t kNodesPerToken = 2;
constexpr std::uint64_t kWorkSlack = 64;
// A count that no parse of a small text can reach.
constexpr std::uint64_t kRunaway = 1'000'000'000'000;

// ----- The properties -----

struct Analysis {
    std::vector<std::string> problems;
    std::vector<std::uint16_t> codes;
    std::string first_diagnostic;
    std::uint64_t tokens = 0;
    std::uint64_t steps = 0;
    std::uint64_t nodes = 0;
};

void check_agreement(const nex::ParseResult& first, const nex::ParseResult& second,
                     Analysis& analysis) {
    if (nex_test::digest(first.tree) != nex_test::digest(second.tree)) {
        analysis.problems.emplace_back("two parses of the same text give different trees");
    }
    if (nex_test::diagnostics_digest(first.diagnostics) !=
        nex_test::diagnostics_digest(second.diagnostics)) {
        analysis.problems.emplace_back("two parses of the same text give different diagnostics");
    }
}

void check_ranges(const nex::ParseResult& first, const nex_test::Fixture& fixture,
                  std::span<const nex::Token> tokens, Analysis& analysis) {
    const std::string_view source = fixture.map.text(fixture.id).value();
    for (std::string& problem : nex_test::validate_syntax(first.tree, source, tokens, fixture.id)) {
        analysis.problems.push_back("tree: " + std::move(problem));
    }
    for (std::string& problem : nex_test::validate_diagnostics(source, tokens, first.diagnostics)) {
        analysis.problems.push_back("diagnostic: " + std::move(problem));
    }
}

void check_work(const nex::ParseResult& first, Analysis& analysis) {
    const nex::ParseStats& stats = first.parse_stats;
    if (stats.cursor_steps > (kStepsPerToken * analysis.tokens) + kWorkSlack) {
        analysis.problems.push_back(
            std::format("{} cursor steps for {} tokens", stats.cursor_steps, analysis.tokens));
    }
    if (stats.nodes_created > (kNodesPerToken * analysis.tokens) + kWorkSlack) {
        analysis.problems.push_back(
            std::format("{} nodes created for {} tokens", stats.nodes_created, analysis.tokens));
    }
    if (stats.tokens_skipped > analysis.tokens) {
        analysis.problems.emplace_back("more tokens skipped than there are");
    }
    if (first.tree.node_count() > stats.nodes_created) {
        analysis.problems.emplace_back("the tree holds more nodes than were created");
    }
    analysis.steps = stats.cursor_steps;
    analysis.nodes = stats.nodes_created;
}

[[nodiscard]] std::uint32_t begin_of(const nex::Diagnostic& diagnostic) {
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    return span == nullptr ? 0U : span->begin;
}

// The diagnostics of today's parser: codes NX0101 to NX0104, in ascending order of offset, and at
// most one that is not a lexical error, because the first syntax error ends the parse. TEMPORARY
// (step 10): recovery replaces the last rule with a bound that depends on the number of regions.
void check_diagnostics(const nex::ParseResult& first, Analysis& analysis) {
    std::size_t syntax = 0;
    std::uint32_t previous = 0;
    for (const nex::Diagnostic& diagnostic : first.diagnostics) {
        const std::uint16_t number = diagnostic.code.number();
        analysis.codes.push_back(number);
        if (number < 101 || number > 104) {
            analysis.problems.push_back("a diagnostic with the code " +
                                        std::string{diagnostic.code.text()});
        }
        syntax += number == 101 ? 0U : 1U;
        if (begin_of(diagnostic) < previous) {
            analysis.problems.emplace_back("the diagnostics are not in ascending order");
        }
        previous = begin_of(diagnostic);
    }
    if (syntax > 1) {
        analysis.problems.push_back(std::format("{} syntax diagnostics", syntax));
    }
    if (!first.diagnostics.empty()) {
        const nex::Diagnostic& head = first.diagnostics.front();
        analysis.first_diagnostic =
            std::format("{} at {}: {}", head.code.text(), begin_of(head), head.message);
    }
}

void check_renders(const nex_test::Fixture& fixture, const nex::ParseResult& first,
                   Analysis& analysis) {
    const std::string text = nex::render_text(fixture.map, first.diagnostics);
    const std::string json = nex::render_json(fixture.map, first.diagnostics);
    if (first.diagnostics.empty()) {
        return;
    }
    const std::string code{first.diagnostics.front().code.text()};
    if (!text.contains(code) || !json.contains(code)) {
        analysis.problems.emplace_back("a renderer left out the code of the first diagnostic");
    }
}

// Parses the text twice with parse_once and reports every property that fails, as problems. The
// codes of the diagnostics of the first parse are returned too.
template <typename ParseOnce>
[[nodiscard]] Analysis analyse(std::string text, ParseOnce parse_once) {
    Analysis analysis;
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex::ParseResult first = parse_once(fixture.map, fixture.id).value();
    const nex::ParseResult second = parse_once(fixture.map, fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    analysis.tokens = tokens.size();
    check_agreement(first, second, analysis);
    check_ranges(first, fixture, tokens, analysis);
    check_work(first, analysis);
    check_diagnostics(first, analysis);
    check_renders(fixture, first, analysis);
    return analysis;
}

[[nodiscard]] Analysis analyse(std::string text) {
    return analyse(std::move(text),
                   [](const nex::SourceMap& map, nex::FileId id) { return nex::parse(map, id); });
}

[[nodiscard]] std::string joined(const std::vector<std::string>& problems) {
    std::string text;
    for (const std::string& problem : problems) {
        text += problem + "\n";
    }
    return text;
}

[[nodiscard]] bool reports(const Analysis& analysis, std::string_view part) {
    return std::ranges::any_of(
        analysis.problems, [part](const std::string& problem) { return problem.contains(part); });
}

// ----- The programs -----

struct GeneratedSet {
    std::vector<nex_test::GeneratedProgram> programs;
    nex_test::Coverage coverage;
};

[[nodiscard]] GeneratedSet make_set() {
    GeneratedSet set;
    for (std::size_t index = 0; index < kPrograms; ++index) {
        set.programs.push_back(nex_test::generate_program(kProgramSeedBase + index, set.coverage));
    }
    return set;
}

// The programs of a run, made once for all the tests.
[[nodiscard]] const GeneratedSet& generated_set() {
    static const GeneratedSet set = make_set();
    return set;
}

[[nodiscard]] std::uint64_t fnv1a(std::string_view text, std::uint64_t hash) {
    for (const char character : text) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

// ----- The generator -----

TEST(GrammarGenerated, TheSameSeedGivesTheSameProgramAndADifferentSeedAnotherOne) {
    nex_test::Coverage first_coverage;
    nex_test::Coverage second_coverage;
    const nex_test::GeneratedProgram first = nex_test::generate_program(7, first_coverage);
    const nex_test::GeneratedProgram second = nex_test::generate_program(7, second_coverage);
    EXPECT_EQ(first.text, second.text);
    EXPECT_EQ(first_coverage.uses, second_coverage.uses);
    EXPECT_NE(first.text, nex_test::generate_program(8, second_coverage).text);
}

// The first twenty programs, hashed. The generator uses only std::mt19937_64 and remainders, so the
// same number is expected from every compiler and standard library; a difference between the
// presets is a portability bug of the generator, and an edit of the generator changes it on
// purpose.
TEST(GrammarGenerated, TheFirstTwentyProgramsHaveTheRecordedDigest) {
    nex_test::Coverage coverage;
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        hash = fnv1a(nex_test::generate_program(seed, coverage).text, hash);
    }
    EXPECT_EQ(hash, 0x6800b7e65f62cc84ULL) << std::format("{:#x}", hash);
}

TEST(GrammarGenerated, TheBoundsOfTheGeneratorHold) {
    std::size_t deepest = 0;
    std::size_t largest = 0;
    std::size_t most_items = 0;
    for (const nex_test::GeneratedProgram& program : generated_set().programs) {
        EXPECT_GE(program.items, 1U) << program.seed;
        deepest = std::max<std::size_t>(deepest, program.max_depth);
        largest = std::max(largest, program.max_spend);
        most_items = std::max(most_items, program.items);
    }
    std::println("generator: {} programs, at most {} items, depth {}, largest item {} expansions",
                 generated_set().programs.size(), most_items, deepest, largest);
    EXPECT_LE(most_items, nex_test::kMaxItemsPerProgram);
    EXPECT_LE(deepest, nex_test::kMaxDepth);
    // The bound is "about" 200: the expansions that finish an item after its budget ran out are
    // few.
    EXPECT_LE(largest, nex_test::kMaxNodesPerItem + (nex_test::kMaxNodesPerItem / 4));
}

TEST(GrammarGenerated, EveryProductionOfTheGrammarAppearsInTheGeneratedPrograms) {
    const nex_test::Coverage& coverage = generated_set().coverage;
    std::vector<std::pair<std::uint64_t, std::string_view>> used;
    for (const nex_test::ProductionInfo& info : nex_test::kProductions) {
        const std::uint64_t uses = coverage.uses.at(nex_test::index_of(info.production));
        if (!nex_test::valid_programs_hold(info.production)) {
            EXPECT_EQ(uses, 0U) << info.name << " cannot be in a valid program";
            continue;
        }
        EXPECT_GE(uses, kMinUses) << info.name << " appears " << uses << " times";
        used.emplace_back(uses, info.name);
    }
    std::ranges::sort(used);
    ASSERT_GE(used.size(), 3U);
    std::println("generator: {} productions used; the least used are {} ({}), {} ({}), {} ({})",
                 used.size(), used[0].second, used[0].first, used[1].second, used[1].first,
                 used[2].second, used[2].first);
}

// ----- P1 and P2: the generated programs are valid and parse the same twice -----

TEST(GrammarGenerated, EveryGeneratedProgramParsesWithNoDiagnosticAndAValidTree) {
    std::uint64_t most_steps = 0;
    std::uint64_t most_nodes = 0;
    std::uint64_t most_tokens = 0;
    std::size_t failures = 0;
    for (const nex_test::GeneratedProgram& program : generated_set().programs) {
        const Analysis analysis = analyse(program.text);
        most_steps = std::max(most_steps, analysis.steps * 100 / analysis.tokens);
        most_nodes = std::max(most_nodes, analysis.nodes * 100 / analysis.tokens);
        most_tokens = std::max(most_tokens, analysis.tokens);
        if (!analysis.problems.empty() || !analysis.codes.empty()) {
            ++failures;
            ADD_FAILURE() << "seed " << program.seed << ": " << analysis.first_diagnostic << "\n"
                          << joined(analysis.problems) << program.text;
            if (failures >= 5) {
                break;
            }
        }
    }
    std::println("programs: {} tokens at most, steps per token at most {}.{:02}, nodes per token "
                 "at most {}.{:02}",
                 most_tokens, most_steps / 100, most_steps % 100, most_nodes / 100,
                 most_nodes % 100);
}

// ----- P3: the mutants -----

struct MutantStats {
    std::array<std::size_t, nex_test::kMutationKindCount> by_kind{};
    std::array<std::size_t, 4> by_count{};  // 0, 1, 2 and 3 or more diagnostics
    std::map<std::uint16_t, std::size_t> by_code;
    std::size_t changed = 0;
    std::uint64_t most_steps = 0;
    std::uint64_t most_nodes = 0;
    std::size_t total = 0;
};

void record(MutantStats& stats, const Analysis& analysis, bool changed) {
    ++stats.total;
    stats.changed += changed ? 1U : 0U;
    ++stats.by_count.at(std::min<std::size_t>(analysis.codes.size(), 3));
    for (const std::uint16_t code : analysis.codes) {
        ++stats.by_code[code];
    }
    stats.most_steps = std::max(stats.most_steps, analysis.steps * 100 / analysis.tokens);
    stats.most_nodes = std::max(stats.most_nodes, analysis.nodes * 100 / analysis.tokens);
}

void print(const MutantStats& stats) {
    std::println(
        "mutants: {} ({} changed the text); diagnostics 0: {}, 1: {}, 2: {}, 3 or more: {}",
        stats.total, stats.changed, stats.by_count[0], stats.by_count[1], stats.by_count[2],
        stats.by_count[3]);
    for (const auto& [code, count] : stats.by_code) {
        std::println("mutants: NX{:04} {}", code, count);
    }
    for (const nex_test::MutationKind kind : nex_test::kMutationKinds) {
        std::println("mutants: {} {}", nex_test::name_of(kind),
                     stats.by_kind.at(static_cast<std::size_t>(kind)));
    }
    std::println("mutants: steps per token at most {}.{:02}, nodes per token at most {}.{:02}",
                 stats.most_steps / 100, stats.most_steps % 100, stats.most_nodes / 100,
                 stats.most_nodes % 100);
}

TEST(GrammarMutation, EveryMutantKeepsTheProperties) {
    MutantStats stats;
    std::size_t failures = 0;
    const auto& programs = generated_set().programs;
    for (std::size_t index = 0; index < programs.size(); ++index) {
        for (std::size_t round = 0; round < kMutantsPerProgram; ++round) {
            const nex_test::MutationKind kind =
                nex_test::kMutationKinds.at((index + round) % nex_test::kMutationKindCount);
            const std::uint64_t seed = kMutationSeedBase + (index * kMutantsPerProgram) + round;
            const std::string mutant = nex_test::mutate(programs[index].text, kind, seed);
            const Analysis analysis = analyse(mutant);
            record(stats, analysis, mutant != programs[index].text);
            ++stats.by_kind.at(static_cast<std::size_t>(kind));
            if (!analysis.problems.empty() && failures++ < 5) {
                ADD_FAILURE() << nex_test::name_of(kind) << ", program seed "
                              << programs[index].seed << ", mutation seed " << seed << ":\n"
                              << joined(analysis.problems) << mutant;
            }
        }
    }
    print(stats);
    EXPECT_GE(stats.total, 10'000U);
    // The mutations do something: most mutants are changed and most of those are rejected.
    EXPECT_GE(stats.changed * 100, stats.total * 90);
    EXPECT_GE(stats.by_count[0] + stats.by_count[1] + stats.by_count[2] + stats.by_count[3],
              stats.total);
    EXPECT_LE(stats.by_count[0] * 100, stats.total * 50);
}

// ----- The properties fail when they must -----

constexpr std::string_view kSmallProgram = "const a = 1\nfn f() {\n    return a\n}\n";

using ParseResultOrError = std::expected<nex::ParseResult, nex::SourceError>;

TEST(GrammarHarness, AValidProgramIsNotReported) {
    const Analysis analysis = analyse(std::string{kSmallProgram});
    EXPECT_TRUE(analysis.problems.empty()) << joined(analysis.problems);
    EXPECT_TRUE(analysis.codes.empty());
}

TEST(GrammarHarness, ABrokenProgramHasADiagnosticThatTheGeneratedProgramsMustNotHave) {
    const Analysis analysis =
        analyse(std::string{kSmallProgram.substr(0, kSmallProgram.size() - 2)});
    EXPECT_TRUE(analysis.problems.empty()) << joined(analysis.problems);
    ASSERT_EQ(analysis.codes.size(), 1U);
    EXPECT_EQ(analysis.codes.front(), 102U);
}

TEST(GrammarHarness, ADifferentSecondParseIsReported) {
    int calls = 0;
    const auto stub = [&calls](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        if (calls++ > 0) {
            result.diagnostics.push_back(
                nex::Diagnostic{.code = nex::kUnexpectedToken,
                                .severity = nex::Severity::error,
                                .message = "planted",
                                .primary = nex::Span{.file = id, .begin = 0, .end = 5},
                                .related = {},
                                .help = std::nullopt});
        }
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "different diagnostics"));
}

TEST(GrammarHarness, ACascadeOfSyntaxErrorsIsReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        for (const std::uint32_t begin : {0U, 6U}) {
            result.diagnostics.push_back(
                nex::Diagnostic{.code = nex::kUnexpectedToken,
                                .severity = nex::Severity::error,
                                .message = "planted",
                                .primary = nex::Span{.file = id, .begin = begin, .end = begin + 5},
                                .related = {},
                                .help = std::nullopt});
        }
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "2 syntax diagnostics"));
}

TEST(GrammarHarness, ADiagnosticOutOfOrderOrOutsideTheTextIsReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        result.diagnostics.push_back(
            nex::Diagnostic{.code = nex::codes::kMalformedToken,
                            .severity = nex::Severity::error,
                            .message = "planted",
                            .primary = nex::Span{.file = id, .begin = 6, .end = 9999},
                            .related = {},
                            .help = std::nullopt});
        result.diagnostics.push_back(
            nex::Diagnostic{.code = nex::codes::kMalformedToken,
                            .severity = nex::Severity::error,
                            .message = "planted",
                            .primary = nex::Span{.file = id, .begin = 0, .end = 5},
                            .related = {},
                            .help = std::nullopt});
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "ascending"));
    EXPECT_TRUE(reports(analysis, "diagnostic: "));
}

TEST(GrammarHarness, ARunawayParseIsReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        result.parse_stats.cursor_steps = kRunaway;
        result.parse_stats.nodes_created = kRunaway;
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "cursor steps"));
    EXPECT_TRUE(reports(analysis, "nodes created"));
}

TEST(GrammarHarness, AnInvalidTreeIsReportedEvenWithDiagnostics) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        nex::SyntaxTree tree{id};
        tree.add_item(
            tree.add(nex::DeclNode{.span = nex_test::range_in(0, 4000), .data = nex::ErrorDecl{}}));
        result.tree = std::move(tree);
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "tree: "));
}

TEST(GrammarHarness, EveryKindOfMutationChangesAProgramAndTheSameSeedGivesTheSameMutant) {
    const std::string program{kSmallProgram};
    for (const nex_test::MutationKind kind : nex_test::kMutationKinds) {
        bool changed = false;
        for (std::uint64_t seed = 1; seed <= 20; ++seed) {
            const std::string mutant = nex_test::mutate(program, kind, seed);
            EXPECT_EQ(mutant, nex_test::mutate(program, kind, seed));
            changed = changed || mutant != program;
        }
        EXPECT_TRUE(changed) << nex_test::name_of(kind);
    }
}

TEST(GrammarHarness, AMutationThatBreaksAProgramIsSeenByTheProperties) {
    const std::string program{kSmallProgram};
    std::size_t rejected = 0;
    for (std::uint64_t seed = 1; seed <= 40; ++seed) {
        const Analysis analysis =
            analyse(nex_test::mutate(program, nex_test::MutationKind::delete_token, seed));
        EXPECT_TRUE(analysis.problems.empty()) << joined(analysis.problems);
        rejected += analysis.codes.empty() ? 0U : 1U;
    }
    EXPECT_GE(rejected, 20U);
}

}  // namespace
