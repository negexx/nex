// The executable check of the grammar's examples (slice 3, step 9). The table of
// grammar_examples.hpp holds an accepting example for each of the 115 productions of
// docs/language/reference.md. This test reads the reference and requires the production names of
// its `ebnf` blocks to equal the names of the table, in both directions, so a production added,
// removed or renamed in the reference fails here with the difference named. Then every example is
// lexed or parsed, in the LF form and in the CR LF form: a lexer row gives its token kinds and no
// diagnostic, a parser row gives no diagnostic and a tree that validate_syntax accepts.
//
// The harness itself is shown to fail: a wrong token list, a lexical error, a syntax error and a
// renamed production are each reported.
#include "file_text.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/token.hpp"
#include "grammar_examples.hpp"
#include "grammar_productions.hpp"
#include "parse_fixture.hpp"
#include "program_rows.hpp"
#include "repo_root.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "syntax_check.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <iterator>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex_test::Context;
using nex_test::Example;
using nex_test::Layer;
using nex_test::Production;

// The two spellings of a line break. The byte order mark is the reference's own and the examples
// have it where it belongs, so the forms with a mark are not used.
constexpr std::array kBothBreaks{nex_test::kForms[0], nex_test::kForms[1]};

// ----- Reading the production names of the reference -----

struct ReferenceProduction {
    std::string name;
    Layer layer;

    friend bool operator==(const ReferenceProduction&, const ReferenceProduction&) = default;
};

constexpr std::string_view kSyntacticHeading = "### Syntactic grammar";

[[nodiscard]] constexpr bool is_name_start(char character) noexcept {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           character == '_';
}

[[nodiscard]] constexpr bool is_name_char(char character) noexcept {
    return is_name_start(character) || (character >= '0' && character <= '9');
}

// The name that the line defines, `name = rule` starting in column 0, or an empty view.
[[nodiscard]] std::string_view defined_name(std::string_view line) {
    if (line.empty() || !is_name_start(line.front())) {
        return {};
    }
    std::size_t end = 0;
    while (end < line.size() && is_name_char(line[end])) {
        ++end;
    }
    std::size_t after = end;
    while (after < line.size() && line[after] == ' ') {
        ++after;
    }
    const bool defines = after < line.size() && line[after] == '=' &&
                         (after + 1 >= line.size() || line[after + 1] != '=');
    return defines ? line.substr(0, end) : std::string_view{};
}

[[nodiscard]] std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        std::size_t end = text.find('\n', begin);
        end = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(begin, end - begin);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        begin = end + 1;
    }
    return lines;
}

// The productions that the `ebnf` blocks of a Markdown text define, in order. A production is in
// the lexical grammar until the heading "### Syntactic grammar", and in the syntactic one after it.
[[nodiscard]] std::vector<ReferenceProduction> reference_productions(std::string_view markdown) {
    std::vector<ReferenceProduction> found;
    Layer layer = Layer::lexer;
    bool in_ebnf = false;
    bool in_other_block = false;
    for (const std::string_view line : split_lines(markdown)) {
        if (in_ebnf) {
            in_ebnf = !line.starts_with("```");
            if (const std::string_view name = defined_name(line); !name.empty()) {
                found.push_back(ReferenceProduction{.name = std::string{name}, .layer = layer});
            }
        } else if (in_other_block) {
            in_other_block = !line.starts_with("```");
        } else if (line == "```ebnf") {
            in_ebnf = true;
        } else if (line.starts_with("```")) {
            in_other_block = true;
        } else if (line == kSyntacticHeading) {
            layer = Layer::parser;
        }
    }
    return found;
}

// The names in one list and not in the other, as a message. Empty when the lists are equal.
[[nodiscard]] std::string difference_of(std::span<const ReferenceProduction> reference,
                                        std::span<const ReferenceProduction> table) {
    std::string message;
    for (const ReferenceProduction& production : reference) {
        if (!std::ranges::contains(table, production)) {
            message +=
                std::format("the reference defines {} ({}) and the table does not\n",
                            production.name, production.layer == Layer::lexer ? "lexer" : "parser");
        }
    }
    for (const ReferenceProduction& production : table) {
        if (!std::ranges::contains(reference, production)) {
            message +=
                std::format("the table has {} ({}) and the reference does not\n", production.name,
                            production.layer == Layer::lexer ? "lexer" : "parser");
        }
    }
    return message;
}

[[nodiscard]] std::vector<ReferenceProduction> table_productions() {
    return nex_test::kProductions | std::views::transform([](const nex_test::ProductionInfo& info) {
               return ReferenceProduction{.name = std::string{info.name}, .layer = info.layer};
           }) |
           std::ranges::to<std::vector>();
}

