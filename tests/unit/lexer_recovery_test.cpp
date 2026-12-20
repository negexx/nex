// Recovery rule R of the lexer (slice 3, step 10a; ADR 0005, amendment of 14 December 2026). The
// rule is for invalid input only: with a line break pending, no brace or match body open and an
// item keyword next, the lexer pops every open ( and [, forgets the match keywords that wait for a
// brace, and emits the nl that rule 2 or rule 4 would have suppressed.
//
// Three kinds of test. The first lexes every valid input that the repository has with the rule on
// and with the rule off (LexOptions::recovery) and requires the same tokens and recovery_breaks 0:
// the corpus files of pass/, every accepted example of the reference and the 2,000 generated
// programs. The second pins the cases where the rule acts, and the cases next to it where it must
// not (a brace open, `test`, no line break), each with its exact tokens and counters in LF and
// CR LF form. The third lexes seeded token soups and checks what holds for any input.
#include "file_text.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/token.hpp"
#include "grammar_examples.hpp"
#include "grammar_productions.hpp"
#include "parse_fixture.hpp"
#include "program_generator.hpp"
#include "repo_root.hpp"
#include "source_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex::Token;
using nex::TokenKind;
using Kind = TokenKind;

[[nodiscard]] constexpr Token tok(TokenKind kind, std::uint32_t begin, std::uint32_t end) {
    return Token{.kind = kind, .begin = begin, .end = end};
}

// The tokens of one lex, with the final eof, and its counters.
struct Lexed {
    std::vector<Token> tokens;
    nex::LexStats stats;
};

[[nodiscard]] Lexed lex_with(std::string text, bool recovery) {
    const auto fixture = nex_test::make_fixture(std::move(text));
    nex::LexResult result =
        nex::lex(fixture.map, fixture.id, nex::LexOptions{.recovery = recovery}).value();
    return Lexed{.tokens = std::move(result.tokens), .stats = result.stats};
}

// A token as one word of a shape, as in lexer_test.cpp: "id" for a name, "int", "flt" and "str" for
// literals, "NL" for the nl token and the spelling for everything else.
[[nodiscard]] std::string shape_word(Kind kind, std::string_view spelling) {
    switch (kind) {
        case Kind::ident:
            return "id";
        case Kind::int_lit:
            return "int";
        case Kind::float_lit:
            return "flt";
        case Kind::string_lit:
            return "str";
        case Kind::nl:
            return "NL";
        case Kind::error:
            return "err";
        default:
            return std::string{spelling};
    }
}

// The shape of the tokens of text, without the eof.
[[nodiscard]] std::string shape_of(std::string_view text, std::span<const Token> tokens) {
    std::string shape;
    for (const Token& token : tokens) {
        if (token.kind == Kind::eof) {
            continue;
        }
        if (!shape.empty()) {
            shape += ' ';
        }
        shape += shape_word(token.kind, text.substr(token.begin, token.end - token.begin));
    }
    return shape;
}

// The CR LF form of a text: a CR before every LF.
[[nodiscard]] std::string crlf_form(std::string_view lf_text) {
    std::string text;
    for (const char character : lf_text) {
        if (character == '\n') {
            text += '\r';
        }
        text += character;
    }
    return text;
}

// The tokens of the LF form as the tokens of its CR LF form: every offset moves by the CRs before
// it.
[[nodiscard]] std::vector<Token> crlf_tokens(std::string_view lf_text,
                                             std::span<const Token> lf_tokens) {
    const auto moved = [lf_text](std::uint32_t offset) {
        const auto breaks = std::ranges::count(lf_text.substr(0, offset), '\n');
        return offset + static_cast<std::uint32_t>(breaks);
    };
    std::vector<Token> tokens;
    tokens.reserve(lf_tokens.size());
    for (const Token& token : lf_tokens) {
        tokens.emplace_back(tok(token.kind, moved(token.begin), moved(token.end)));
    }
    return tokens;
}

// ----- Valid inputs: the rule never acts -----

