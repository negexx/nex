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
//     there are diagnostics (c); there is no cascade of errors: at most one syntax diagnostic for
//     each error region, each in or at the start of an error node and none at a malformed token,
//     which is the recovery of step 10b (d); both renderers accept the diagnostics (e); and the
//     recovery makes progress: every error node stands for a token or more (f).
//
// P4 is the scaling of the work: a text of k programs (4 and 16, valid, or mutants) costs, in
// cursor steps and in nodes created, at most three times what its k parts cost one by one, plus a
// constant, so no cost grows faster than the text. The lexer's own counts are bounded by the size
// of each text.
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
#include "syntax_kinds.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <initializer_list>
#include <limits>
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

// Each production but reserved_word is used at least this many times in the programs, and so is
// each kind of token and each kind of tree node that a valid program can hold.
constexpr std::uint64_t kMinUses = 20;

// The bounds of the parser's own work, in units of tokens (the tokens of the lexer, the eof
// included). The step counter is linear in the tokens, each token being looked at a small fixed
// number of times; the bounds are a little above the largest ratio measured on these programs and
// their mutants (printed by the tests), plus a constant for tiny inputs. Step 10b re-measured them
// with recovery: the programs gave 4.00 steps and 0.71 nodes for a token at most, and the 10,000
// mutants 4.81 steps and 0.71 nodes at most (an error region scans its tokens once more, and a
// node of a rolled-back item is counted again).
constexpr std::uint64_t kStepsPerToken = 6;
constexpr std::uint64_t kNodesPerToken = 1;
constexpr std::uint64_t kWorkSlack = 64;
// The lexer's counts: scan steps at most this many times the bytes (a non-ASCII byte is read
// twice), and bracket operations at most the tokens, each plus the slack.
constexpr std::uint64_t kScanStepsPerByte = 2;
// A text of several parts costs at most this multiple of the sum of its parts, plus the slack.
constexpr std::uint64_t kScalingFactor = 3;
constexpr std::uint64_t kScalingSlack = 1024;
constexpr std::size_t kScalingGroups = 40;
constexpr std::array<std::size_t, 3> kScalingSizes{1, 4, 16};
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
    std::uint64_t skipped = 0;
    std::uint64_t regions = 0;
    std::uint64_t recovery_breaks = 0;
    std::size_t items = 0;
};

// The error declarations and error statements of the tree: the nodes that recovery makes.
[[nodiscard]] std::uint64_t error_nodes_of(const nex::SyntaxTree& tree) {
    std::uint64_t found = 0;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        found += std::holds_alternative<nex::ErrorDecl>(tree.decl(nex::DeclId{.index = index}).data)
                     ? 1U
                     : 0U;
    }
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        found += std::holds_alternative<nex::ErrorStmt>(tree.stmt(nex::StmtId{.index = index}).data)
                     ? 1U
                     : 0U;
    }
    return found;
}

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
    // The error nodes and the diagnostics of the recovery: disjoint nodes that stand for the tokens
    // counted as skipped, and each syntax diagnostic in or at the start of one, none at a
    // malformed token; and the inverse: each error node has a diagnostic, a malformed token, or is
    // a counted silent region.
    for (std::string& problem :
         nex_test::validate_recovery(first.tree, tokens, first.diagnostics, first.parse_stats)) {
        analysis.problems.push_back("recovery: " + std::move(problem));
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
    // Progress: every error node stands for one token or more, so there are no more of them than
    // skipped tokens, and a region that was entered ended with a token past its first.
    const std::uint64_t error_nodes = error_nodes_of(first.tree);
    if (error_nodes > stats.tokens_skipped) {
        analysis.problems.push_back(std::format("{} error nodes stand for {} skipped tokens",
                                                error_nodes, stats.tokens_skipped));
    }
    if (first.tree.node_count() > stats.nodes_created) {
        analysis.problems.emplace_back("the tree holds more nodes than were created");
    }
    analysis.steps = stats.cursor_steps;
    analysis.nodes = stats.nodes_created;
    analysis.skipped = stats.tokens_skipped;
    analysis.regions = stats.error_regions;
    analysis.recovery_breaks = first.lex_stats.recovery_breaks;
    analysis.items = first.tree.items().size();
}