// ----- Checking an example -----

// The kinds as a list of their numbers in the enumeration (token.hpp has no names), for a failure
// message.
[[nodiscard]] std::string kinds_text(std::span<const nex::TokenKind> kinds) {
    std::string text = "[";
    for (const nex::TokenKind kind : kinds) {
        text += text.size() > 1 ? ", " : "";
        text += std::format("{}", std::to_underlying(kind));
    }
    return text + "]";
}

[[nodiscard]] std::vector<std::string> lexer_problems(const Example& example, std::string text) {
    std::vector<std::string> problems;
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
    problems.reserve(lexed.diagnostics.size() + 1);
    for (const nex::Diagnostic& diagnostic : lexed.diagnostics) {
        problems.push_back("a lexical diagnostic: " + diagnostic.message);
    }
    std::vector<nex::TokenKind> kinds =
        lexed.tokens | std::views::transform(&nex::Token::kind) | std::ranges::to<std::vector>();
    if (!kinds.empty() && kinds.back() == nex::TokenKind::eof) {
        kinds.pop_back();
    }
    if (kinds != example.tokens) {
        problems.push_back(std::format("{} token kinds, expected {}: got {}, expected {}",
                                       kinds.size(), example.tokens.size(), kinds_text(kinds),
                                       kinds_text(example.tokens)));
    }
    return problems;
}

[[nodiscard]] std::vector<std::string> parser_problems(std::string text) {
    std::vector<std::string> problems;
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex::ParseResult parsed = nex::parse(fixture.map, fixture.id).value();
    problems.reserve(parsed.diagnostics.size());
    for (const nex::Diagnostic& diagnostic : parsed.diagnostics) {
        problems.push_back(std::string{diagnostic.code.text()} + ": " + diagnostic.message);
    }
    // An accepted example never meets the lexer's recovery rule R (ADR 0005).
    if (parsed.lex_stats.recovery_breaks != 0) {
        problems.emplace_back("the lexer made a recovery break");
    }
    const std::string_view source = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    std::ranges::move(nex_test::validate_syntax(parsed.tree, source, tokens, fixture.id),
                      std::back_inserter(problems));
    return problems;
}

// The problems of one example in one form of its text. A lexer row is lexed as it is.
[[nodiscard]] std::vector<std::string> example_problems(const Example& example,
                                                        nex_test::Form form) {
    if (info_of(example.production).layer == Layer::lexer) {
        return lexer_problems(example, nex_test::in_form(example.fragment, form));
    }
    return parser_problems(nex_test::in_form(nex_test::program_of(example), form));
}

// Whether the row's fragment is in its program, and not decoration. A lexer row is lexed as the
// program: it must give tokens, and every token must lie in the byte range of the fragment. A
// parser row is parsed with and without its fragment: the tree or the diagnostics must differ, so
// the fragment is what the parser read. A fragment that changes neither is a comment, or is not
// there.
[[nodiscard]] std::vector<std::string> exercise_problems(const Example& example) {
    const nex_test::Wrapper& wrapper =
        nex_test::kWrappers.at(static_cast<std::size_t>(example.context));
    const std::string program = nex_test::program_of(example);
    const nex_test::Fixture fixture = nex_test::make_fixture(program);
    if (info_of(example.production).layer == Layer::lexer) {
        const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
        const std::size_t first = wrapper.before.size();
        const std::size_t last = first + example.fragment.size();
        std::vector<std::string> problems;
        if (tokens.size() < 2) {
            problems.emplace_back("the program has no token");
        }
        for (const nex::Token& token : tokens) {
            if (token.begin < first || token.end > last) {
                problems.emplace_back("a token lies outside the fragment");
            }
        }
        return problems;
    }
    const nex::ParseResult with = nex::parse(fixture.map, fixture.id).value();
    const nex_test::Fixture bare =
        nex_test::make_fixture(std::string{wrapper.before} + std::string{wrapper.after});
    const nex::ParseResult without = nex::parse(bare.map, bare.id).value();
    nex_test::expect_valid_tree(fixture.map, fixture.id, with);
    nex_test::expect_valid_tree(bare.map, bare.id, without);
    if (nex_test::digest(with.tree) == nex_test::digest(without.tree) &&
        nex_test::diagnostics_digest(with.diagnostics) ==
            nex_test::diagnostics_digest(without.diagnostics)) {
        return {"the program parses the same without the fragment"};
    }
    return {};
}

[[nodiscard]] std::string joined(std::span<const std::string> problems) {
    std::string text;
    for (const std::string& problem : problems) {
        text += problem + "\n";
    }
    return text;
}

// ----- The table and the reference -----