// One valid text in one form: the tokens with the rule on and off are the same, none of the
// counters differs, and the rule did not act.
void expect_rule_never_acts_in(std::string_view label, std::string_view text) {
    const Lexed on = lex_with(std::string{text}, true);
    const Lexed off = lex_with(std::string{text}, false);
    EXPECT_EQ(on.tokens, off.tokens) << label;
    EXPECT_EQ(on.stats.recovery_breaks, 0U) << label;
    EXPECT_EQ(off.stats.recovery_breaks, 0U) << label;
    EXPECT_EQ(on.stats.bracket_operations, off.stats.bracket_operations) << label;
    EXPECT_EQ(on.stats.bytes_examined, off.stats.bytes_examined) << label;
}

// The same, for the LF form of the text and for its CR LF form.
void expect_rule_never_acts(std::string_view label, std::string_view lf_text) {
    expect_rule_never_acts_in(label, lf_text);
    expect_rule_never_acts_in(label, crlf_form(lf_text));
}

// How many files of pass/ the corpus has: 37 programs, nine of them directories.
constexpr std::size_t kPassFiles = 45;

TEST(LexerRecoveryValid, EveryFileOfThePassCorpusLexesTheSameWithAndWithoutTheRule) {
    const std::filesystem::path pass = nex_test::repo_root() / "tests" / "conformance" / "pass";
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::recursive_directory_iterator{pass}) {
        if (entry.is_regular_file() && entry.path().extension() == ".nex") {
            paths.push_back(entry.path());
        }
    }
    std::ranges::sort(paths);
    EXPECT_EQ(paths.size(), kPassFiles);
    for (const std::filesystem::path& path : paths) {
        const std::optional<std::string> text = nex_test::read_file_text(path);
        ASSERT_TRUE(text.has_value()) << path.string();
        EXPECT_FALSE(text->empty()) << path.string();
        expect_rule_never_acts(path.string(), *text);
    }
}

TEST(LexerRecoveryValid, EveryAcceptedExampleOfTheReferenceLexesTheSameWithAndWithoutTheRule) {
    const std::vector<nex_test::Example> rows = nex_test::grammar_examples();
    EXPECT_EQ(rows.size(), 116U);
    for (const nex_test::Example& row : rows) {
        const nex_test::ProductionInfo& info =
            nex_test::kProductions.at(std::to_underlying(row.production));
        expect_rule_never_acts(info.name, nex_test::program_of(row));
    }
}

// The seeds of generated_program_test.cpp: 1 to 2,000.
constexpr std::uint64_t kGeneratedPrograms = 2000;

TEST(LexerRecoveryValid, EveryGeneratedProgramLexesTheSameWithAndWithoutTheRule) {
    nex_test::Coverage coverage;
    for (std::uint64_t seed = 1; seed <= kGeneratedPrograms; ++seed) {
        const nex_test::GeneratedProgram program = nex_test::generate_program(seed, coverage);
        expect_rule_never_acts(std::format("seed {}", seed), program.text);
    }
}

// ----- Invalid inputs: the cases that are pinned -----

// A text, its shape with the rule on, and the counters. The shape reads like the source with the
// names blurred and the nl visible.
struct Recovery {
    std::string_view text;
    std::string_view shape;
    std::uint64_t breaks;
    std::uint64_t operations;
};

void expect_counters(const nex::LexStats& stats, const Recovery& row) {
    EXPECT_EQ(stats.recovery_breaks, row.breaks);
    EXPECT_EQ(stats.bracket_operations, row.operations);
}

// The text in LF and in CR LF form: the shape and the counters are as the row says, and the CR LF
// tokens are the LF tokens moved. With the rule off, no break is counted.
void expect_recovery(const Recovery& row) {
    SCOPED_TRACE(std::string{row.text});
    const std::string lf{row.text};
    const Lexed on = lex_with(lf, true);
    EXPECT_EQ(shape_of(lf, on.tokens), row.shape);
    expect_counters(on.stats, row);
    const Lexed on_crlf = lex_with(crlf_form(lf), true);
    EXPECT_EQ(on_crlf.tokens, crlf_tokens(lf, on.tokens));
    expect_counters(on_crlf.stats, row);
    EXPECT_EQ(lex_with(lf, false).stats.recovery_breaks, 0U);
}