// The lexer's own work: scan steps linear in the bytes, bracket operations in the tokens.
void check_lex_work(const nex::LexStats& stats, std::uint64_t bytes, Analysis& analysis) {
    if (stats.bytes_examined > (kScanStepsPerByte * bytes) + kWorkSlack) {
        analysis.problems.push_back(
            std::format("{} scan steps for {} bytes", stats.bytes_examined, bytes));
    }
    if (stats.bracket_operations > analysis.tokens + kWorkSlack) {
        analysis.problems.push_back(std::format("{} bracket operations for {} tokens",
                                                stats.bracket_operations, analysis.tokens));
    }
}

[[nodiscard]] std::uint32_t begin_of(const nex::Diagnostic& diagnostic) {
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    return span == nullptr ? 0U : span->begin;
}

// The diagnostics of the parser: codes NX0101 to NX0104, in ascending order of offset, and no more
// syntax diagnostics (the codes after NX0101) than error regions: a region has at most one, and
// none when a malformed token or the end of the file that already has one ended it. Where the
// diagnostics lie is checked by validate_recovery.
void check_diagnostics(const nex::ParseResult& first, Analysis& analysis) {
    std::uint64_t syntax = 0;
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
    if (syntax > first.parse_stats.error_regions) {
        analysis.problems.push_back(std::format("{} syntax diagnostics for {} error regions",
                                                syntax, first.parse_stats.error_regions));
    }
    if (!first.diagnostics.empty()) {
        const nex::Diagnostic& head = first.diagnostics.front();
        analysis.first_diagnostic =
            std::format("{} at {}: {}", head.code.text(), begin_of(head), head.message);
    }
}

// The two renderers of the diagnostics. A test may give others, to show that a renderer that leaves
// something out is reported.
using Render = std::string (*)(const nex::SourceMap&, std::span<const nex::Diagnostic>);

struct Renderers {
    Render text = &nex::render_text;
    Render json = &nex::render_json;
};