TEST(GrammarExamples, TheTableListsTheProductionsInTheOrderOfTheEnumerators) {
    for (std::size_t index = 0; index < nex_test::kProductions.size(); ++index) {
        EXPECT_EQ(nex_test::index_of(nex_test::kProductions.at(index).production), index)
            << nex_test::kProductions.at(index).name;
    }
}

TEST(GrammarExamples, TheProductionsAreTheOnesTheReferenceDefines) {
    const auto reference =
        nex_test::read_file_text(nex_test::repo_root() / "docs" / "language" / "reference.md");
    ASSERT_TRUE(reference.has_value());
    const std::vector<ReferenceProduction> defined = reference_productions(*reference);
    EXPECT_EQ(defined.size(), 115U) << "the reference defines a different number of productions";
    EXPECT_EQ(difference_of(defined, table_productions()), "");
    std::set<std::string> distinct;
    for (const ReferenceProduction& production : defined) {
        const auto [position, inserted] = distinct.insert(production.name);
        EXPECT_TRUE(inserted) << production.name << " is defined twice";
    }
}

TEST(GrammarExamples, TheLexicalProductionsAreThirtyFiveAndTheSyntacticOnesEighty) {
    const auto lexical =
        std::ranges::count(nex_test::kProductions, Layer::lexer, &nex_test::ProductionInfo::layer);
    EXPECT_EQ(lexical, 35);
    EXPECT_EQ(static_cast<std::ptrdiff_t>(nex_test::kProductions.size()) - lexical, 80);
}

// A lexer row has no context and has tokens; a parser row has a context and a fragment.
void expect_row_of_its_kind(const Example& row) {
    const bool lexical = info_of(row.production).layer == Layer::lexer;
    EXPECT_EQ(row.context == Context::none, lexical) << info_of(row.production).name;
    EXPECT_EQ(row.tokens.empty(), !lexical) << info_of(row.production).name;
    EXPECT_FALSE(row.fragment.empty() && !lexical) << info_of(row.production).name;
}

TEST(GrammarExamples, EveryProductionHasAnExampleOfItsOwnKind) {
    const std::vector<Example> rows = nex_test::grammar_examples();
    for (const nex_test::ProductionInfo& info : nex_test::kProductions) {
        const bool has_row = std::ranges::any_of(
            rows, [&info](const Example& row) { return row.production == info.production; });
        EXPECT_TRUE(has_row) << info.name << " has no example";
    }
    for (const Example& row : rows) {
        expect_row_of_its_kind(row);
    }
}

TEST(GrammarExamples, EveryRowExercisesItsProduction) {
    for (const Example& row : nex_test::grammar_examples()) {
        SCOPED_TRACE(std::string{info_of(row.production).name});
        EXPECT_EQ(joined(exercise_problems(row)), "");
    }
}

// ----- The examples -----

TEST(GrammarExamples, EveryLexerExampleLexesToItsTokensWithNoDiagnostic) {
    for (const Example& row : nex_test::grammar_examples()) {
        if (info_of(row.production).layer != Layer::lexer) {
            continue;
        }
        for (const nex_test::Form form : kBothBreaks) {
            SCOPED_TRACE(std::string{info_of(row.production).name} + (form.crlf ? " CRLF" : " LF"));
            EXPECT_EQ(joined(example_problems(row, form)), "");
        }
    }
}

TEST(GrammarExamples, EveryParserExampleParsesWithNoDiagnosticAndAValidTree) {
    for (const Example& row : nex_test::grammar_examples()) {
        if (info_of(row.production).layer != Layer::parser) {
            continue;
        }
        for (const nex_test::Form form : kBothBreaks) {
            SCOPED_TRACE(std::string{info_of(row.production).name} + (form.crlf ? " CRLF" : " LF") +
                         ": " + nex_test::program_of(row));
            EXPECT_EQ(joined(example_problems(row, form)), "");
            const nex_test::Parsed parsed =
                nex_test::parse_checked(nex_test::in_form(nex_test::program_of(row), form));
            EXPECT_TRUE(parsed.result.diagnostics.empty());
        }
    }
}

// ----- The harness fails when it must -----

TEST(GrammarHarness, AWrongTokenListIsReported) {
    const Example wrong =
        nex_test::examples::lexer_row(Production::ident, "a b", {nex::TokenKind::ident});
    EXPECT_FALSE(example_problems(wrong, nex_test::kForms[0]).empty());
}

TEST(GrammarHarness, ALexicalErrorIsReported) {
    const Example wrong = nex_test::examples::lexer_row(
        Production::ident, "a $", {nex::TokenKind::ident, nex::TokenKind::error});
    const std::vector<std::string> problems = example_problems(wrong, nex_test::kForms[0]);
    ASSERT_EQ(problems.size(), 1U);
    EXPECT_TRUE(problems.front().starts_with("a lexical diagnostic"));
}