// The shape of a text with the rule off.
[[nodiscard]] std::string shape_without_the_rule(std::string_view text) {
    return shape_of(text, lex_with(std::string{text}, false).tokens);
}

TEST(LexerRecovery, AnUnclosedParenBeforeAnItemIsPoppedAndTheBreakIsKept) {
    expect_recovery({.text = "fn broken(\nfn good() { }",
                     .shape = "fn id ( NL fn id ( ) { }",
                     .breaks = 1,
                     .operations = 6});
    // Without the rule the stale ( hides the break, and it is never popped.
    EXPECT_EQ(shape_without_the_rule("fn broken(\nfn good() { }"), "fn id ( fn id ( ) { }");
}

TEST(LexerRecovery, AnUnclosedBracketBeforeAnItemIsPopped) {
    expect_recovery({.text = "const a = [1,\nfn good() { }",
                     .shape = "const id = [ int , NL fn id ( ) { }",
                     .breaks = 1,
                     .operations = 6});
    expect_recovery({.text = "f(g([\nimport m",
                     .shape = "id ( id ( [ NL import id",
                     .breaks = 1,
                     .operations = 6});
}

TEST(LexerRecovery, AnUnclosedAttributeBeforeAStructIsPopped) {
    expect_recovery({.text = "@repr(C\nstruct S { }",
                     .shape = "@ id ( id NL struct id { }",
                     .breaks = 1,
                     .operations = 4});
}

TEST(LexerRecovery, EveryOpenBracketIsPoppedAndEachPopIsCounted) {
    expect_recovery({.text = "f((\npub fn g()",
                     .shape = "id ( ( NL pub fn id ( )",
                     .breaks = 1,
                     .operations = 6});
    expect_recovery({.text = "const a = (1 +\nfn f() { }",
                     .shape = "const id = ( int + NL fn id ( ) { }",
                     .breaks = 1,
                     .operations = 6});
    expect_recovery({.text = "f(a,\nfn g() { }",
                     .shape = "id ( id , NL fn id ( ) { }",
                     .breaks = 1,
                     .operations = 6});
}

TEST(LexerRecovery, AContinuationTokenBeforeAnItemDoesNotHideTheBreak) {
    expect_recovery({.text = "const x = 1 +\nfn f() { }",
                     .shape = "const id = int + NL fn id ( ) { }",
                     .breaks = 1,
                     .operations = 4});
    expect_recovery({.text = "type T =\nconst x = 1",
                     .shape = "type id = NL const id = int",
                     .breaks = 1,
                     .operations = 0});
    expect_recovery({.text = "import a.\nfn f() { }",
                     .shape = "import id . NL fn id ( ) { }",
                     .breaks = 1,
                     .operations = 4});
    // Without the rule rule 4 joins the lines.
    EXPECT_EQ(shape_without_the_rule("const x = 1 +\nfn f() { }"),
              "const id = int + fn id ( ) { }");
}

TEST(LexerRecovery, SeveralBrokenLinesInARowAreEachRecovered) {
    expect_recovery({.text = "fn a(\nfn b(\nfn c() { }",
                     .shape = "fn id ( NL fn id ( NL fn id ( ) { }",
                     .breaks = 2,
                     .operations = 8});
    expect_recovery({.text = "fn a(\nconst x = [\nstruct S { }",
                     .shape = "fn id ( NL const id = [ NL struct id { }",
                     .breaks = 2,
                     .operations = 6});
}