void check_renders(const nex_test::Fixture& fixture, const nex::ParseResult& first,
                   const Renderers& renderers, Analysis& analysis) {
    const std::string text = renderers.text(fixture.map, first.diagnostics);
    const std::string json = renderers.json(fixture.map, first.diagnostics);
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
[[nodiscard]] Analysis analyse(std::string text, ParseOnce parse_once,
                               const Renderers& renderers = Renderers{}) {
    Analysis analysis;
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex::ParseResult first = parse_once(fixture.map, fixture.id).value();
    const nex::ParseResult second = parse_once(fixture.map, fixture.id).value();
    const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
    const std::vector<nex::Token>& tokens = lexed.tokens;
    analysis.tokens = tokens.size();
    check_agreement(first, second, analysis);
    check_ranges(first, fixture, tokens, analysis);
    check_work(first, analysis);
    check_lex_work(lexed.stats, fixture.map.text(fixture.id).value().size(), analysis);
    check_diagnostics(first, analysis);
    check_renders(fixture, first, renderers, analysis);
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

// What the programs hold, as the lexer and the parser see them, and not as the generator counted:
// how many tokens of each kind, and how many tree nodes of each kind (by the name of kind_of).
inline constexpr std::size_t kTokenKindCount =
    static_cast<std::size_t>(std::to_underlying(nex::TokenKind::eof)) + 1;

[[nodiscard]] constexpr std::size_t index_of_kind(nex::TokenKind kind) noexcept {
    return static_cast<std::size_t>(std::to_underlying(kind));
}

struct Observed {
    std::array<std::uint64_t, kTokenKindCount> tokens{};
    // The count of each kind of node, at its place in node_kinds(); empty until a program is seen.
    std::vector<std::uint64_t> nodes;
};

template <typename Variant, std::size_t... Index>
void append_kinds(std::vector<std::string_view>& kinds, std::index_sequence<Index...> /*indexes*/) {
    (kinds.push_back(nex_test::kind_of(std::variant_alternative_t<Index, Variant>{})), ...);
}

// The names of the kinds of all the nodes that the tree stores with a variant of data.
[[nodiscard]] std::vector<std::string_view> all_node_kinds() {
    std::vector<std::string_view> kinds;
    append_kinds<nex::DeclData>(kinds,
                                std::make_index_sequence<std::variant_size_v<nex::DeclData>>{});
    append_kinds<nex::TypeData>(kinds,
                                std::make_index_sequence<std::variant_size_v<nex::TypeData>>{});
    append_kinds<nex::ExprData>(kinds,
                                std::make_index_sequence<std::variant_size_v<nex::ExprData>>{});
    append_kinds<nex::StmtData>(kinds,
                                std::make_index_sequence<std::variant_size_v<nex::StmtData>>{});
    append_kinds<nex::PatternData>(
        kinds, std::make_index_sequence<std::variant_size_v<nex::PatternData>>{});
    append_kinds<nex::MemberData>(kinds,
                                  std::make_index_sequence<std::variant_size_v<nex::MemberData>>{});
    return kinds;
}

// The kinds of node, in a fixed order, made once.
[[nodiscard]] const std::vector<std::string_view>& node_kinds() {
    static const std::vector<std::string_view> kinds = [] {
        std::vector<std::string_view> unique;
        for (const std::string_view kind : all_node_kinds()) {
            // A name may be that of a declaration and of a statement (ComptimeAssert): one kind.
            if (!std::ranges::contains(unique, kind)) {
                unique.push_back(kind);
            }
        }
        return unique;
    }();
    return kinds;
}

// The place of a kind of node in node_kinds().
[[nodiscard]] std::size_t index_of_node(std::string_view kind) {
    return static_cast<std::size_t>(std::ranges::find(node_kinds(), kind) - node_kinds().begin());
}

void observe(std::string text, Observed& observed) {
    observed.nodes.resize(node_kinds().size());
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    for (const nex::Token& token : nex::lex(fixture.map, fixture.id).value().tokens) {
        ++observed.tokens.at(index_of_kind(token.kind));
    }
    const nex::ParseResult parsed = nex::parse(fixture.map, fixture.id).value();
    const nex::SyntaxTree& tree = parsed.tree;
    const auto tally = [&observed](std::uint32_t count, const auto& node_at) {
        for (std::uint32_t index = 0; index < count; ++index) {
            ++observed.nodes.at(index_of_node(nex_test::kind_of_node(node_at(index))));
        }
    };
    tally(tree.decl_count(), [&tree](std::uint32_t index) -> const nex::DeclNode& {
        return tree.decl(nex::DeclId{.index = index});
    });
    tally(tree.type_count(), [&tree](std::uint32_t index) -> const nex::TypeNode& {
        return tree.type(nex::TypeId{.index = index});
    });
    tally(tree.expr_count(), [&tree](std::uint32_t index) -> const nex::ExprNode& {
        return tree.expr(nex::ExprId{.index = index});
    });
    tally(tree.stmt_count(), [&tree](std::uint32_t index) -> const nex::StmtNode& {
        return tree.stmt(nex::StmtId{.index = index});
    });
    tally(tree.pattern_count(), [&tree](std::uint32_t index) -> const nex::PatternNode& {
        return tree.pattern(nex::PatternId{.index = index});
    });
    tally(tree.member_count(), [&tree](std::uint32_t index) -> const nex::MemberNode& {
        return tree.member(nex::MemberId{.index = index});
    });
}

// What is missing from the observed kinds. A valid program holds no token of kind error or
// reserved_word and no error node: those are seen no time. Every other kind is seen min_uses times.
[[nodiscard]] std::vector<std::string> observed_problems(const Observed& observed,
                                                         std::uint64_t min_uses) {
    std::vector<std::string> problems;
    for (std::size_t index = 0; index < kTokenKindCount; ++index) {
        const auto kind = static_cast<nex::TokenKind>(index);
        const std::uint64_t count = observed.tokens.at(index);
        const bool none = kind == nex::TokenKind::error || kind == nex::TokenKind::reserved_word;
        if (none ? count != 0 : count < min_uses) {
            problems.push_back(std::format("token kind {} is seen {} times", index, count));
        }
    }
    for (std::size_t index = 0; index < node_kinds().size(); ++index) {
        const std::string_view kind = node_kinds().at(index);
        const std::uint64_t count = index < observed.nodes.size() ? observed.nodes.at(index) : 0U;
        if (kind.starts_with("Error") ? count != 0 : count < min_uses) {
            problems.push_back(std::format("node kind {} is seen {} times", kind, count));
        }
    }
    return problems;
}

// What is missing from the generator's own count of the productions: each one that a valid
// program holds is used min_uses times, and reserved_word is not used.
[[nodiscard]] std::vector<std::string> coverage_problems(const nex_test::Coverage& coverage,
                                                         std::uint64_t min_uses) {
    std::vector<std::string> problems;
    for (const nex_test::ProductionInfo& info : nex_test::kProductions) {
        const std::uint64_t uses = coverage.uses.at(nex_test::index_of(info.production));
        if (!nex_test::valid_programs_hold(info.production)) {
            if (uses != 0) {
                problems.push_back(std::format("{} cannot be in a valid program", info.name));
            }
        } else if (uses < min_uses) {
            problems.push_back(std::format("{} appears {} times", info.name, uses));
        }
    }
    return problems;
}

struct GeneratedSet {
    std::vector<nex_test::GeneratedProgram> programs;
    nex_test::Coverage coverage;
    Observed observed;
};

[[nodiscard]] GeneratedSet make_set() {
    GeneratedSet set;
    for (std::size_t index = 0; index < kPrograms; ++index) {
        set.programs.push_back(nex_test::generate_program(kProgramSeedBase + index, set.coverage));
        observe(set.programs.back().text, set.observed);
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
    EXPECT_EQ(hash, 0x56035287c7b392beULL) << std::format("{:#x}", hash);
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
    EXPECT_EQ(joined(coverage_problems(coverage, kMinUses)), "");
    std::vector<std::pair<std::uint64_t, std::string_view>> used;
    for (const nex_test::ProductionInfo& info : nex_test::kProductions) {
        if (nex_test::valid_programs_hold(info.production)) {
            used.emplace_back(coverage.uses.at(nex_test::index_of(info.production)), info.name);
        }
    }
    std::ranges::sort(used);
    ASSERT_GE(used.size(), 3U);
    std::println("generator: {} productions used; the least used are {} ({}), {} ({}), {} ({})",
                 used.size(), used[0].second, used[0].first, used[1].second, used[1].first,
                 used[2].second, used[2].first);
}

// The same floors on what the lexer and the parser see: the generator's count of a production does
// not show that the text and the tree hold it.
TEST(GrammarGenerated, EveryKindOfTokenAndNodeAppearsInTheGeneratedPrograms) {
    const Observed& observed = generated_set().observed;
    EXPECT_EQ(joined(observed_problems(observed, kMinUses)), "");
    std::uint64_t fewest = std::numeric_limits<std::uint64_t>::max();
    for (std::size_t index = 0; index < observed.nodes.size(); ++index) {
        if (!node_kinds().at(index).starts_with("Error")) {
            fewest = std::min(fewest, observed.nodes.at(index));
        }
    }
    std::println("generator: {} kinds of node, the fewest seen {} times", observed.nodes.size(),
                 fewest);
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
        EXPECT_EQ(analysis.items, program.items) << "seed " << program.seed;
        // A valid program never meets the lexer's recovery rule R (ADR 0005).
        EXPECT_EQ(analysis.recovery_breaks, 0U) << "seed " << program.seed;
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
    EXPECT_EQ(stats.by_count[0] + stats.by_count[1] + stats.by_count[2] + stats.by_count[3],
              stats.total);
    EXPECT_LE(stats.by_count[0] * 100, stats.total * 50);
}

// ----- P4: the work grows with the text -----

// The problems of the cost of a text that is the parts one after another. The cost of the text is
// at most three times the cost of its parts one by one, plus a constant, in steps and in nodes
// created; for texts of valid programs no token is skipped. (The text of one part has the cost of
// the part, and the factor is for the work that the joining adds.)
[[nodiscard]] std::vector<std::string>
scaling_problems(const Analysis& whole, std::span<const Analysis> parts, bool valid) {
    std::uint64_t steps = 0;
    std::uint64_t nodes = 0;
    for (const Analysis& part : parts) {
        steps += part.steps;
        nodes += part.nodes;
    }
    std::vector<std::string> problems;
    if (whole.steps > (kScalingFactor * steps) + kScalingSlack) {
        problems.push_back(
            std::format("{} cursor steps for parts that take {} one by one", whole.steps, steps));
    }
    if (whole.nodes > (kScalingFactor * nodes) + kScalingSlack) {
        problems.push_back(
            std::format("{} nodes created for parts that take {} one by one", whole.nodes, nodes));
    }
    if (valid && whole.skipped != 0) {
        problems.push_back(std::format("{} tokens skipped in valid programs", whole.skipped));
    }
    return problems;
}

[[nodiscard]] std::string joined_texts(const std::vector<std::string>& texts) {
    // Only the first text may begin with the byte order mark: one inside a file is an error.
    constexpr std::string_view kMark = "\xEF\xBB\xBF";
    std::string whole;
    for (const std::string& text : texts) {
        whole += (whole.empty() || !text.starts_with(kMark)) ? text : text.substr(kMark.size());
        whole += '\n';
    }
    return whole;
}

// Analyses the texts one by one and as one text, requires the properties of the whole and its
// scaling, and returns the steps of the whole over the steps of the parts, in hundredths.
[[nodiscard]] std::uint64_t scaling_of(const std::vector<std::string>& texts, bool valid) {
    std::vector<Analysis> parts;
    parts.reserve(texts.size());
    for (const std::string& text : texts) {
        parts.push_back(analyse(text));
    }
    const Analysis whole = analyse(joined_texts(texts));
    EXPECT_TRUE(whole.problems.empty()) << joined(whole.problems);
    EXPECT_TRUE(!valid || whole.codes.empty()) << whole.first_diagnostic;
    EXPECT_EQ(joined(scaling_problems(whole, parts, valid)), "");
    std::uint64_t steps = 1;
    for (const Analysis& part : parts) {
        steps += part.steps;
    }
    return whole.steps * 100 / steps;
}

TEST(GrammarScaling, ProgramsJoinedCostAboutTheSumOfTheirCosts) {
    const auto& programs = generated_set().programs;
    for (const std::size_t size : kScalingSizes) {
        std::uint64_t worst = 0;
        for (std::size_t group = 0; group < kScalingGroups && !HasFailure(); ++group) {
            std::vector<std::string> texts;
            texts.reserve(size);
            for (std::size_t index = 0; index < size; ++index) {
                texts.push_back(programs.at((group * size) + index).text);
            }
            worst = std::max(worst, scaling_of(texts, true));
        }
        std::println("scaling: {} programs joined, steps at most {}.{:02} of the parts' sum", size,
                     worst / 100, worst % 100);
    }
}

TEST(GrammarScaling, MutantsJoinedCostAtMostTheSumOfTheirCosts) {
    const auto& programs = generated_set().programs;
    for (const std::size_t size : kScalingSizes) {
        std::uint64_t worst = 0;
        for (std::size_t group = 0; group < kScalingGroups && !HasFailure(); ++group) {
            std::vector<std::string> texts;
            texts.reserve(size);
            for (std::size_t offset = 0; offset < size; ++offset) {
                const std::size_t index = (group * size) + offset;
                const nex_test::MutationKind kind =
                    nex_test::kMutationKinds.at(index % nex_test::kMutationKindCount);
                texts.push_back(
                    nex_test::mutate(programs.at(index).text, kind, kMutationSeedBase + index));
            }
            worst = std::max(worst, scaling_of(texts, false));
        }
        std::println("scaling: {} mutants joined, steps at most {}.{:02} of the parts' sum", size,
                     worst / 100, worst % 100);
    }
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

// A syntax diagnostic is planted at each of the offsets in a valid program: it has no error node
// and no error region.
[[nodiscard]] Analysis
analysis_with_syntax_diagnostics_at(std::initializer_list<std::uint32_t> at) {
    const std::vector<std::uint32_t> offsets{at};
    const auto stub = [&offsets](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        for (const std::uint32_t begin : offsets) {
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
    return analyse(std::string{kSmallProgram}, stub);
}

TEST(GrammarHarness, MoreSyntaxDiagnosticsThanErrorRegionsAreReported) {
    const Analysis analysis = analysis_with_syntax_diagnostics_at({0U, 6U});
    EXPECT_TRUE(reports(analysis, "2 syntax diagnostics for 0 error regions"));
}

TEST(GrammarHarness, ASyntaxDiagnosticOutsideEveryErrorNodeIsReported) {
    const Analysis analysis = analysis_with_syntax_diagnostics_at({6U});
    EXPECT_TRUE(reports(analysis, "is in no error node"));
}

TEST(GrammarHarness, AnErrorNodeThatStandsForNoTokenIsReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        nex::SyntaxTree tree{id};
        tree.add_item(
            tree.add(nex::DeclNode{.span = nex_test::range_in(0, 5), .data = nex::ErrorDecl{}}));
        result.tree = std::move(tree);
        result.parse_stats.error_regions = 1;
        result.parse_stats.tokens_skipped = 0;
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "1 error nodes stand for 0 skipped tokens"));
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

[[nodiscard]] nex::Diagnostic planted_diagnostic(nex::DiagnosticCode code, nex::FileId id) {
    return nex::Diagnostic{.code = code,
                           .severity = nex::Severity::error,
                           .message = "planted",
                           .primary = nex::Span{.file = id, .begin = 0, .end = 5},
                           .related = {},
                           .help = std::nullopt};
}

TEST(GrammarHarness, ADifferentSecondTreeIsReported) {
    int calls = 0;
    const auto stub = [&calls](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        if (calls++ > 0) {
            nex::SyntaxTree tree{id};
            tree.add_item(tree.add(
                nex::DeclNode{.span = nex_test::range_in(0, 5), .data = nex::ErrorDecl{}}));
            result.tree = std::move(tree);
        }
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "different trees"));
}

TEST(GrammarHarness, MoreTokensSkippedThanThereAreAreReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        result.parse_stats.tokens_skipped = 1000;
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "tokens skipped"));
    EXPECT_FALSE(reports(analyse(std::string{kSmallProgram}), "tokens skipped"));
}

TEST(GrammarHarness, ATreeWithMoreNodesThanWereCreatedIsReported) {
    const auto stub = [](const nex::SourceMap& map, nex::FileId id) -> ParseResultOrError {
        nex::ParseResult result = nex::parse(map, id).value();
        result.parse_stats.nodes_created = 1;
        return result;
    };
    const Analysis analysis = analyse(std::string{kSmallProgram}, stub);
    EXPECT_TRUE(reports(analysis, "more nodes than were created"));
}

// The codes of the lexer and of the parser are NX0101 to NX0104, and no other.
TEST(GrammarHarness, OnlyTheCodesFromNx0101ToNx0104AreAccepted) {
    const auto with_code = [](std::uint16_t number) {
        const auto stub = [number](const nex::SourceMap& map,
                                   nex::FileId id) -> ParseResultOrError {
            nex::ParseResult result = nex::parse(map, id).value();
            const nex::DiagnosticCode code =
                nex::DiagnosticCode::parse(std::format("NX{:04}", number)).value();
            result.diagnostics.push_back(planted_diagnostic(code, id));
            return result;
        };
        return reports(analyse(std::string{kSmallProgram}, stub), "a diagnostic with the code");
    };
    EXPECT_TRUE(with_code(100));
    EXPECT_FALSE(with_code(101));
    EXPECT_FALSE(with_code(104));
    EXPECT_TRUE(with_code(105));
    EXPECT_TRUE(with_code(401));
}

constexpr Render kRenderNothing = [](const nex::SourceMap& /*map*/,
                                     std::span<const nex::Diagnostic> /*diagnostics*/) {
    return std::string{};
};

TEST(GrammarHarness, AnEmptyRenderingOfADiagnosticIsReported) {
    const std::string broken{kSmallProgram.substr(0, kSmallProgram.size() - 2)};
    EXPECT_FALSE(reports(analyse(broken), "renderer"));
    const auto parse = [](const nex::SourceMap& map, nex::FileId id) {
        return nex::parse(map, id);
    };
    EXPECT_TRUE(reports(
        analyse(broken, parse, Renderers{.text = kRenderNothing, .json = &nex::render_json}),
        "renderer"));
    EXPECT_TRUE(reports(
        analyse(broken, parse, Renderers{.text = &nex::render_text, .json = kRenderNothing}),
        "renderer"));
}

TEST(GrammarHarness, ALexerThatDoesMoreWorkThanTheBoundIsReported) {
    Analysis analysis;
    analysis.tokens = 10;
    check_lex_work({.bytes_examined = (kScanStepsPerByte * 100) + kWorkSlack,
                    .bracket_operations = 10 + kWorkSlack},
                   100, analysis);
    EXPECT_TRUE(analysis.problems.empty());
    check_lex_work(
        {.bytes_examined = (kScanStepsPerByte * 100) + kWorkSlack + 1, .bracket_operations = 0},
        100, analysis);
    EXPECT_TRUE(reports(analysis, "scan steps"));
    check_lex_work({.bytes_examined = 0, .bracket_operations = 10 + kWorkSlack + 1}, 100, analysis);
    EXPECT_TRUE(reports(analysis, "bracket operations"));
}

TEST(GrammarHarness, AProductionUsedTooLittleOrAReservedWordIsReported) {
    nex_test::Coverage coverage;
    EXPECT_EQ(coverage_problems(coverage, kMinUses).size(), nex_test::kProductionCount - 1);
    coverage.uses.fill(kMinUses);
    coverage.uses.at(nex_test::index_of(nex_test::Production::reserved_word)) = 0;
    EXPECT_TRUE(coverage_problems(coverage, kMinUses).empty());
    coverage.uses.at(nex_test::index_of(nex_test::Production::ident)) = 0;
    const std::vector<std::string> few = coverage_problems(coverage, kMinUses);
    ASSERT_EQ(few.size(), 1U);
    EXPECT_TRUE(few.front().contains(nex_test::info_of(nex_test::Production::ident).name));
    coverage.uses.at(nex_test::index_of(nex_test::Production::ident)) = kMinUses;
    coverage.uses.at(nex_test::index_of(nex_test::Production::reserved_word)) = 1;
    const std::vector<std::string> reserved = coverage_problems(coverage, kMinUses);
    ASSERT_EQ(reserved.size(), 1U);
    EXPECT_TRUE(
        reserved.front().contains(nex_test::info_of(nex_test::Production::reserved_word).name));
}

[[nodiscard]] Observed full_observation() {
    Observed observed;
    observed.tokens.fill(kMinUses);
    observed.tokens.at(index_of_kind(nex::TokenKind::error)) = 0;
    observed.tokens.at(index_of_kind(nex::TokenKind::reserved_word)) = 0;
    for (const std::string_view kind : node_kinds()) {
        observed.nodes.push_back(kind.starts_with("Error") ? 0U : kMinUses);
    }
    return observed;
}

TEST(GrammarHarness, AKindOfTokenOrNodeThatIsMissingOrForbiddenIsReported) {
    EXPECT_FALSE(node_kinds().empty());
    EXPECT_LT(index_of_node("Call"), node_kinds().size());
    EXPECT_TRUE(observed_problems(full_observation(), kMinUses).empty());
    EXPECT_GE(observed_problems(Observed{}, kMinUses).size(), 80U);

    Observed no_comma = full_observation();
    no_comma.tokens.at(index_of_kind(nex::TokenKind::comma)) = kMinUses - 1;
    EXPECT_EQ(observed_problems(no_comma, kMinUses).size(), 1U);
    no_comma.tokens.at(index_of_kind(nex::TokenKind::comma)) = 0;
    EXPECT_EQ(observed_problems(no_comma, kMinUses).size(), 1U);

    Observed error_token = full_observation();
    error_token.tokens.at(index_of_kind(nex::TokenKind::error)) = 1;
    EXPECT_EQ(observed_problems(error_token, kMinUses).size(), 1U);

    Observed no_call = full_observation();
    no_call.nodes.at(index_of_node("Call")) = 0;
    EXPECT_EQ(observed_problems(no_call, kMinUses).size(), 1U);

    Observed error_node = full_observation();
    error_node.nodes.at(index_of_node("ErrorExpr")) = 1;
    EXPECT_EQ(observed_problems(error_node, kMinUses).size(), 1U);
}

TEST(GrammarHarness, ACostThatGrowsFasterThanItsPartsIsReported) {
    Analysis part;
    part.steps = 1000;
    part.nodes = 300;
    const std::array<Analysis, 2> parts{part, part};
    Analysis whole;
    whole.steps = (kScalingFactor * 2000) + kScalingSlack;
    whole.nodes = (kScalingFactor * 600) + kScalingSlack;
    EXPECT_TRUE(scaling_problems(whole, parts, true).empty());
    whole.steps += 1;
    EXPECT_EQ(scaling_problems(whole, parts, true).size(), 1U);
    whole.nodes += 1;
    EXPECT_EQ(scaling_problems(whole, parts, true).size(), 2U);
    whole.skipped = 1;
    EXPECT_EQ(scaling_problems(whole, parts, true).size(), 3U);
    EXPECT_EQ(scaling_problems(whole, parts, false).size(), 2U);
}

// The bounds are close to what the parser does: eight steps for a token are reported, five are not,
// and so for three nodes and one node for a token. A bound that is a hundred times too wide fails.
TEST(GrammarHarness, TheBoundsOnTheWorkAreTight) {
    std::string text;
    for (int copy = 0; copy < 20; ++copy) {
        text += kSmallProgram;
    }
    const auto work = [&text](std::uint64_t steps_per_token, std::uint64_t nodes_per_token) {
        const auto stub = [steps_per_token, nodes_per_token](const nex::SourceMap& map,
                                                             nex::FileId id) -> ParseResultOrError {
            nex::ParseResult result = nex::parse(map, id).value();
            const std::uint64_t tokens = nex::lex(map, id).value().tokens.size();
            result.parse_stats.cursor_steps = steps_per_token * tokens;
            result.parse_stats.nodes_created = nodes_per_token * tokens;
            return result;
        };
        return analyse(text, stub);
    };
    EXPECT_TRUE(work(5, 1).problems.empty());
    EXPECT_TRUE(reports(work(8, 1), "cursor steps"));
    EXPECT_TRUE(reports(work(5, 3), "nodes created"));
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