TEST(GrammarHarness, ASyntaxErrorIsReported) {
    const Example wrong =
        nex_test::examples::parser_row(Production::expr, Context::expression, "(");
    const std::vector<std::string> problems = example_problems(wrong, nex_test::kForms[0]);
    ASSERT_FALSE(problems.empty());
    EXPECT_TRUE(problems.front().starts_with("NX0102"));
}

TEST(GrammarHarness, AFragmentThatTheParserDoesNotReadIsReported) {
    const Example comment =
        nex_test::examples::parser_row(Production::item, Context::module, "// nothing");
    EXPECT_FALSE(exercise_problems(comment).empty());
    const Example item =
        nex_test::examples::parser_row(Production::item, Context::module, "const a = 1");
    EXPECT_TRUE(exercise_problems(item).empty());
}

TEST(GrammarHarness, ALexerFragmentWithNoTokenIsReported) {
    const Example empty = nex_test::examples::lexer_row(Production::ident, "", {});
    EXPECT_FALSE(exercise_problems(empty).empty());
    const Example comment = nex_test::examples::lexer_row(Production::ident, "// a", {});
    EXPECT_FALSE(exercise_problems(comment).empty());
}

TEST(GrammarHarness, ATokenListThatDiffersIsNamedInBothLists) {
    const Example wrong = nex_test::examples::lexer_row(
        Production::ident, "a b", {nex::TokenKind::ident, nex::TokenKind::int_lit});
    const std::vector<std::string> problems = example_problems(wrong, nex_test::kForms[0]);
    ASSERT_EQ(problems.size(), 1U);
    const auto ident = std::to_underlying(nex::TokenKind::ident);
    const auto int_lit = std::to_underlying(nex::TokenKind::int_lit);
    EXPECT_TRUE(problems.front().contains(std::format("got [{}, {}]", ident, ident)))
        << problems.front();
    EXPECT_TRUE(problems.front().contains(std::format("expected [{}, {}]", ident, int_lit)))
        << problems.front();
}

TEST(GrammarHarness, AGoodRowIsNotReported) {
    const Example good =
        nex_test::examples::parser_row(Production::expr, Context::expression, "a + b");
    EXPECT_TRUE(example_problems(good, nex_test::kForms[1]).empty());
}

constexpr std::string_view kSample = "# Title\n"
                                     "name = not_in_a_block\n"
                                     "```text\n"
                                     "hidden = in_a_text_block\n"
                                     "```\n"
                                     "```ebnf\r\n"
                                     "lex_one   = \"a\"\r\n"
                                     "            | \"b\"\r\n"
                                     "lex_two = { lex_one }\r\n"
                                     "x == y\r\n"
                                     "```\r\n"
                                     "### Syntactic grammar\n"
                                     "```ebnf\n"
                                     "syn_one = lex_two\n"
                                     "  indented = continuation\n"
                                     "```\n";

TEST(GrammarHarness, TheNamesOfTheEbnfBlocksAreReadWithTheirPart) {
    const std::vector<ReferenceProduction> expected{
        {.name = "lex_one", .layer = Layer::lexer},
        {.name = "lex_two", .layer = Layer::lexer},
        {.name = "syn_one", .layer = Layer::parser},
    };
    EXPECT_EQ(reference_productions(kSample), expected);
}

TEST(GrammarHarness, AnAddedAProductionARemovedAndARenamedProductionAreNamed) {
    const std::vector<ReferenceProduction> table{
        {.name = "a", .layer = Layer::lexer},
        {.name = "b", .layer = Layer::parser},
        {.name = "c", .layer = Layer::parser},
    };
    EXPECT_EQ(difference_of(table, table), "");
    std::vector<ReferenceProduction> added = table;
    added.push_back({.name = "d", .layer = Layer::parser});
    EXPECT_EQ(difference_of(added, table),
              "the reference defines d (parser) and the table does not\n");
    std::vector<ReferenceProduction> removed = table;
    removed.pop_back();
    EXPECT_EQ(difference_of(removed, table),
              "the table has c (parser) and the reference does not\n");
    std::vector<ReferenceProduction> renamed = table;
    renamed[1].name = "bb";
    EXPECT_EQ(difference_of(renamed, table),
              "the reference defines bb (parser) and the table does not\n"
              "the table has b (parser) and the reference does not\n");
    std::vector<ReferenceProduction> moved = table;
    moved[0].layer = Layer::parser;
    EXPECT_NE(difference_of(moved, table), "");
}

}  // namespace