TEST(LexerRecovery, AStaleMatchHeadCannotClaimTheBraceOfTheNextItem) {
    // The brief's text. The ( of f() is a punctuation pair, the rest is plain.
    expect_recovery({.text = "const c = match x\nfn good() {\n.g()\n}",
                     .shape = "const id = match id NL fn id ( ) { . id ( ) }",
                     .breaks = 1,
                     .operations = 6});
    // The same, with a line before the leading dot, which tells a plain brace from a match body:
    // in a match body the line starts an arm, so the break stays, and in a plain brace the dot
    // joins the line before.
    expect_recovery({.text = "const c = match x\nfn good() {\n f()\n .g()\n}",
                     .shape = "const id = match id NL fn id ( ) { id ( ) . id ( ) }",
                     .breaks = 1,
                     .operations = 8});
    EXPECT_EQ(shape_without_the_rule("const c = match x\nfn good() {\n f()\n .g()\n}"),
              "const id = match id NL fn id ( ) { id ( ) NL . id ( ) }");
    // After the broken head the tokens are those of the function alone.
    const std::string alone = "fn good() {\n f()\n .g()\n}";
    EXPECT_EQ(shape_without_the_rule(alone), "fn id ( ) { id ( ) . id ( ) }");
}

TEST(LexerRecovery, AStaleMatchHeadInsideAParenIsForgottenWithTheParen) {
    expect_recovery({.text = "f(match x\nfn g() {\n a()\n .b()\n}",
                     .shape = "id ( match id NL fn id ( ) { id ( ) . id ( ) }",
                     .breaks = 1,
                     .operations = 10});
}

TEST(LexerRecovery, ABreakWithNothingToRecoverIsNotCounted) {
    // No bracket, no continuation token, no stale match: the break was an nl anyway.
    expect_recovery(
        {.text = "a\nfn f() { }", .shape = "id NL fn id ( ) { }", .breaks = 0, .operations = 4});
    // A match whose brace came is not stale.
    expect_recovery({.text = "const c = match x {\n.a => 1\n}\nfn f() { }",
                     .shape = "const id = match id { . id => int } NL fn id ( ) { }",
                     .breaks = 0,
                     .operations = 6});
}

TEST(LexerRecovery, ThereIsNothingToRecoverWithoutALineBreak) {
    expect_recovery({.text = "fn broken( fn good() { }",
                     .shape = "fn id ( fn id ( ) { }",
                     .breaks = 0,
                     .operations = 5});
    // The break after the last token is no nl, and nothing follows it.
    expect_recovery({.text = "fn broken(\n", .shape = "fn id (", .breaks = 0, .operations = 1});
}

TEST(LexerRecovery, TestIsContextualAndStartsNoRecovery) {
    expect_recovery(
        {.text = "f(\ntest \"a\" { }", .shape = "id ( id str { }", .breaks = 0, .operations = 3});
}

TEST(LexerRecovery, EveryItemKeywordRecoversAndNoOtherWordDoes) {
    constexpr std::array kItemStarts{"pub",    "fn",   "struct", "enum",     "interface", "impl",
                                     "import", "type", "const",  "comptime", "@"};
    for (const std::string_view start : kItemStarts) {
        const std::string paren = "f(\n" + std::string{start} + " x";
        const std::string paren_shape = "id ( NL " + std::string{start} + " id";
        expect_recovery({.text = paren, .shape = paren_shape, .breaks = 1, .operations = 2});
        const std::string operator_text = "a +\n" + std::string{start} + " x";
        const std::string operator_shape = "id + NL " + std::string{start} + " id";
        expect_recovery(
            {.text = operator_text, .shape = operator_shape, .breaks = 1, .operations = 0});
    }
    constexpr std::array kOthers{"test", "static", "let",  "var",   "return", "if",     "for",
                                 "else", "self",   "read", "edit",  "take",   "assert", "a",
                                 "as",   "in",     "from", "catch", "match",  "throws"};
    for (const std::string_view other : kOthers) {
        SCOPED_TRACE(std::string{other});
        const Lexed lexed = lex_with("f(\n" + std::string{other} + " x", true);
        EXPECT_EQ(lexed.stats.recovery_breaks, 0U);
        EXPECT_EQ(std::ranges::count(lexed.tokens, Kind::nl, &Token::kind), 0);
    }
}

TEST(LexerRecovery, AnOpenBraceStopsTheRule) {
    // An item keyword inside a function body: the ( is innermost, so the break is still hidden.
    expect_recovery({.text = "fn f() {\nf(\nconst x = 1\n}",
                     .shape = "fn id ( ) { id ( const id = int }",
                     .breaks = 0,
                     .operations = 6});
    // Valid local const and comptime assert statements are ordinary statements.
    expect_recovery({.text = "fn f() {\nconst a = 1\ncomptime assert(a)\n}",
                     .shape = "fn id ( ) { const id = int NL comptime id ( id ) }",
                     .breaks = 0,
                     .operations = 6});
    // An item keyword in a match body counts as a brace too.
    expect_recovery({.text = "const c = match x {\nf(\nconst y\n}",
                     .shape = "const id = match id { id ( const id }",
                     .breaks = 0,
                     .operations = 4});
    // A ( inside a plain brace inside a ( : the brace is open, so the rule does not act.
    expect_recovery({.text = "f({\nconst x\n(\nfn g",
                     .shape = "id ( { const id NL ( fn id",
                     .breaks = 0,
                     .operations = 3});
}

// The documented limitation: the lexer does nothing for an unclosed { at the module level, because
// a brace is open. The nl tokens come as inside any function body, and the parser has to end the
// body (step 10b). An unclosed ( or [ inside the unclosed { then hides every later nl, until a }
// closes the brace that holds it, which for the unclosed { never comes.
TEST(LexerRecovery, AnUnclosedBraceAtTheModuleLevelIsLeftToTheParser) {
    expect_recovery({.text = "fn a() {\n  x()\nfn b() { }\nfn c() { }\n",
                     .shape = "fn id ( ) { id ( ) NL fn id ( ) { } NL fn id ( ) { }",
                     .breaks = 0,
                     .operations = 13});
    expect_recovery({.text = "fn a() {\n  f(\nfn b() { }\nfn c() { }\n",
                     .shape = "fn id ( ) { id ( fn id ( ) { } fn id ( ) { }",
                     .breaks = 0,
                     .operations = 12});
    // With the rule off the same texts give the same tokens: the rule never acts there.
    for (const std::string_view text : {"fn a() {\n  x()\nfn b() { }\nfn c() { }\n",
                                        "fn a() {\n  f(\nfn b() { }\nfn c() { }\n"}) {
        const Lexed on = lex_with(std::string{text}, true);
        EXPECT_EQ(on.tokens, lex_with(std::string{text}, false).tokens);
    }
}

TEST(LexerRecovery, TheNlSpansTheFirstBreakAndBlankLinesAndCommentsCollapse) {
    constexpr std::string_view kLf = "fn broken(\n\n// c\n/* x\n*/\nfn good() { }";
    expect_recovery(
        {.text = kLf, .shape = "fn id ( NL fn id ( ) { }", .breaks = 1, .operations = 6});
    EXPECT_EQ(lex_with(std::string{kLf}, true).tokens[3], tok(Kind::nl, 10, 11));
    EXPECT_EQ(lex_with(crlf_form(kLf), true).tokens[3], tok(Kind::nl, 10, 12));
    // A block comment that holds the break is the break.
    const Lexed comment = lex_with("fn broken( /* x\n*/ fn good() { }", true);
    EXPECT_EQ(comment.tokens[3], tok(Kind::nl, 15, 16));
    EXPECT_EQ(comment.stats.recovery_breaks, 1U);
}

TEST(LexerRecovery, AByteOrderMarkMovesEveryOffsetByThree) {
    const std::string lf = "fn broken(\nfn good() { }";
    const Lexed plain = lex_with(lf, true);
    const Lexed marked = lex_with("\xEF\xBB\xBF" + lf, true);
    std::vector<Token> moved;
    moved.reserve(plain.tokens.size());
    for (const Token& token : plain.tokens) {
        moved.emplace_back(tok(token.kind, token.begin + 3, token.end + 3));
    }
    EXPECT_EQ(marked.tokens, moved);
    EXPECT_EQ(marked.stats.recovery_breaks, 1U);
    EXPECT_EQ(marked.stats.bracket_operations, plain.stats.bracket_operations);
}

TEST(LexerRecovery, TheOptionDefaultsToOnAndTheCountReachesParseStats) {
    const auto fixture = nex_test::make_fixture("fn broken(\nfn good() { }");
    const nex::LexResult plain = nex::lex(fixture.map, fixture.id).value();
    const nex::LexResult on =
        nex::lex(fixture.map, fixture.id, nex::LexOptions{.recovery = true}).value();
    const nex::LexResult off =
        nex::lex(fixture.map, fixture.id, nex::LexOptions{.recovery = false}).value();
    EXPECT_EQ(plain.tokens, on.tokens);
    EXPECT_EQ(plain.stats.recovery_breaks, 1U);
    EXPECT_EQ(off.stats.recovery_breaks, 0U);
    EXPECT_NE(on.tokens, off.tokens);
    const nex::ParseResult parsed = nex::parse(fixture.map, fixture.id).value();
    EXPECT_EQ(parsed.lex_stats.recovery_breaks, 1U);
    nex_test::expect_valid_tree(fixture.map, fixture.id, parsed);
}

// ----- Token soups: what holds for any input -----

// Words, names, literals, punctuation and the item keywords, which come twice, so the rule is met
// often. Comments and the line breaks are separators, below.
constexpr std::array kSoupPieces{
    "as",       "catch",  "comptime",  "const",  "else",   "enum",   "false",     "fn",
    "for",      "from",   "if",        "impl",   "import", "in",     "interface", "let",
    "match",    "pub",    "return",    "self",   "static", "struct", "throw",     "throws",
    "true",     "type",   "var",       "sizeof", "_",      "a",      "x",         "test",
    "read",     "assert", "1",         "2.5",    "0x1F",   "\"s\"",  "(",         ")",
    "[",        "]",      "{",         "}",      ",",      ":",      ";",         ".",
    "..",       "->",     "=>",        "=",      "+=",     "+",      "-",         "*",
    "/",        "%",      "==",        "!=",     "<",      "<=",     ">",         ">=",
    "!",        "&&",     "||",        "?",      "@",      "|",      "^",         "&",
    "fn",       "pub",    "struct",    "const",  "import", "type",   "@",         "impl",
    "comptime", "enum",   "interface", "(",      "(",      "[",      ",",         "+",
};

// One spelling of every kind of token that a source can spell (every kind but nl and eof): the soup
// pieces below, and the compound assignments that they leave out. Each is lexed, and the kind that
// the lexer gives it is the key, so the table cannot name a kind wrongly.
[[nodiscard]] std::map<Kind, std::string> spelling_of_each_kind() {
    std::map<Kind, std::string> spellings;
    const auto add = [&spellings](std::string_view word) {
        const Lexed lexed = lex_with(std::string{word}, true);
        spellings.try_emplace(lexed.tokens.front().kind, std::string{word});
    };
    for (const std::string_view piece : kSoupPieces) {
        add(piece);
    }
    for (const std::string_view piece : {"-=", "*=", "/=", "%="}) {
        add(piece);
    }
    return spellings;
}

[[nodiscard]] constexpr bool starts_an_item(Kind kind) noexcept {
    switch (kind) {
        case Kind::kw_pub:
        case Kind::kw_fn:
        case Kind::kw_struct:
        case Kind::kw_enum:
        case Kind::kw_interface:
        case Kind::kw_impl:
        case Kind::kw_import:
        case Kind::kw_type:
        case Kind::kw_const:
        case Kind::kw_comptime:
        case Kind::at:
            return true;
        default:
            return false;
    }
}

// An item starter after ( or a continuation token: the break is made, and counted once.
void expect_starter_recovers(std::string_view word) {
    EXPECT_EQ(lex_with(std::format("f(\n{} x", word), true).stats.recovery_breaks, 1U);
    EXPECT_EQ(lex_with(std::format("a +\n{} x", word), true).stats.recovery_breaks, 1U);
}

// Any other kind there: no nl, no counted break.
void expect_non_starter_leaves_the_break(std::string_view word) {
    for (const std::string& text :
         {std::format("f(\n{} x", word), std::format("a +\n{} x", word)}) {
        const Lexed lexed = lex_with(text, true);
        EXPECT_EQ(lexed.stats.recovery_breaks, 0U) << text;
        EXPECT_EQ(std::ranges::count(lexed.tokens, Kind::nl, &Token::kind), 0) << text;
    }
}

// The rule is keyed on the kind of the next token alone: of every kind there is, exactly the eleven
// item starters recover. Each other kind, whatever it is (a keyword, a name, a literal, a bracket,
// an operator, a malformed token), leaves a break inside ( and after a continuation token as the
// five rules have it: no nl, no counted break.
TEST(LexerRecovery, EveryKindOfTokenThatIsNotAnItemStarterLeavesTheBreakAlone) {
    const std::map<Kind, std::string> spellings = spelling_of_each_kind();
    std::size_t checked = 0;
    std::size_t starters = 0;
    for (int value = 0; value <= std::to_underlying(Kind::eof); ++value) {
        const auto kind = static_cast<Kind>(value);
        if (kind == Kind::nl || kind == Kind::eof) {
            continue;
        }
        ASSERT_TRUE(spellings.contains(kind)) << "no spelling for token kind " << value;
        const std::string& word = spellings.at(kind);
        SCOPED_TRACE(word);
        if (starts_an_item(kind)) {
            ++starters;
            expect_starter_recovers(word);
        } else {
            ++checked;
            expect_non_starter_leaves_the_break(word);
        }
    }
    EXPECT_EQ(starters, 11U);
    EXPECT_EQ(checked, 60U);
}

constexpr std::array kSoupSeparators{" ",  " ",    " ",       "\n",         "\n",
                                     "\n", "\n\n", " // c\n", " /* c\n*/ ", " /* c */ "};

[[nodiscard]] std::string random_soup(std::mt19937_64& rng) {
    const std::size_t count = rng() % 41U;
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += kSoupPieces.at(rng() % kSoupPieces.size());
        text += kSoupSeparators.at(rng() % kSoupSeparators.size());
    }
    return text;
}

// Tokens are in ascending order, do not overlap, and lie inside the text, and the last is the eof.
void expect_ordered(std::string_view text, std::span<const Token> tokens) {
    ASSERT_FALSE(tokens.empty());
    EXPECT_EQ(tokens.back().kind, Kind::eof);
    std::uint32_t previous_end = 0;
    for (const Token& token : tokens) {
        EXPECT_GE(token.begin, previous_end) << text;
        EXPECT_GE(token.end, token.begin) << text;
        previous_end = token.end;
    }
    EXPECT_LE(previous_end, text.size());
}

// The nl at index is a real line break, its own bytes, with a line break between the token before
// it and the token after it, and it is next to no other nl.
void expect_one_nl_is_a_real_break(std::string_view text, std::span<const Token> tokens,
                                   std::size_t index) {
    const Token& nl = tokens[index];
    const std::string_view own = text.substr(nl.begin, nl.end - nl.begin);
    EXPECT_TRUE(own == "\n" || own == "\r\n") << text;
    const std::string_view between =
        text.substr(tokens[index - 1].end, tokens[index + 1].begin - tokens[index - 1].end);
    EXPECT_TRUE(between.contains('\n')) << text;
    EXPECT_NE(tokens[index - 1].kind, Kind::nl) << text;
    EXPECT_NE(tokens[index + 1].kind, Kind::nl) << text;
}

// Every nl is a real line break, and none is first or directly before the eof.
void expect_nl_is_a_real_break(std::string_view text, std::span<const Token> tokens) {
    for (std::size_t index = 1; index + 1 < tokens.size(); ++index) {
        if (tokens[index].kind == Kind::nl) {
            expect_one_nl_is_a_real_break(text, tokens, index);
        }
    }
    EXPECT_NE(tokens.front().kind, Kind::nl) << text;
    if (tokens.size() >= 2) {
        EXPECT_NE(tokens[tokens.size() - 2].kind, Kind::nl) << text;
    }
}

[[nodiscard]] std::vector<Token> without_nl(std::span<const Token> tokens) {
    std::vector<Token> kept;
    std::ranges::copy_if(tokens, std::back_inserter(kept),
                         [](const Token& token) { return token.kind != Kind::nl; });
    return kept;
}

// True when every token of the rule-off lex is, in order, a token of the rule-on lex, and every
// other token of the rule-on lex is an nl.
[[nodiscard]] bool only_nl_tokens_were_added(std::span<const Token> off,
                                             std::span<const Token> on) {
    std::size_t next = 0;
    for (const Token& token : on) {
        if (next < off.size() && token == off[next]) {
            ++next;
        } else if (token.kind != Kind::nl) {
            return false;
        }
    }
    return next == off.size();
}

// True when the tokens hold a match keyword.
[[nodiscard]] bool has_match(std::span<const Token> tokens) {
    return std::ranges::any_of(tokens,
                               [](const Token& token) { return token.kind == Kind::kw_match; });
}

// The counters of the rule on and off: the rule is off with the option off, it acts at most once
// for each line break, and it reads the same bytes. Where it did not act, nothing differs.
void expect_counters_relation(std::string_view text, const Lexed& on, const Lexed& off) {
    EXPECT_EQ(off.stats.recovery_breaks, 0U) << text;
    EXPECT_LE(on.stats.recovery_breaks, static_cast<std::uint64_t>(std::ranges::count(text, '\n')))
        << text;
    EXPECT_EQ(on.stats.bytes_examined, off.stats.bytes_examined) << text;
    if (on.stats.recovery_breaks == 0) {
        EXPECT_EQ(on.stats.bracket_operations, off.stats.bracket_operations) << text;
    }
}

// The tokens of the rule on and off: no token that is not an nl is changed, and where the rule did
// not act the streams are the same (so streams that differ mean that it acted).
void expect_tokens_relation(std::string_view text, const Lexed& on, const Lexed& off) {
    EXPECT_EQ(without_nl(on.tokens), without_nl(off.tokens)) << text;
    if (on.stats.recovery_breaks == 0) {
        EXPECT_EQ(on.tokens, off.tokens) << text;
    }
}

// A match head that is forgotten changes later claims, and so later nl tokens either way. With no
// match keyword in the input, the rule only adds nl tokens.
void expect_only_nl_added(std::string_view text, const Lexed& on, const Lexed& off) {
    if (!has_match(on.tokens)) {
        EXPECT_TRUE(only_nl_tokens_were_added(off.tokens, on.tokens)) << text;
    }
}

struct SoupCounts {
    std::size_t acted = 0;
    std::size_t idle = 0;
};

void check_soup(std::string_view text, SoupCounts& counts) {
    const Lexed on = lex_with(std::string{text}, true);
    const Lexed off = lex_with(std::string{text}, false);
    expect_ordered(text, on.tokens);
    expect_ordered(text, off.tokens);
    expect_nl_is_a_real_break(text, on.tokens);
    expect_counters_relation(text, on, off);
    expect_tokens_relation(text, on, off);
    expect_only_nl_added(text, on, off);
    if (on.stats.recovery_breaks > 0) {
        ++counts.acted;
    } else {
        ++counts.idle;
    }
    // Pops never outnumber pushes, rule R included.
    const auto openers =
        static_cast<std::uint64_t>(std::ranges::count_if(on.tokens, [](const Token& token) {
            return token.kind == Kind::l_paren || token.kind == Kind::l_bracket ||
                   token.kind == Kind::l_brace;
        }));
    EXPECT_LE(on.stats.bracket_operations, 2 * openers) << text;
    // CR LF form: the same tokens at moved offsets, the same counters.
    const Lexed crlf = lex_with(crlf_form(text), true);
    EXPECT_EQ(crlf.tokens, crlf_tokens(text, on.tokens)) << text;
    EXPECT_EQ(crlf.stats.recovery_breaks, on.stats.recovery_breaks) << text;
}

TEST(LexerRecoverySoup, SeededSoupsTerminateAndTheRuleOnlyMovesNlTokens) {
    std::seed_seq seed{0x72756CU, 0x655232U};
    std::mt19937_64 rng{seed};
    SoupCounts counts;
    for (int round = 0; round < 5000; ++round) {
        check_soup(random_soup(rng), counts);
    }
    // The generator reaches the rule, and it leaves many inputs alone.
    EXPECT_GT(counts.acted, 500U);
    EXPECT_GT(counts.idle, 500U);
}

}  // namespace
