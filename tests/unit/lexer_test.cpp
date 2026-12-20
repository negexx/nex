// The lexer, step by step through the lexical grammar of docs/language/reference.md: names,
// keywords, punctuation with longest match, comments, the byte order mark, numbers, strings,
// character quotes and the malformed tokens of each. The ill-formed UTF-8 position is checked
// against first_invalid_utf8 as an oracle, in comments, in code and in strings. The last part
// tests the nl token and the bracket stack (newlines and statement continuation, ADR 0005): each
// rule in LF and CR LF form, every case of the ADR's verification list, the stack's treatment of
// a closer that does not match, and linear time on deep and long inputs.
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
#include "repo_root.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex::Token;
using nex::TokenKind;
using Kind = TokenKind;

constexpr std::string_view kInvalidUtf8Message = "invalid UTF-8 byte sequence";

[[nodiscard]] constexpr Token tok(TokenKind kind, std::uint32_t begin, std::uint32_t end) {
    return Token{.kind = kind, .begin = begin, .end = end};
}

// Every token but the last is non-empty, ends no later than the next one begins, and lies inside
// the text. The last token is eof, which lex_text checks.
void expect_token_extents(std::span<const Token> tokens, std::size_t size) {
    const auto text_end = static_cast<std::uint32_t>(size);
    for (std::size_t index = 0; index + 1 < tokens.size(); ++index) {
        const Token& token = tokens[index];
        EXPECT_LT(token.begin, token.end);
        EXPECT_LE(token.end, tokens[index + 1].begin);
        EXPECT_LE(token.end, text_end);
    }
}

// What holds for every nl token of every file: none is first, none is followed by another nl, and
// none is directly before eof. A rule of the reference, not of one input.
void expect_nl_neighbours(std::span<const Token> tokens, std::size_t index) {
    EXPECT_GT(index, 0U) << "an nl is the first token";
    ASSERT_LT(index + 1, tokens.size());
    EXPECT_NE(tokens[index + 1].kind, TokenKind::nl) << "an nl follows an nl";
    EXPECT_NE(tokens[index + 1].kind, TokenKind::eof) << "an nl is directly before eof";
}

void expect_nl_placement(std::span<const Token> tokens) {
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        if (tokens[index].kind == TokenKind::nl) {
            expect_nl_neighbours(tokens, index);
        }
    }
}

// Lexes text, and checks what holds for every file: the result names the file, the tokens end
// with exactly one eof token, an empty range at the end of the text, the other tokens have
// the extents that expect_token_extents describes, and the nl tokens are placed as
// expect_nl_placement says.
[[nodiscard]] nex::LexResult lex_text(std::string text) {
    const std::size_t size = text.size();
    const auto fixture = nex_test::make_fixture(std::move(text));
    nex::LexResult result = nex::lex(fixture.map, fixture.id,
                                     nex::LexOptions{.max_diagnostics = nex::kNoDiagnosticLimit})
                                .value();
    EXPECT_EQ(result.file, fixture.id);
    EXPECT_EQ(std::ranges::count(result.tokens, TokenKind::eof, &Token::kind), 1);
    if (!result.tokens.empty()) {
        const auto end = static_cast<std::uint32_t>(size);
        EXPECT_EQ(result.tokens.back(), tok(TokenKind::eof, end, end));
    }
    expect_token_extents(result.tokens, size);
    expect_nl_placement(result.tokens);
    return result;
}

// The tokens of text without the final eof.
[[nodiscard]] std::vector<Token> tokens_of(std::string text) {
    nex::LexResult result = lex_text(std::move(text));
    if (!result.tokens.empty()) {
        result.tokens.pop_back();
    }
    return std::move(result.tokens);
}

void expect_tokens(std::string_view text, std::span<const Token> expected) {
    SCOPED_TRACE(std::string{text});
    EXPECT_EQ(tokens_of(std::string{text}), std::vector<Token>(expected.begin(), expected.end()));
}

[[nodiscard]] nex::Span span_of(const nex::Diagnostic& diagnostic) {
    return std::get<nex::Span>(diagnostic.primary);
}

struct Spelling {
    std::string_view text;
    TokenKind kind;
};

[[nodiscard]] constexpr Spelling spelling(std::string_view text, TokenKind kind) noexcept {
    return Spelling{.text = text, .kind = kind};
}

constexpr std::array kPunctuation{
    spelling("(", TokenKind::l_paren),
    spelling(")", TokenKind::r_paren),
    spelling("[", TokenKind::l_bracket),
    spelling("]", TokenKind::r_bracket),
    spelling("{", TokenKind::l_brace),
    spelling("}", TokenKind::r_brace),
    spelling(",", TokenKind::comma),
    spelling(":", TokenKind::colon),
    spelling(";", TokenKind::semicolon),
    spelling(".", TokenKind::dot),
    spelling("..", TokenKind::dot_dot),
    spelling("->", TokenKind::arrow),
    spelling("=>", TokenKind::fat_arrow),
    spelling("=", TokenKind::equal),
    spelling("+=", TokenKind::plus_equal),
    spelling("-=", TokenKind::minus_equal),
    spelling("*=", TokenKind::star_equal),
    spelling("/=", TokenKind::slash_equal),
    spelling("%=", TokenKind::percent_equal),
    spelling("+", TokenKind::plus),
    spelling("-", TokenKind::minus),
    spelling("*", TokenKind::star),
    spelling("/", TokenKind::slash),
    spelling("%", TokenKind::percent),
    spelling("==", TokenKind::equal_equal),
    spelling("!=", TokenKind::bang_equal),
    spelling("<", TokenKind::less),
    spelling("<=", TokenKind::less_equal),
    spelling(">", TokenKind::greater),
    spelling(">=", TokenKind::greater_equal),
    spelling("!", TokenKind::bang),
    spelling("&&", TokenKind::amp_amp),
    spelling("||", TokenKind::pipe_pipe),
    spelling("?", TokenKind::question),
    spelling("@", TokenKind::at),
    spelling("|", TokenKind::pipe),
    spelling("^", TokenKind::caret),
};

// The keywords of the reference, in its order.
constexpr std::array kKeywords{
    spelling("as", TokenKind::kw_as),
    spelling("catch", TokenKind::kw_catch),
    spelling("comptime", TokenKind::kw_comptime),
    spelling("const", TokenKind::kw_const),
    spelling("else", TokenKind::kw_else),
    spelling("enum", TokenKind::kw_enum),
    spelling("false", TokenKind::kw_false),
    spelling("fn", TokenKind::kw_fn),
    spelling("for", TokenKind::kw_for),
    spelling("from", TokenKind::kw_from),
    spelling("if", TokenKind::kw_if),
    spelling("impl", TokenKind::kw_impl),
    spelling("import", TokenKind::kw_import),
    spelling("in", TokenKind::kw_in),
    spelling("interface", TokenKind::kw_interface),
    spelling("let", TokenKind::kw_let),
    spelling("match", TokenKind::kw_match),
    spelling("pub", TokenKind::kw_pub),
    spelling("return", TokenKind::kw_return),
    spelling("self", TokenKind::kw_self),
    spelling("static", TokenKind::kw_static),
    spelling("struct", TokenKind::kw_struct),
    spelling("throw", TokenKind::kw_throw),
    spelling("throws", TokenKind::kw_throws),
    spelling("true", TokenKind::kw_true),
    spelling("type", TokenKind::kw_type),
    spelling("var", TokenKind::kw_var),
};

constexpr std::array kReservedWords{
    "alignof", "async",    "await",  "dyn",    "init",   "meta",
    "nameof",  "offsetof", "sizeof", "typeof", "unsafe", "where",
};

static_assert(sizeof(Token) == 12);
static_assert(kPunctuation.size() == 37);
static_assert(kKeywords.size() == 27);
static_assert(kReservedWords.size() == 12);

TEST(Lexer, EmptyFileHasOnlyEof) { expect_tokens("", {}); }

TEST(Lexer, EachPunctuationTokenIsOneToken) {
    for (const auto& [text, kind] : kPunctuation) {
        const auto size = static_cast<std::uint32_t>(text.size());
        expect_tokens(text, std::array{tok(kind, 0, size)});
        // Surrounded by spaces and by names.
        expect_tokens(std::string{" "} + std::string{text} + " ",
                      std::array{tok(kind, 1, 1 + size)});
        expect_tokens("a" + std::string{text} + "b",
                      std::array{tok(TokenKind::ident, 0, 1), tok(kind, 1, 1 + size),
                                 tok(TokenKind::ident, 1 + size, 2 + size)});
    }
}

TEST(Lexer, LongestMatchWins) {
    expect_tokens("..", std::array{tok(TokenKind::dot_dot, 0, 2)});
    // "..." is not a token: it is ".." then ".".
    expect_tokens("...", std::array{tok(TokenKind::dot_dot, 0, 2), tok(TokenKind::dot, 2, 3)});
    expect_tokens("....", std::array{tok(TokenKind::dot_dot, 0, 2), tok(TokenKind::dot_dot, 2, 4)});
    expect_tokens("a..b", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::dot_dot, 1, 3),
                                     tok(TokenKind::ident, 3, 4)});
    // There is no shift or arrow-like token beyond the table.
    expect_tokens(">>", std::array{tok(TokenKind::greater, 0, 1), tok(TokenKind::greater, 1, 2)});
    expect_tokens("<-", std::array{tok(TokenKind::less, 0, 1), tok(TokenKind::minus, 1, 2)});
    expect_tokens("-=>",
                  std::array{tok(TokenKind::minus_equal, 0, 2), tok(TokenKind::greater, 2, 3)});
    expect_tokens("==>",
                  std::array{tok(TokenKind::equal_equal, 0, 2), tok(TokenKind::greater, 2, 3)});
    expect_tokens("=>=", std::array{tok(TokenKind::fat_arrow, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("===",
                  std::array{tok(TokenKind::equal_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("!==", std::array{tok(TokenKind::bang_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("<==", std::array{tok(TokenKind::less_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens(">==",
                  std::array{tok(TokenKind::greater_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("|||", std::array{tok(TokenKind::pipe_pipe, 0, 2), tok(TokenKind::pipe, 2, 3)});
    expect_tokens("&&&", std::array{tok(TokenKind::amp_amp, 0, 2), tok(TokenKind::error, 2, 3)});
    expect_tokens("->>", std::array{tok(TokenKind::arrow, 0, 2), tok(TokenKind::greater, 2, 3)});
    expect_tokens("=>>",
                  std::array{tok(TokenKind::fat_arrow, 0, 2), tok(TokenKind::greater, 2, 3)});
}

TEST(Lexer, EveryKeywordIsItsOwnKind) {
    for (const auto& [text, kind] : kKeywords) {
        const auto size = static_cast<std::uint32_t>(text.size());
        expect_tokens(text, std::array{tok(kind, 0, size)});
        // A longer name is a name, and a different case is a name.
        expect_tokens(std::string{text} + "x", std::array{tok(TokenKind::ident, 0, size + 1)});
        expect_tokens(std::string{text} + "_", std::array{tok(TokenKind::ident, 0, size + 1)});
        expect_tokens(std::string{text} + "1", std::array{tok(TokenKind::ident, 0, size + 1)});
        expect_tokens("x" + std::string{text}, std::array{tok(TokenKind::ident, 0, size + 1)});
        std::string upper{text};
        upper.front() = static_cast<char>(upper.front() - 'a' + 'A');
        expect_tokens(upper, std::array{tok(TokenKind::ident, 0, size)});
    }
}

TEST(Lexer, EveryReservedWordIsReserved) {
    for (const std::string_view text : kReservedWords) {
        const auto size = static_cast<std::uint32_t>(text.size());
        expect_tokens(text, std::array{tok(TokenKind::reserved_word, 0, size)});
        expect_tokens(std::string{text} + "s", std::array{tok(TokenKind::ident, 0, size + 1)});
        expect_tokens("_" + std::string{text}, std::array{tok(TokenKind::ident, 0, size + 1)});
    }
}

TEST(Lexer, ContextualWordsAreOrdinaryNames) {
    expect_tokens("read edit take test assert",
                  std::array{tok(TokenKind::ident, 0, 4), tok(TokenKind::ident, 5, 9),
                             tok(TokenKind::ident, 10, 14), tok(TokenKind::ident, 15, 19),
                             tok(TokenKind::ident, 20, 26)});
    // Words that no document defines as forms or types are names too.
    for (const std::string_view text :
         {"while", "loop", "break", "continue", "u8", "Option", "usize"}) {
        expect_tokens(
            text, std::array{tok(TokenKind::ident, 0, static_cast<std::uint32_t>(text.size()))});
    }
    expect_tokens("option.take()",
                  std::array{tok(TokenKind::ident, 0, 6), tok(TokenKind::dot, 6, 7),
                             tok(TokenKind::ident, 7, 11), tok(TokenKind::l_paren, 11, 12),
                             tok(TokenKind::r_paren, 12, 13)});
}

TEST(Lexer, NamesAreAsciiLettersDigitsAndUnderscores) {
    expect_tokens("a", std::array{tok(TokenKind::ident, 0, 1)});
    expect_tokens("user_id", std::array{tok(TokenKind::ident, 0, 7)});
    expect_tokens("Point2D", std::array{tok(TokenKind::ident, 0, 7)});
    expect_tokens("Z9_z", std::array{tok(TokenKind::ident, 0, 4)});
    expect_tokens("a b", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 2, 3)});
    expect_tokens("a\tb", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 2, 3)});
}

TEST(Lexer, ANameOfAnyLengthThatIsNoWordIsAName) {
    // Shorter than, as long as and longer than every word (the longest has nine bytes), and names
    // that differ from a word only in the last byte.
    for (std::uint32_t length = 1; length <= 64; ++length) {
        expect_tokens(std::string(length, 'q'), std::array{tok(TokenKind::ident, 0, length)});
    }
    for (const auto& [text, kind] : kKeywords) {
        std::string changed{text};
        changed.back() = 'q';
        const auto size = static_cast<std::uint32_t>(changed.size());
        expect_tokens(changed, std::array{tok(TokenKind::ident, 0, size)});
    }
    for (const std::string_view text : kReservedWords) {
        std::string changed{text};
        changed.back() = 'q';
        const auto size = static_cast<std::uint32_t>(changed.size());
        expect_tokens(changed, std::array{tok(TokenKind::ident, 0, size)});
    }
}

TEST(Lexer, LoneUnderscoreIsATokenAndOtherUnderscoreNamesAreNames) {
    expect_tokens("_", std::array{tok(TokenKind::underscore, 0, 1)});
    expect_tokens("_x", std::array{tok(TokenKind::ident, 0, 2)});
    expect_tokens("__", std::array{tok(TokenKind::ident, 0, 2)});
    expect_tokens("___", std::array{tok(TokenKind::ident, 0, 3)});
    expect_tokens("_1", std::array{tok(TokenKind::ident, 0, 2)});
    expect_tokens("_ _",
                  std::array{tok(TokenKind::underscore, 0, 1), tok(TokenKind::underscore, 2, 3)});
    expect_tokens("_,_", std::array{tok(TokenKind::underscore, 0, 1), tok(TokenKind::comma, 1, 2),
                                    tok(TokenKind::underscore, 2, 3)});
}

TEST(Lexer, ByteOrderMarkAtTheStartIsSkippedAndOffsetsCountIt) {
    expect_tokens("\xEF\xBB\xBF"
                  "ab",
                  std::array{tok(TokenKind::ident, 3, 5)});
    expect_tokens("\xEF\xBB\xBF", {});
    expect_tokens("\xEF\xBB\xBF // c\n"
                  "x",
                  std::array{tok(TokenKind::ident, 9, 10)});
    EXPECT_TRUE(lex_text("\xEF\xBB\xBF"
                         "a")
                    .diagnostics.empty());
}

TEST(Lexer, ByteOrderMarkAnywhereElseIsAnError) {
    const auto after_name = lex_text("a\xEF\xBB\xBF");
    ASSERT_EQ(after_name.diagnostics.size(), 1U);
    EXPECT_EQ(after_name.diagnostics.front().code, nex::codes::kMalformedToken);
    EXPECT_EQ(span_of(after_name.diagnostics.front()).begin, 1U);
    const auto doubled = lex_text("\xEF\xBB\xBF\xEF\xBB\xBF");
    ASSERT_EQ(doubled.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(doubled.diagnostics.front()).begin, 3U);
    // In a comment it is just a character.
    EXPECT_TRUE(lex_text("// \xEF\xBB\xBF").diagnostics.empty());
}

TEST(Lexer, LineAndDocCommentsAreSkipped) {
    // The line break after a comment is the nl, and the comment is not part of it.
    expect_tokens("a // note\nb", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::nl, 9, 10),
                                             tok(TokenKind::ident, 10, 11)});
    expect_tokens("a // note\r\nb",
                  std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::nl, 9, 11),
                             tok(TokenKind::ident, 11, 12)});
    expect_tokens("a /// doc\nb", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::nl, 9, 10),
                                             tok(TokenKind::ident, 10, 11)});
    // A //! line is an ordinary line comment.
    expect_tokens("//! expect: pass\nx", std::array{tok(TokenKind::ident, 17, 18)});
    // A comment at the end of the file with no line break.
    expect_tokens("a // end", std::array{tok(TokenKind::ident, 0, 1)});
    expect_tokens("//", {});
    expect_tokens("///", {});
    // A comment hides punctuation, and strings are not lexed inside it.
    expect_tokens("// ( ) \" ' &", {});
    // A division is not a comment.
    expect_tokens("a / b", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::slash, 2, 3),
                                      tok(TokenKind::ident, 4, 5)});
    expect_tokens("a /= b",
                  std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::slash_equal, 2, 4),
                             tok(TokenKind::ident, 5, 6)});
}

TEST(Lexer, BlockCommentsNest) {
    expect_tokens("a /* x */ b",
                  std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 10, 11)});
    expect_tokens("/* outer /* nested */ still a comment */x",
                  std::array{tok(TokenKind::ident, 40, 41)});
    expect_tokens("/**/x", std::array{tok(TokenKind::ident, 4, 5)});
    expect_tokens("/***/x", std::array{tok(TokenKind::ident, 5, 6)});
    expect_tokens("/* a\nb\r\nc */x", std::array{tok(TokenKind::ident, 12, 13)});
    expect_tokens("/* // line */x", std::array{tok(TokenKind::ident, 13, 14)});
    expect_tokens("// /* not a block\nx", std::array{tok(TokenKind::ident, 18, 19)});
    expect_tokens("/* /* */ */ /* */", {});
    // "/*/" opens a comment, and the slash does not close it.
    expect_tokens("/*/ x */y", std::array{tok(TokenKind::ident, 8, 9)});
    EXPECT_TRUE(lex_text("/* outer /* nested */ still a comment */").diagnostics.empty());
}

TEST(Lexer, ALineBreakBetweenTokensIsOneNlThatSpansTheBreak) {
    expect_tokens("a\nb", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::nl, 1, 2),
                                     tok(TokenKind::ident, 2, 3)});
    expect_tokens("a\r\nb", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::nl, 1, 3),
                                       tok(TokenKind::ident, 3, 4)});
    EXPECT_TRUE(lex_text("a\r\nb\n").diagnostics.empty());
}

TEST(Lexer, ALoneCarriageReturnEndsALineComment) {
    // "// a" is the comment. The CR with no LF after it is its own error, then lexing goes on.
    const auto result = lex_text("// a\rb");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(result.diagnostics.front().code, nex::codes::kMalformedToken);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 4U);
    EXPECT_EQ(span_of(result.diagnostics.front()).end, 5U);
    expect_tokens("// a\rb", std::array{tok(TokenKind::error, 4, 5), tok(TokenKind::ident, 5, 6)});
}

TEST(Lexer, ALoneCarriageReturnInABlockCommentIsCommentText) {
    // The reference's block_char is any scalar value that does not begin "/*" or "*/", and a CR
    // with no LF is not a line break. It is content: no diagnostic, no token.
    EXPECT_TRUE(lex_text("/* a\rb */x").diagnostics.empty());
    expect_tokens("/* a\rb */x", std::array{tok(TokenKind::ident, 9, 10)});
    expect_tokens("/*\r*/x", std::array{tok(TokenKind::ident, 5, 6)});
}

// One malformed input, the range of its diagnostic, and the range of its one error token.
struct Malformed {
    std::string_view name;
    std::string_view text;
    std::uint32_t diagnostic_begin;
    std::uint32_t diagnostic_end;
    std::uint32_t token_begin;
    std::uint32_t token_end;
};

[[nodiscard]] Malformed malformed_row(std::string_view name, std::string_view text,
                                      std::uint32_t diagnostic_begin, std::uint32_t diagnostic_end,
                                      std::uint32_t token_begin, std::uint32_t token_end) {
    return Malformed{.name = name,
                     .text = text,
                     .diagnostic_begin = diagnostic_begin,
                     .diagnostic_end = diagnostic_end,
                     .token_begin = token_begin,
                     .token_end = token_end};
}

void expect_malformed_span(const Malformed& row, const nex::Diagnostic& diagnostic,
                           nex::FileId file) {
    EXPECT_EQ(span_of(diagnostic).file, file);
    EXPECT_EQ(span_of(diagnostic).begin, row.diagnostic_begin);
    EXPECT_EQ(span_of(diagnostic).end, row.diagnostic_end);
}

void expect_malformed_diagnostic(const Malformed& row, const nex::LexResult& result) {
    ASSERT_EQ(result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::codes::kMalformedToken);
    EXPECT_EQ(diagnostic.severity, nex::Severity::error);
    EXPECT_FALSE(diagnostic.message.empty());
    expect_malformed_span(row, diagnostic, result.file);
}

void expect_one_malformed_token(const Malformed& row) {
    SCOPED_TRACE(row.name);
    const nex::LexResult result = lex_text(std::string{row.text});
    expect_malformed_diagnostic(row, result);
    EXPECT_EQ(std::ranges::count(result.tokens, TokenKind::error, &Token::kind), 1);
    const Token expected = tok(TokenKind::error, row.token_begin, row.token_end);
    // A lambda, not find(range, value): the MSVC library's vectorized find does not take a 12-byte
    // element.
    EXPECT_TRUE(std::ranges::any_of(result.tokens,
                                    [&expected](const Token& token) { return token == expected; }));
}

TEST(Lexer, EachMalformedCaseHasItsCodeAndPosition) {
    const std::array rows{
        // Unterminated block comment: at the opening "/*", the token runs to the end.
        malformed_row("unterminated block comment", "a /* x", 2, 4, 2, 6),
        malformed_row("unterminated at the start", "/* x", 0, 2, 0, 4),
        malformed_row("only the opening", "/*", 0, 2, 0, 2),
        malformed_row("the outer comment is the open one", "/* /* */", 0, 2, 0, 8),
        malformed_row("after a closed comment", "/* a */ /* b", 8, 10, 8, 12),
        // A CR with no LF.
        malformed_row("lone CR", "a\rb", 1, 2, 1, 2),
        malformed_row("CR at the end", "a\r", 1, 2, 1, 2),
        malformed_row("CR before CR LF", "\r\r\n", 0, 1, 0, 1),
        // Control characters.
        malformed_row("NUL", std::string_view{"a\0b", 3}, 1, 2, 1, 2),
        malformed_row("SOH", "\x01", 0, 1, 0, 1),
        malformed_row("vertical tab", "a\x0B", 1, 2, 1, 2),
        malformed_row("form feed", "\x0C", 0, 1, 0, 1),
        malformed_row("unit separator", "ab\x1F", 2, 3, 2, 3),
        malformed_row("DEL", "a\x7F", 1, 2, 1, 2),
        // A non-ASCII character outside a comment or string: the diagnostic and the token cover it.
        malformed_row("e acute", "a \xC3\xA9", 2, 4, 2, 4),
        malformed_row("identifiers are ASCII", "let \xC3\xA9 = x", 4, 6, 4, 6),
        malformed_row("euro sign", "\xE2\x82\xAC", 0, 3, 0, 3),
        malformed_row("emoji", "x\xF0\x9F\x98\x80", 1, 5, 1, 5),
        malformed_row("no-break space", "\xC2\xA0", 0, 2, 0, 2),
        malformed_row("byte order mark after a name", "a\xEF\xBB\xBF", 1, 4, 1, 4),
        malformed_row("second byte order mark", "\xEF\xBB\xBF\xEF\xBB\xBF", 3, 6, 3, 6),
        // Characters that start no token.
        malformed_row("ampersand", "&", 0, 1, 0, 1),
        malformed_row("ampersand between names", "a & b", 2, 3, 2, 3),
        malformed_row("number sign", "#", 0, 1, 0, 1),
        malformed_row("dollar", "a$", 1, 2, 1, 2),
        malformed_row("tilde", "~", 0, 1, 0, 1),
        malformed_row("backtick", "`", 0, 1, 0, 1),
        // Ill-formed UTF-8 outside a comment: one byte, at the lead byte.
        malformed_row("stray continuation", "a\x80", 1, 2, 1, 2),
        malformed_row("overlong lead", "\xC0", 0, 1, 0, 1),
        malformed_row("lead with no tail at the end", "ab\xE2", 2, 3, 2, 3),
        malformed_row("byte above F4", "\xFF", 0, 1, 0, 1),
    };
    for (const Malformed& row : rows) {
        expect_one_malformed_token(row);
    }
}

TEST(Lexer, EveryControlCharacterButTabLineFeedAndCarriageReturnIsAnError) {
    for (int value = 0; value < 0x20; ++value) {
        if (value == '\t' || value == '\n' || value == '\r') {
            continue;
        }
        const std::string text{static_cast<char>(value)};
        const auto position = static_cast<std::uint32_t>(0);
        expect_one_malformed_token(Malformed{.name = "control character",
                                             .text = text,
                                             .diagnostic_begin = position,
                                             .diagnostic_end = position + 1,
                                             .token_begin = position,
                                             .token_end = position + 1});
    }
}

TEST(Lexer, LexingContinuesAfterAnError) {
    expect_tokens("a & b", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::error, 2, 3),
                                      tok(TokenKind::ident, 4, 5)});
    expect_tokens("a\rb", std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::error, 1, 2),
                                     tok(TokenKind::ident, 2, 3)});
    expect_tokens("a\xC3\xA9"
                  "b",
                  std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::error, 1, 3),
                             tok(TokenKind::ident, 3, 4)});
    // Every lexical error is reported, however many there are.
    const auto result = lex_text("& # $ ~ `");
    EXPECT_EQ(result.diagnostics.size(), 5U);
    EXPECT_EQ(std::ranges::count(result.tokens, TokenKind::error, &Token::kind), 5);
}

TEST(Lexer, OnlyTheFirstIllFormedSequenceOfAFileGetsADiagnostic) {
    // Three bad bytes: three error tokens, one diagnostic, at the first.
    const auto result = lex_text("x \x80 \xFF \xC0");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::codes::kMalformedToken);
    EXPECT_EQ(diagnostic.message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(diagnostic).begin, 2U);
    EXPECT_EQ(span_of(diagnostic).end, 3U);
    EXPECT_EQ(std::ranges::count(result.tokens, TokenKind::error, &Token::kind), 3);
    // Another kind of lexical error after it is still reported.
    const auto mixed = lex_text("\x80 &");
    ASSERT_EQ(mixed.diagnostics.size(), 2U);
    EXPECT_EQ(mixed.diagnostics.front().message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(mixed.diagnostics.back()).begin, 2U);
}

TEST(Lexer, EachByteOfAnIllFormedSequenceIsItsOwnErrorToken) {
    // E2 82 is a truncated three-byte sequence. The lead byte is ill-formed, and the stray 82 after
    // it is ill-formed too.
    EXPECT_EQ(tokens_of("\xE2\x82"),
              (std::vector{tok(TokenKind::error, 0, 1), tok(TokenKind::error, 1, 2)}));
    const auto result = lex_text("\xE2\x82");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 0U);
    EXPECT_EQ(span_of(result.diagnostics.front()).end, 1U);
}

TEST(Lexer, IllFormedUtf8InACommentIsReportedAndMakesNoToken) {
    const auto line = lex_text("// \xC3(");
    ASSERT_EQ(line.diagnostics.size(), 1U);
    EXPECT_EQ(line.diagnostics.front().message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(line.diagnostics.front()).begin, 3U);
    EXPECT_EQ(span_of(line.diagnostics.front()).end, 4U);
    EXPECT_EQ(line.tokens.size(), 1U);  // only eof

    const auto block = lex_text("/* \xFF */ a");
    ASSERT_EQ(block.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(block.diagnostics.front()).begin, 3U);
    EXPECT_EQ(block.tokens.size(), 2U);

    // Only the first one of the file, across a comment and code.
    const auto two = lex_text("// \x80\n\x80");
    ASSERT_EQ(two.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(two.diagnostics.front()).begin, 3U);
}

TEST(Lexer, WellFormedNonAsciiInACommentIsFine) {
    EXPECT_TRUE(lex_text("// caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80").diagnostics.empty());
    EXPECT_TRUE(lex_text("/* \xC3\xA9 */").diagnostics.empty());
}

TEST(Lexer, AnIllFormedByteInACommentConsumesExactlyOneByte) {
    // The lead byte E2 is ill-formed before an LF, and the LF still ends the line comment.
    const auto line = lex_text("// \xE2\nx");
    ASSERT_EQ(line.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(line.diagnostics.front()).begin, 3U);
    expect_tokens("// \xE2\nx", std::array{tok(TokenKind::ident, 5, 6)});
    // The same before the "*/" that closes a block comment.
    const auto block = lex_text("/* \xE2*/x");
    ASSERT_EQ(block.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(block.diagnostics.front()).begin, 3U);
    expect_tokens("/* \xE2*/x", std::array{tok(TokenKind::ident, 6, 7)});
}

TEST(Lexer, DiagnosticsAreInTheOrderTheLexerFoundThem) {
    // A lexer detail, not a promise: an unterminated block comment is reported when the end of the
    // file is reached, so after the ill-formed byte that it holds. parse sorts the diagnostics.
    const auto result = lex_text("/* \x80");
    ASSERT_EQ(result.diagnostics.size(), 2U);
    EXPECT_EQ(result.diagnostics.front().message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 3U);
    EXPECT_EQ(span_of(result.diagnostics.back()).begin, 0U);
}

// The begin and end offsets of every invalid-UTF-8 diagnostic of a result.
[[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>>
invalid_utf8_ranges(const nex::LexResult& result) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    for (const nex::Diagnostic& diagnostic : result.diagnostics) {
        if (diagnostic.message == kInvalidUtf8Message) {
            ranges.emplace_back(span_of(diagnostic).begin, span_of(diagnostic).end);
        }
    }
    return ranges;
}

[[nodiscard]] std::string hex(std::string_view bytes) {
    constexpr std::string_view kDigits{"0123456789ABCDEF"};
    std::string out;
    for (const char byte : bytes) {
        const auto value = static_cast<std::uint8_t>(byte);
        out += kDigits[static_cast<std::size_t>(value >> 4U)];
        out += kDigits[static_cast<std::size_t>(value & 0xFU)];
        out += ' ';
    }
    return out;
}

// Lexes before + body + after. The lexer's invalid UTF-8 diagnostic is where first_invalid_utf8
// says the first ill-formed sequence of body is, one byte long, and there is none when it says the
// body is well-formed.
void expect_agrees_in_context(std::string_view before, std::string_view body,
                              std::string_view after) {
    std::string text{before};
    text += body;
    text += after;
    const nex::LexResult result = lex_text(std::move(text));
    const std::optional<std::size_t> first = nex::first_invalid_utf8(body);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> expected;
    if (first) {
        const auto begin = static_cast<std::uint32_t>(before.size() + *first);
        expected.emplace_back(begin, begin + 1);
    }
    EXPECT_EQ(invalid_utf8_ranges(result), expected)
        << "context: " << before << "..." << after << " body: " << hex(body);
}

// body is checked in a line comment, in code (after a space), in a block comment, where the lexer
// reads the same bytes by different paths, in a string literal, after an unknown escape (the
// string's own problem, which must not hide the byte), and in a character literal. A line break in
// the body ends the line comment and leaves a string unterminated, and what follows it is read as
// code. A string body with a quote or backslash, and a quote body with a quote, would end the
// literal early, so those bodies are not wrapped.
void expect_agrees_with_the_oracle(std::string_view body) {
    expect_agrees_in_context("//", body, "");
    expect_agrees_in_context(" ", body, "");
    expect_agrees_in_context("/*", body, "*/");
    if (!body.contains('"') && !body.contains('\\')) {
        expect_agrees_in_context("\"", body, "\"");
        expect_agrees_in_context("\"\\q", body, "\"");
    }
    if (!body.contains('\'')) {
        expect_agrees_in_context("'", body, "'");
    }
}

TEST(Lexer, UtfOracleEveryOneByteInput) {
    for (int first = 0; first < 256; ++first) {
        const std::string body{static_cast<char>(first)};
        expect_agrees_with_the_oracle(body);
    }
}

TEST(Lexer, UtfOracleEveryTwoByteInput) {
    for (int first = 0; first < 256; ++first) {
        for (int second = 0; second < 256; ++second) {
            const std::string body{static_cast<char>(first), static_cast<char>(second)};
            expect_agrees_with_the_oracle(body);
        }
    }
}

TEST(Lexer, UtfOracleSeededRandomInputs) {
    // Half of the bytes come from the ones that matter to UTF-8: lead bytes, bounds of the second
    // byte, continuation bytes, and plain ASCII. The rest are uniform.
    constexpr std::array<std::uint8_t, 18> kInteresting{0x41, 0x7F, 0x80, 0x8F, 0x90, 0x9F,
                                                        0xA0, 0xBF, 0xC0, 0xC2, 0xDF, 0xE0,
                                                        0xED, 0xEF, 0xF0, 0xF4, 0xF5, 0xFF};
    // A fixed seed: the same 20,000 inputs on every run.
    std::seed_seq seed{0x4E6578U, 0x6C6578U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        const std::size_t length = rng() % 17U;
        std::string body;
        for (std::size_t index = 0; index < length; ++index) {
            const std::uint64_t pick = rng();
            auto byte = static_cast<std::uint8_t>(
                (pick & 1U) == 0U ? kInteresting.at((pick >> 1U) % kInteresting.size())
                                  : ((pick >> 1U) % 256U));
            if (byte == '\n' || byte == '\r') {
                byte = 'x';
            }
            body += static_cast<char>(byte);
        }
        expect_agrees_with_the_oracle(body);
    }
}

// A line of every kind of token that step 1 lexes, repeated count times.
[[nodiscard]] std::string repeated_source(std::size_t count) {
    constexpr std::string_view kUnit{"fn f_x(a, b) -> u8 { a + b } // note\n/* c */ pub ..= _ x\n"};
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += kUnit;
    }
    return text;
}

TEST(Lexer, BytesExaminedGrowsWithTheInputAndNoFaster) {
    const std::string small = repeated_source(1000);
    const std::string large = repeated_source(2000);
    const auto small_count = lex_text(small).stats.bytes_examined;
    const auto large_count = lex_text(large).stats.bytes_examined;
    // The count is of scan steps. For this ASCII input every byte is looked at at least once, and
    // none is looked at more than a few times.
    EXPECT_GE(small_count, small.size());
    EXPECT_LE(small_count, 4 * small.size());
    // Doubling the input doubles the count.
    const double ratio = static_cast<double>(large_count) / static_cast<double>(small_count);
    EXPECT_GT(ratio, 1.9);
    EXPECT_LT(ratio, 2.1);
}

TEST(Lexer, BytesExaminedCountsScanStepsExactlyOnTinyInputs) {
    EXPECT_EQ(lex_text("").stats.bytes_examined, 0U);
    // "a": the byte is read to choose the scan, and again by the loop over the name.
    EXPECT_EQ(lex_text("a").stats.bytes_examined, 2U);
    // "//": the first slash, and the second one that makes it a comment.
    EXPECT_EQ(lex_text("//").stats.bytes_examined, 2U);
    // "a->b": a is 2 reads, plus the '-' that ends the name; "->" reads '-' and '>'; b is 2 reads.
    EXPECT_EQ(lex_text("a->b").stats.bytes_examined, 7U);
    // A byte order mark counts its three bytes once.
    EXPECT_EQ(lex_text("\xEF\xBB\xBF").stats.bytes_examined, 3U);
    // A non-ASCII lead byte is read, and then the whole sequence is looked at by the UTF-8
    // adapter, so the count is more than the 2 bytes of the file. An ill-formed byte counts 1 more.
    EXPECT_EQ(lex_text("\xC3\xA9").stats.bytes_examined, 3U);
    EXPECT_EQ(lex_text("\x80").stats.bytes_examined, 2U);
}

TEST(Lexer, ALongRunOfOneKindOfTokenIsLinear) {
    // Comments, names and unterminated comments scan each byte a bounded number of times.
    for (const std::string_view unit : {"abc ", "// x\n", "/* x */", "&", "..", "\x80", "1_000.5 ",
                                        R"("ab" )", R"("a\q" )", "'x\n", "0x_ "}) {
        std::string small;
        std::string large;
        for (int index = 0; index < 500; ++index) {
            small += unit;
        }
        for (int index = 0; index < 5000; ++index) {
            large += unit;
        }
        const auto small_count = lex_text(small).stats.bytes_examined;
        const auto large_count = lex_text(large).stats.bytes_examined;
        EXPECT_LE(large_count, (10 * small_count) + 64) << hex(unit);
    }
    // An unterminated comment is scanned once.
    const std::string open = "/*" + std::string(10000, 'x');
    EXPECT_LE(lex_text(open).stats.bytes_examined, 4 * open.size());
}

// The size of one long token. The linear test doubles it.
constexpr std::size_t kLongTokenSize = 100000;

// Lexes make(kLongTokenSize) and make(2 * kLongTokenSize). Each count stays within four steps a
// byte, and doubling the input doubles the count.
template <typename Make> void expect_linear_scan(Make make) {
    const std::string small = make(kLongTokenSize);
    const std::string large = make(2 * kLongTokenSize);
    ASSERT_EQ(small.size(), kLongTokenSize);
    ASSERT_EQ(large.size(), 2 * kLongTokenSize);
    const auto small_count = lex_text(small).stats.bytes_examined;
    const auto large_count = lex_text(large).stats.bytes_examined;
    EXPECT_LE(small_count, 4 * small.size());
    EXPECT_LE(large_count, 4 * large.size());
    const double ratio = static_cast<double>(large_count) / static_cast<double>(small_count);
    EXPECT_GT(ratio, 1.9);
    EXPECT_LT(ratio, 2.1);
}

TEST(Lexer, ALongTokenIsScannedInLinearTime) {
    // A string of plain bytes, and a string of escapes, which are read two bytes at a time.
    expect_linear_scan([](std::size_t size) { return "\"" + std::string(size - 2, 'a') + "\""; });
    expect_linear_scan([](std::size_t size) {
        std::string text{"\""};
        for (std::size_t count = 0; count < (size - 2) / 2; ++count) {
            text += "\\n";
        }
        return text + "\"";
    });
    // A well-formed decimal run, which is one int_lit that holds underscores between digits.
    expect_linear_scan([](std::size_t size) {
        std::string text{"1"};
        while (text.size() + 2 <= size) {
            text += "_0";
        }
        text.resize(size, '0');
        return text;
    });
    // A malformed run of digits and underscores, which is one error token.
    expect_linear_scan([](std::size_t size) {
        std::string text;
        while (text.size() < size) {
            text += "1__";
        }
        text.resize(size);
        return text;
    });
    // A quote with no closing quote on its line: the quote is one token, and the rest is scanned
    // once after it.
    expect_linear_scan([](std::size_t size) { return "'" + std::string(size - 1, 'a'); });
    // A line of quotes. Each pair of quotes is one error token, so no quote scans the line again.
    expect_linear_scan([](std::size_t size) { return std::string(size, '\''); });
}

TEST(Lexer, StaleAndUnknownFileIdsGiveTheSourceError) {
    nex::SourceMap map;
    const nex::FileId first = map.add("a.nex", "a").value();
    const nex::FileId second = map.replace(first, "bb").value();

    const auto stale = nex::lex(map, first);
    ASSERT_FALSE(stale.has_value());
    EXPECT_EQ(stale.error(), nex::SourceError::stale_id);

    const auto current = nex::lex(map, second);
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(current->file, second);
    EXPECT_EQ(current->tokens,
              (std::vector{tok(TokenKind::ident, 0, 2), tok(TokenKind::eof, 2, 2)}));

    const auto unknown = nex::lex(map, nex::FileId{.index = 9, .revision = 1});
    ASSERT_FALSE(unknown.has_value());
    EXPECT_EQ(unknown.error(), nex::SourceError::invalid_id);
}

TEST(Lexer, RepoRootFindsTheReference) {
    EXPECT_TRUE(
        std::filesystem::exists(nex_test::repo_root() / "docs" / "language" / "reference.md"));
}

TEST(Lexer, SameInputGivesTheSameResult) {
    const std::string text = repeated_source(10) + "& \x80 /* open";
    const nex::LexResult first = lex_text(text);
    const nex::LexResult second = lex_text(text);
    EXPECT_EQ(first.tokens, second.tokens);
    ASSERT_EQ(first.diagnostics.size(), second.diagnostics.size());
    for (const auto [first_diagnostic, second_diagnostic] :
         std::views::zip(first.diagnostics, second.diagnostics)) {
        EXPECT_EQ(first_diagnostic.message, second_diagnostic.message);
        EXPECT_EQ(span_of(first_diagnostic).begin, span_of(second_diagnostic).begin);
    }
    EXPECT_EQ(first.stats.bytes_examined, second.stats.bytes_examined);
}

// Numbers. The rules are the reference's Literals section, and where it is silent the test that
// pins a result states the rule.

TEST(Lexer, IntegerLiteralsOfEachRadix) {
    expect_tokens("4_096", std::array{tok(TokenKind::int_lit, 0, 5)});
    expect_tokens("0", std::array{tok(TokenKind::int_lit, 0, 1)});
    // There is no octal prefix: a leading zero is an ordinary decimal digit.
    expect_tokens("007", std::array{tok(TokenKind::int_lit, 0, 3)});
    expect_tokens("0b1010_0101", std::array{tok(TokenKind::int_lit, 0, 11)});
    expect_tokens("0b0", std::array{tok(TokenKind::int_lit, 0, 3)});
    expect_tokens("0xFF", std::array{tok(TokenKind::int_lit, 0, 4)});
    expect_tokens("0xdead_BEEF", std::array{tok(TokenKind::int_lit, 0, 11)});
    expect_tokens("0x0_1", std::array{tok(TokenKind::int_lit, 0, 5)});
}

TEST(Lexer, FloatLiterals) {
    expect_tokens("1_000.5", std::array{tok(TokenKind::float_lit, 0, 7)});
    expect_tokens("2.5e-3", std::array{tok(TokenKind::float_lit, 0, 6)});
    expect_tokens("1e9", std::array{tok(TokenKind::float_lit, 0, 3)});
    expect_tokens("2.5E+3", std::array{tok(TokenKind::float_lit, 0, 6)});
    expect_tokens("1e1_0", std::array{tok(TokenKind::float_lit, 0, 5)});
    expect_tokens("1_0.0_1", std::array{tok(TokenKind::float_lit, 0, 7)});
    expect_tokens("0.5", std::array{tok(TokenKind::float_lit, 0, 3)});
}

// A point after a number belongs to it only when a digit follows the point: "1." is 1 and then
// ".", and "0..n" is 0, "..", n.
TEST(Lexer, APointJoinsANumberOnlyWhenADigitFollowsIt) {
    expect_tokens("1.", std::array{tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot, 1, 2)});
    expect_tokens(".5", std::array{tok(TokenKind::dot, 0, 1), tok(TokenKind::int_lit, 1, 2)});
    expect_tokens("0..n", std::array{tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot_dot, 1, 3),
                                     tok(TokenKind::ident, 3, 4)});
    expect_tokens("1..2", std::array{tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot_dot, 1, 3),
                                     tok(TokenKind::int_lit, 3, 4)});
    expect_tokens("1+2,3", std::array{tok(TokenKind::int_lit, 0, 1), tok(TokenKind::plus, 1, 2),
                                      tok(TokenKind::int_lit, 2, 3), tok(TokenKind::comma, 3, 4),
                                      tok(TokenKind::int_lit, 4, 5)});
    // The reference's rejected lines, as the lexer sees them: the point of "1." is a dot, and the
    // parser rejects the line. ".5" is a dot and an integer.
    expect_tokens("let x = 1.",
                  std::array{tok(TokenKind::kw_let, 0, 3), tok(TokenKind::ident, 4, 5),
                             tok(TokenKind::equal, 6, 7), tok(TokenKind::int_lit, 8, 9),
                             tok(TokenKind::dot, 9, 10)});
    expect_tokens("let y = .5",
                  std::array{tok(TokenKind::kw_let, 0, 3), tok(TokenKind::ident, 4, 5),
                             tok(TokenKind::equal, 6, 7), tok(TokenKind::dot, 8, 9),
                             tok(TokenKind::int_lit, 9, 10)});
}

// What ends a numeric run, when no letter, digit or "_" follows the token. The grammar's token is
// the longest that matches at the start. A float takes its point, and its exponent, only when a
// digit follows them. A radix literal takes no point and no exponent. The next character then
// starts the next token.
TEST(Lexer, WhatEndsANumericRun) {
    // 1.5.2 is the float 1.5, a dot (no digit joins it) and the integer 2.
    expect_tokens("1.5.2", std::array{tok(TokenKind::float_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                                      tok(TokenKind::int_lit, 4, 5)});
    // 1.e3 has no digit after the point: the integer 1, a dot and the name e3.
    expect_tokens("1.e3", std::array{tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot, 1, 2),
                                     tok(TokenKind::ident, 2, 4)});
    expect_tokens("0b1.0", std::array{tok(TokenKind::int_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                                      tok(TokenKind::int_lit, 4, 5)});
    expect_tokens("0x1.8", std::array{tok(TokenKind::int_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                                      tok(TokenKind::int_lit, 4, 5)});
    // 1e5.5: the exponent ends the float, and the point after it is a dot.
    expect_tokens("1e5.5", std::array{tok(TokenKind::float_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                                      tok(TokenKind::int_lit, 4, 5)});
}

// A number followed directly by a letter, a digit or "_" is malformed: one error token over the
// whole run, and one NX0101 at the number's first character. The run takes every letter, digit
// and "_" after the token the grammar matched. For a decimal number it also takes a "+" or "-"
// right after an e or E of the run, so "1e+" is one run. For a radix number the sign is not part
// of the run. A 0x or 0b with no digit right after the prefix is malformed too.
TEST(Lexer, EachMalformedNumberIsOneErrorTokenWithItsDiagnostic) {
    const std::array rows{
        malformed_row("doubled underscore", "1__0", 0, 1, 0, 4),
        malformed_row("trailing underscore", "1_", 0, 1, 0, 2),
        malformed_row("two trailing underscores", "1__", 0, 1, 0, 3),
        malformed_row("2 is not a binary digit", "0b102", 0, 1, 0, 5),
        malformed_row("0x with no digits", "0x", 0, 1, 0, 2),
        malformed_row("0b with no digits", "0b", 0, 1, 0, 2),
        malformed_row("0x with only an underscore", "0x_", 0, 1, 0, 3),
        malformed_row("underscore before the first hex digit", "0x_FF", 0, 1, 0, 5),
        malformed_row("underscore before the first binary digit", "0b_1", 0, 1, 0, 4),
        malformed_row("decimal digit right after 0b", "0b2", 0, 1, 0, 3),
        malformed_row("suffix u8", "10u8", 0, 1, 0, 4),
        malformed_row("suffix s", "30s", 0, 1, 0, 3),
        malformed_row("letters after digits", "12abc", 0, 1, 0, 5),
        malformed_row("exponent with no digit", "1e", 0, 1, 0, 2),
        malformed_row("exponent sign with no digit", "1e+", 0, 1, 0, 3),
        malformed_row("exponent minus with no digit", "1e-", 0, 1, 0, 3),
        malformed_row("suffix after an exponent", "1e+5x", 0, 1, 0, 5),
        malformed_row("fraction followed by a letter", "1.5x", 0, 1, 0, 4),
        malformed_row("empty exponent after a fraction", "1.5e", 0, 1, 0, 4),
        malformed_row("exponent then letter after a fraction", "1.5e3e", 0, 1, 0, 6),
        malformed_row("underscore after a fraction", "1.0_", 0, 1, 0, 4),
        malformed_row("underscore after an exponent", "1e5_", 0, 1, 0, 4),
        malformed_row("underscore after digits", "1_000_", 0, 1, 0, 6),
        malformed_row("uppercase radix is not a prefix", "0X1F", 0, 1, 0, 4),
        malformed_row("uppercase binary is not a prefix", "0B1", 0, 1, 0, 3),
        malformed_row("zero then x is not a prefix", "00x1", 0, 1, 0, 4),
        malformed_row("a name that starts with a digit", "let 1st = 2", 4, 5, 4, 7),
        // A sign after an e of a second e is part of a decimal run: "1ee+" is one run.
        malformed_row("sign after a second e", "1ee+", 0, 1, 0, 4),
        malformed_row("upper-case exponent sign with no digit", "1E+", 0, 1, 0, 3),
        // A sign after the E of a decimal run is part of it, as after a lower-case e.
        malformed_row("underscore then an exponent sign", "1_E+5", 0, 1, 0, 5),
        malformed_row("number after a byte order mark",
                      "\xEF\xBB\xBF"
                      "1_",
                      3, 4, 3, 5),
    };
    for (const Malformed& row : rows) {
        expect_one_malformed_token(row);
    }
}

// The sign of an exponent joins a decimal run only. After a 0x or 0b prefix the sign is the token
// after the run, and a decimal run joins a sign only after its e or E.
TEST(Lexer, ASignJoinsADecimalRunOnlyAfterAnExponentLetter) {
    expect_tokens("0x_e+1", std::array{tok(TokenKind::error, 0, 4), tok(TokenKind::plus, 4, 5),
                                       tok(TokenKind::int_lit, 5, 6)});
    expect_tokens("0x1ge+", std::array{tok(TokenKind::error, 0, 5), tok(TokenKind::plus, 5, 6)});
    expect_tokens("0b1e+", std::array{tok(TokenKind::error, 0, 4), tok(TokenKind::plus, 4, 5)});
    const auto binary = lex_text("0b1e+");
    ASSERT_EQ(binary.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(binary.diagnostics.front()).begin, 0U);
    // A hex e is a digit, so the 0xFFe is a whole literal, and the + after it is a token of its
    // own.
    expect_tokens("0xFFe+1", std::array{tok(TokenKind::int_lit, 0, 5), tok(TokenKind::plus, 5, 6),
                                        tok(TokenKind::int_lit, 6, 7)});
    // The underscores of a decimal exponent are between digits, so the float is one token.
    expect_tokens("1_0e1_0", std::array{tok(TokenKind::float_lit, 0, 7)});
}

// A number followed by a non-ASCII character is a number token, then the character's error token.
TEST(Lexer, ANonAsciiCharacterAfterANumberIsTheNextToken) {
    expect_tokens("1\xC3\xA9",
                  std::array{tok(TokenKind::int_lit, 0, 1), tok(TokenKind::error, 1, 3)});
    const auto result = lex_text("1\xC3\xA9");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).end, 3U);
}

// Strings. The escapes are \n \r \t \0 \\ and \" (Literals section). A string holds any scalar
// value except the quote, the backslash, LF and CR.

TEST(Lexer, StringLiteralsSpanTheirQuotes) {
    expect_tokens("\"\"", std::array{tok(TokenKind::string_lit, 0, 2)});
    expect_tokens("\"abc\"", std::array{tok(TokenKind::string_lit, 0, 5)});
    expect_tokens(R"("a""b")",
                  std::array{tok(TokenKind::string_lit, 0, 3), tok(TokenKind::string_lit, 3, 6)});
    expect_tokens("\"a\"b",
                  std::array{tok(TokenKind::string_lit, 0, 3), tok(TokenKind::ident, 3, 4)});
}

TEST(Lexer, EveryEscapeIsPartOfOneString) {
    // In the third one from the end, the backslash escapes the backslash, so the quote after it
    // closes the string: a backslash before a closing quote does not take that quote.
    constexpr std::array kTexts{R"("\n")", R"("\r")", R"("\t")",        R"("\0")",
                                R"("\\")", R"("\"")", R"("say \"hi\"")"};
    for (const std::string_view text : kTexts) {
        expect_tokens(text, std::array{tok(TokenKind::string_lit, 0,
                                           static_cast<std::uint32_t>(text.size()))});
    }
}

TEST(Lexer, StringsInCode) {
    expect_tokens("let s = \"x\"",
                  std::array{tok(TokenKind::kw_let, 0, 3), tok(TokenKind::ident, 4, 5),
                             tok(TokenKind::equal, 6, 7), tok(TokenKind::string_lit, 8, 11)});
    expect_tokens("f(\"x\", 1)",
                  std::array{tok(TokenKind::ident, 0, 1), tok(TokenKind::l_paren, 1, 2),
                             tok(TokenKind::string_lit, 2, 5), tok(TokenKind::comma, 5, 6),
                             tok(TokenKind::int_lit, 7, 8), tok(TokenKind::r_paren, 8, 9)});
}

TEST(Lexer, StringContentIsAnyScalarValueExceptQuoteBackslashAndLineBreaks) {
    // Text that is a comment, a quote or a number outside a string is content inside one.
    for (const std::string_view text :
         {"\"// x\"", "\"/* x\"", "\"'\"", "\"1_ 0x\"", "\"&\"", "\"let x\""}) {
        expect_tokens(text, std::array{tok(TokenKind::string_lit, 0,
                                           static_cast<std::uint32_t>(text.size()))});
    }
    // A tab and another control character are content. The control-character error applies
    // outside comments and strings only.
    expect_tokens("\"a\tb\"", std::array{tok(TokenKind::string_lit, 0, 5)});
    expect_tokens("\"a\x01"
                  "b\"",
                  std::array{tok(TokenKind::string_lit, 0, 5)});
    // The reference's example "caf\xC3\xA9\n" is one string of nine bytes.
    expect_tokens("\"caf\xC3\xA9\\n\"", std::array{tok(TokenKind::string_lit, 0, 9)});
}

// Each malformed string is one error token over the string, with one diagnostic of its own: its
// first own problem, in the order the scan meets them. An unterminated string is found last. An
// ill-formed byte in it has a diagnostic of its own when it is the file's first one, which these
// rows are, and then the string has no other problem, so each row has exactly one diagnostic.
TEST(Lexer, EachMalformedStringIsOneErrorTokenWithItsDiagnostic) {
    const std::array rows{
        malformed_row("unknown escape at the backslash", R"("a\qb")", 2, 3, 0, 6),
        malformed_row("backslash then a space", R"("\ ")", 1, 2, 0, 4),
        malformed_row("upper-case escape letter", R"("\N")", 1, 2, 0, 4),
        malformed_row("hex escape is not in the set", R"("\x41")", 1, 2, 0, 6),
        malformed_row("single quote is not a string escape", R"("\'")", 1, 2, 0, 4),
        malformed_row("unterminated at the end of the file", "\"abc", 0, 1, 0, 4),
        malformed_row("a lone quote at the end of the file", "\"", 0, 1, 0, 1),
        malformed_row("unterminated at a line feed", "\"abc\nx", 0, 1, 0, 4),
        malformed_row("unterminated at a CR LF", "\"abc\r\nx", 0, 1, 0, 4),
        malformed_row("backslash at the end of the file", "\"\\", 0, 1, 0, 2),
        malformed_row("escaped quote then the end of the file", R"("\")", 0, 1, 0, 3),
        malformed_row("ill-formed byte in a string",
                      "\"a\x80"
                      "b\"",
                      2, 3, 0, 5),
    };
    for (const Malformed& row : rows) {
        expect_one_malformed_token(row);
    }
}

// A backslash before a line break is not an escape. It ends the string as a backslash at the end of
// the file does: the string is unterminated, reported at its quote, with no unknown escape.
TEST(Lexer, ABackslashBeforeALineBreakIsNotAnEscape) {
    expect_one_malformed_token(
        malformed_row("backslash before a line feed", "\"abc\\\nx", 0, 1, 0, 5));
    expect_one_malformed_token(
        malformed_row("backslash before a CR LF", "\"abc\\\r\nx", 0, 1, 0, 5));
    expect_tokens("\"abc\\\nx", std::array{tok(TokenKind::error, 0, 5), tok(TokenKind::nl, 5, 6),
                                           tok(TokenKind::ident, 6, 7)});
    expect_tokens("\"abc\\\r\nx", std::array{tok(TokenKind::error, 0, 5), tok(TokenKind::nl, 5, 7),
                                             tok(TokenKind::ident, 7, 8)});
    // A lone CR is an error of its own, and its diagnostic comes after the string's.
    const auto lone = lex_text("\"abc\\\rx");
    ASSERT_EQ(lone.diagnostics.size(), 2U);
    EXPECT_EQ(lone.diagnostics[0].message, "unterminated string");
    EXPECT_EQ(span_of(lone.diagnostics[0]).begin, 0U);
    EXPECT_EQ(lone.diagnostics[1].message, "carriage return without line feed");
    EXPECT_EQ(span_of(lone.diagnostics[1]).begin, 5U);
    expect_tokens("\"abc\\\rx", std::array{tok(TokenKind::error, 0, 5), tok(TokenKind::error, 5, 6),
                                           tok(TokenKind::ident, 6, 7)});
}

TEST(Lexer, AStringHasOneOwnDiagnosticAndItsFirstProblemWins) {
    // The unknown escape comes before the line break that ends the string. The diagnostic is at the
    // backslash, and the error token runs up to the line break.
    const auto escape_then_break = lex_text("\"a\\q\nb");
    ASSERT_EQ(escape_then_break.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(escape_then_break.diagnostics.front()).begin, 2U);
    expect_tokens("\"a\\q\nb", std::array{tok(TokenKind::error, 0, 4), tok(TokenKind::nl, 4, 5),
                                          tok(TokenKind::ident, 5, 6)});
    const auto escape_then_eof = lex_text("\"\\q");
    ASSERT_EQ(escape_then_eof.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(escape_then_eof.diagnostics.front()).begin, 1U);
    // An ill-formed byte, the file's first, has its own diagnostic wherever it is, and the escape
    // after it still has its own. The order is the order of the scan.
    const auto byte_then_escape = lex_text("\"\x80\\q\"");
    ASSERT_EQ(byte_then_escape.diagnostics.size(), 2U);
    EXPECT_EQ(byte_then_escape.diagnostics[0].message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(byte_then_escape.diagnostics[0]).begin, 1U);
    EXPECT_EQ(span_of(byte_then_escape.diagnostics[1]).begin, 2U);
    // "\q" then the ill-formed byte: the escape at 1 and the byte at 3, in scan order. The byte in
    // the comment is a later one, so it has no diagnostic.
    const auto escape_then_byte = lex_text("\"\\q\x80\" // \x80");
    ASSERT_EQ(escape_then_byte.diagnostics.size(), 2U);
    EXPECT_EQ(escape_then_byte.diagnostics[0].message, "unknown string escape");
    EXPECT_EQ(span_of(escape_then_byte.diagnostics[0]).begin, 1U);
    EXPECT_EQ(escape_then_byte.diagnostics[1].message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(escape_then_byte.diagnostics[1]).begin, 3U);
}

// The file's first ill-formed byte is reported at its offset, whatever else its literal holds. A
// literal's own problem is reported once, with its own range. Later ill-formed bytes are not.
TEST(Lexer, AnIllFormedByteInALiteralIsReportedAlongsideItsOwnProblem) {
    // A string of only the ill-formed byte: an error token, and the byte's diagnostic.
    const auto only_byte = lex_text("\"\x80\"");
    ASSERT_EQ(only_byte.diagnostics.size(), 1U);
    EXPECT_EQ(only_byte.diagnostics.front().message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(only_byte.diagnostics.front()).begin, 1U);
    expect_tokens("\"\x80\"", std::array{tok(TokenKind::error, 0, 3)});
    // An unterminated string holding the byte: the byte's diagnostic is found first, and the
    // unterminated one, at the opening quote, comes at the end of the scan.
    const auto unterminated = lex_text("\"\x80");
    ASSERT_EQ(unterminated.diagnostics.size(), 2U);
    EXPECT_EQ(unterminated.diagnostics[0].message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(unterminated.diagnostics[0]).begin, 1U);
    EXPECT_EQ(unterminated.diagnostics[1].message, "unterminated string");
    EXPECT_EQ(span_of(unterminated.diagnostics[1]).begin, 0U);
    expect_tokens("\"\x80", std::array{tok(TokenKind::error, 0, 2)});
    // A character literal holding the byte: its own diagnostic at the opening quote, then the
    // byte's, which is the file's first.
    const auto quoted = lex_text("'\x80'");
    ASSERT_EQ(quoted.diagnostics.size(), 2U);
    EXPECT_EQ(quoted.diagnostics[0].message, "character literals are not in the grammar");
    EXPECT_EQ(span_of(quoted.diagnostics[0]).begin, 0U);
    EXPECT_EQ(quoted.diagnostics[1].message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(quoted.diagnostics[1]).begin, 1U);
    expect_tokens("'\x80'", std::array{tok(TokenKind::error, 0, 3)});
    // A later ill-formed byte, in a string after the character literal, has no diagnostic.
    const auto later = lex_text("'\x80'\"\x80\"");
    ASSERT_EQ(later.diagnostics.size(), 2U);
    EXPECT_EQ(span_of(later.diagnostics[0]).begin, 0U);
    EXPECT_EQ(span_of(later.diagnostics[1]).begin, 1U);
    expect_tokens("'\x80'\"\x80\"",
                  std::array{tok(TokenKind::error, 0, 3), tok(TokenKind::error, 3, 6)});
}

TEST(Lexer, AStringWithALaterIllFormedByteIsAnErrorTokenWithNoDiagnostic) {
    // The comment holds the file's first ill-formed byte. The string's byte is a later one: the
    // string is an error token, and it has no diagnostic of its own.
    const auto result = lex_text("// \x80\n\"\x80\"");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 3U);
    expect_tokens("// \x80\n\"\x80\"", std::array{tok(TokenKind::error, 5, 8)});
}

TEST(Lexer, AnUnterminatedStringEndsAtALoneCarriageReturnWhichIsItsOwnError) {
    // The string's error token stops before the CR. The CR is the lexical error of its own. The
    // diagnostics come in the order the lexer reports them: the string's, then the CR's.
    const auto result = lex_text("\"abc\rx");
    ASSERT_EQ(result.diagnostics.size(), 2U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 0U);
    EXPECT_EQ(span_of(result.diagnostics.back()).begin, 4U);
    expect_tokens("\"abc\rx", std::array{tok(TokenKind::error, 0, 4), tok(TokenKind::error, 4, 5),
                                         tok(TokenKind::ident, 5, 6)});
}

// A quote outside a string and comment: character literals are not in the grammar. The quote,
// and the text up to a closing quote on the same line, are one error token with one diagnostic of
// its own, at the opening quote. With no closing quote on the line, the quote alone is the token.
// An ill-formed byte inside a closed one adds its own diagnostic when it is the file's first: see
// AnIllFormedByteInALiteralIsReportedAlongsideItsOwnProblem.
TEST(Lexer, AQuoteIsOneErrorTokenWithItsDiagnostic) {
    const std::array rows{
        malformed_row("character literal", "'a'", 0, 1, 0, 3),
        malformed_row("empty character literal", "''", 0, 1, 0, 2),
        malformed_row("longer character literal", "'abc'", 0, 1, 0, 5),
        malformed_row("quote at the end of the file", "'", 0, 1, 0, 1),
        malformed_row("quote before a line feed", "'\nx", 0, 1, 0, 1),
        malformed_row("quote before a CR LF", "'\r\nx", 0, 1, 0, 1),
        malformed_row("no closing quote on the line", "'abc", 0, 1, 0, 1),
        malformed_row("non-ASCII character literal", "'\xC3\xA9'", 0, 1, 0, 4),
        // No escape inside a character literal: the backslash is one more character of it.
        malformed_row("backslash is not an escape here", "'\\'", 0, 1, 0, 3),
    };
    for (const Malformed& row : rows) {
        expect_one_malformed_token(row);
    }
}

TEST(Lexer, ACharacterLiteralDoesNotCrossALineBreakAndHasNoEscapes) {
    // The closing quote must be on the same line: "'x" then a line feed, then a quote, is two error
    // tokens with two diagnostics.
    const auto across = lex_text("'x\n'");
    ASSERT_EQ(across.diagnostics.size(), 2U);
    EXPECT_EQ(span_of(across.diagnostics.front()).begin, 0U);
    EXPECT_EQ(span_of(across.diagnostics.back()).begin, 3U);
    expect_tokens("'x\n'", std::array{tok(TokenKind::error, 0, 1), tok(TokenKind::ident, 1, 2),
                                      tok(TokenKind::nl, 2, 3), tok(TokenKind::error, 3, 4)});
    // "'\''": the first quote closes at the second, so the token is quote, backslash, quote. The
    // last quote has no closing quote, so it is a token of its own.
    expect_tokens("'\\''", std::array{tok(TokenKind::error, 0, 3), tok(TokenKind::error, 3, 4)});
    expect_tokens("'a'b", std::array{tok(TokenKind::error, 0, 3), tok(TokenKind::ident, 3, 4)});
}

TEST(Lexer, DigitsAndQuotesInCommentsAreNotTokens) {
    expect_tokens("// 1_ 'x\n2", std::array{tok(TokenKind::int_lit, 9, 10)});
    expect_tokens("/* 0x 'a */ 3", std::array{tok(TokenKind::int_lit, 12, 13)});
}

TEST(Lexer, LiteralOffsetsCountTheByteOrderMark) {
    expect_tokens("\xEF\xBB\xBF"
                  "42",
                  std::array{tok(TokenKind::int_lit, 3, 5)});
    expect_tokens("\xEF\xBB\xBF"
                  "\"x\"",
                  std::array{tok(TokenKind::string_lit, 3, 6)});
    expect_one_malformed_token(malformed_row("quote after a byte order mark",
                                             "\xEF\xBB\xBF"
                                             "'",
                                             3, 4, 3, 4));
}

// Every one- and two-byte input lexes to a result whose tokens end with eof. lex_text checks the
// rest of the result for each.
TEST(Lexer, EveryOneAndTwoByteInputLexes) {
    for (int first = 0; first < 256; ++first) {
        static_cast<void>(lex_text(std::string{static_cast<char>(first)}));
        for (int second = 0; second < 256; ++second) {
            static_cast<void>(
                lex_text(std::string{static_cast<char>(first), static_cast<char>(second)}));
        }
    }
}

// The pieces of random sources: the characters that start and continue tokens, the line breaks,
// and the bytes that may be ill-formed or are a byte order mark.
constexpr std::array kSourcePieces{
    "0",
    "1",
    "_",
    ".",
    "e",
    "E",
    "+",
    "-",
    "x",
    "b",
    "a",
    " ",
    "\t",
    "\n",
    "\r",
    "\"",
    "'",
    "\\",
    "/",
    "*",
    "//",
    "/*",
    "*/",
    "&",
    "0x",
    "0b",
    "1e",
    "1.5",
    "\xC3\xA9",
    "\x80",
    "\xE2\x82",
    "\xF0\x9F\x98\x80",
    "\xEF\xBB\xBF",
};

// One random source of up to 23 pieces, from the generator.
[[nodiscard]] std::string random_source(std::mt19937_64& rng) {
    const std::size_t count = rng() % 24U;
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += kSourcePieces.at(rng() % kSourcePieces.size());
    }
    return text;
}

// The seed is fixed, so every run lexes the same 20,000 sources. lex_text checks that the tokens
// are ordered, disjoint, inside the text and end with eof.
TEST(Lexer, RandomSourcesGiveOrderedTokensInsideTheFile) {
    std::seed_seq seed{0x6E6578U, 0x323032U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        static_cast<void>(lex_text(random_source(rng)));
    }
}

// The same kind of random sources, in code. The first ill-formed byte of the whole source has its
// NX0101 at first_invalid_utf8's offset, one byte long, and no other source byte has one, whatever
// the other pieces around it are.
TEST(Lexer, RandomSourcesReportTheFirstIllFormedByteAtItsOffset) {
    std::seed_seq seed{0x75746638U, 0x66697273U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        const std::string text = random_source(rng);
        const nex::LexResult result = lex_text(text);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> expected;
        if (const std::optional<std::size_t> first = nex::first_invalid_utf8(text)) {
            const auto begin = static_cast<std::uint32_t>(*first);
            expected.emplace_back(begin, begin + 1);
        }
        EXPECT_EQ(invalid_utf8_ranges(result), expected) << "source: " << hex(text);
        // A string literal holds only well-formed UTF-8: one with an ill-formed byte is an error.
        for (const Token& token : result.tokens) {
            if (token.kind == TokenKind::string_lit) {
                const std::string_view spelling =
                    std::string_view{text}.substr(token.begin, token.end - token.begin);
                EXPECT_FALSE(nex::first_invalid_utf8(spelling).has_value())
                    << "source: " << hex(text);
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Newlines and the bracket stack. The rules are those of the reference's "Newlines and statement
// continuation" and ADR 0005. A case is written in its LF form. expect_shape runs it in its CR LF
// form too, and the two must give the same tokens at shifted offsets.
// ---------------------------------------------------------------------------------------------

// A token as one word of a shape: "id" for a name, "int", "flt" and "str" for literals, "rsv" for a
// reserved word, "err" for an error token, "NL" for the nl token, and the spelling for a keyword,
// punctuation or "_". So a shape reads like the source with the names blurred and the nl visible.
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
        case Kind::reserved_word:
            return "rsv";
        case Kind::nl:
            return "NL";
        case Kind::error:
            return "err";
        case Kind::eof:
            return "eof";
        default:
            return std::string{spelling};
    }
}

[[nodiscard]] std::string shape_of(std::string_view text, std::span<const Token> tokens) {
    std::string shape;
    for (const Token& token : tokens) {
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

// An offset of the LF form as an offset of the CR LF form: one more for each LF before it.
[[nodiscard]] std::uint32_t crlf_offset(std::string_view lf_text, std::uint32_t offset) {
    const auto breaks = std::ranges::count(lf_text.substr(0, offset), '\n');
    return offset + static_cast<std::uint32_t>(breaks);
}

// The tokens of the LF form of a text as the tokens of its CR LF form: the same kinds, and every
// offset moved by the CRs before it.
[[nodiscard]] std::vector<Token> crlf_tokens(std::string_view lf_text,
                                             std::span<const Token> lf_tokens) {
    std::vector<Token> moved(lf_tokens.size());
    std::ranges::transform(lf_tokens, moved.begin(), [lf_text](const Token& token) {
        return tok(token.kind, crlf_offset(lf_text, token.begin), crlf_offset(lf_text, token.end));
    });
    return moved;
}

// Lexes lf_text and checks that its shape is expected. Then lexes the CR LF form, whose tokens
// must be the same ones with every offset moved by the CRs before it, so that an nl is two bytes
// there.
void expect_shape(std::string_view lf_text, std::string_view expected) {
    SCOPED_TRACE(std::string{lf_text});
    const std::vector<Token> lf_tokens = tokens_of(std::string{lf_text});
    EXPECT_EQ(shape_of(lf_text, lf_tokens), expected);
    EXPECT_EQ(tokens_of(crlf_form(lf_text)), crlf_tokens(lf_text, lf_tokens));
}

// One nl token of one form of a text: it is the line break, nothing between the token before it
// and its first byte is a line break, and its line is one more than the line breaks before it,
// which is also what the source map says. Returns the line.
[[nodiscard]] std::uint64_t expect_nl_token(const nex_test::Fixture& fixture,
                                            std::string_view line_break, const Token& token,
                                            std::uint32_t previous_end) {
    const std::string_view view = fixture.map.text(fixture.id).value();
    EXPECT_EQ(view.substr(token.begin, token.end - token.begin), line_break);
    EXPECT_FALSE(view.substr(previous_end, token.begin - previous_end).contains('\n'));
    const auto located = fixture.map.locate(fixture.id, token.begin);
    EXPECT_TRUE(located.has_value());
    const std::uint64_t line = located ? located->line : 0U;
    const auto breaks_before = std::ranges::count(view.substr(0, token.begin), '\n');
    EXPECT_EQ(line, static_cast<std::uint64_t>(breaks_before) + 1U);
    return line;
}

// The lines of the nl tokens of one form of a text. An nl spans its first line break: an LF, or a
// CR LF in the CR LF form.
void expect_nl_lines_in(std::string_view text, std::string_view line_break,
                        std::span<const std::uint64_t> lines) {
    SCOPED_TRACE(text);
    const auto fixture = nex_test::make_fixture(std::string{text});
    const nex::LexResult result = nex::lex(fixture.map, fixture.id).value();
    std::vector<std::uint64_t> actual;
    std::uint32_t previous_end = 0;
    for (const Token& token : result.tokens) {
        if (token.kind == Kind::nl) {
            actual.push_back(expect_nl_token(fixture, line_break, token, previous_end));
        }
        previous_end = token.end;
    }
    const std::vector<std::uint64_t> expected(lines.begin(), lines.end());
    EXPECT_EQ(actual, expected);
}

// expect_shape, and the line of each nl in both forms.
void expect_lexed(std::string_view lf_text, std::string_view expected,
                  std::span<const std::uint64_t> lines) {
    expect_shape(lf_text, expected);
    expect_nl_lines_in(lf_text, "\n", lines);
    expect_nl_lines_in(crlf_form(lf_text), "\r\n", lines);
}

[[nodiscard]] std::uint64_t bracket_operations_of(std::string_view text) {
    return lex_text(std::string{text}).stats.bracket_operations;
}

TEST(LexerNewlines, ALineBreakBetweenTokensIsOneNlAndBlankLinesCollapse) {
    expect_lexed("a\nb", "id NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("a\nb\nc", "id NL id NL id", std::to_array<std::uint64_t>({1, 2}));
    // The nl spans the first break, and its line is the line that the break ends.
    expect_lexed("a\n\n\nb\nc", "id NL id NL id", std::to_array<std::uint64_t>({1, 4}));
    expect_lexed("a  \t \n  \t\n  b", "id NL id", std::to_array<std::uint64_t>({1}));
}

// Rule 1: no nl before the first token or after the last token of a file.
TEST(LexerNewlines, Rule1NoNlAtTheStartOrTheEndOfTheFile) {
    expect_shape("\na", "id");
    expect_shape("\n\n\na", "id");
    expect_shape("a\n", "id");
    expect_shape("a\n\n\n", "id");
    expect_shape("a // c\n", "id");
    expect_shape("a\n// c\n", "id");
    expect_shape("\n// c\n\n/* d */\na", "id");
    expect_shape("a /* x\n*/", "id");
    expect_shape("/* x\n*/ a", "id");
    expect_shape("\n", "");
    expect_shape("\n\n", "");
    expect_shape("// c\n", "");
    expect_shape("/* x\n */", "");
    expect_shape("// c\n/* x\n */\n\n", "");
    // A byte order mark is not a token, so the first token is still first.
    expect_shape("\xEF\xBB\xBF\na", "id");
    expect_lexed("\xEF\xBB\xBF"
                 "a\nb",
                 "id NL id", std::to_array<std::uint64_t>({1}));
    // The last token of the file is not followed by an nl, whatever it is.
    expect_shape("a +\n", "id +");
    expect_shape("a &\n", "id err");
    expect_shape("a /* x\n y", "id err");
}

// Rule 2: no nl while the innermost open bracket is ( or [.
TEST(LexerNewlines, Rule2NoNlInsideParenthesesOrBrackets) {
    expect_shape("f(a\nb)", "id ( id id )");
    expect_shape("f(\na,\nb,\n)", "id ( id , id , )");
    expect_shape("x[\n1\n]", "id [ int ]");
    expect_shape("f(a\n\n// c\nb)", "id ( id id )");
    expect_shape("f(a /* x\ny */ b)", "id ( id id )");
    // The nl before a closing ( or [ is suppressed too: the closer is not yet popped.
    expect_shape("f(a\n)", "id ( id )");
    expect_shape("x[1\n]", "id [ int ]");
    // Only the innermost bracket counts: a brace inside a paren has its own breaks, and a paren
    // inside a brace has none.
    expect_shape("f({a\nb})", "id ( { id NL id } )");
    expect_shape("{(a\nb)}", "{ ( id id ) }");
    expect_shape("[{a\nb}]", "[ { id NL id } ]");
    expect_shape("{[a\nb]\nc}", "{ [ id id ] NL id }");
    // After the bracket closes, breaks count again.
    expect_shape("(a\nb)\nc", "( id id ) NL id");
    expect_shape("[a\nb]\nc", "[ id id ] NL id");
    expect_lexed("f(a\nb)\nc\nd", "id ( id id ) NL id NL id", std::to_array<std::uint64_t>({2, 3}));
}

// Rule 3: no nl directly after { or directly before }.
TEST(LexerNewlines, Rule3NoNlAfterABraceOpensOrBeforeItCloses) {
    expect_shape("{\na\n}", "{ id }");
    expect_shape("{\n\n}", "{ }");
    expect_shape("{\n// c\na\n// d\n}", "{ id }");
    expect_shape("{\na\nb\n}", "{ id NL id }");
    expect_shape("{ a\n}\nb", "{ id } NL id");
    expect_shape("{}\n{}", "{ } NL { }");
    expect_shape("a {\nb\nc\n}", "id { id NL id }");
    // An unmatched } is a } for this rule, and nothing follows it specially.
    expect_shape("a\n}", "id }");
    expect_shape("}\nb", "} NL id");
}

// The continuation tokens of rule 4: the reference's list, 26 of them.
constexpr std::array kContinuationSpellings{
    ",", ".",  "->", "=>", "=",  ":",  "from", "catch", "..", "+",  "-",  "*",  "/",
    "%", "==", "!=", "<",  "<=", ">=", "&&",   "||",    "+=", "-=", "*=", "/=", "%=",
};

static_assert(kContinuationSpellings.size() == 26);

// Rule 4: no nl after a continuation token.
TEST(LexerNewlines, Rule4NoNlAfterAContinuationToken) {
    for (const std::string_view spelling : kContinuationSpellings) {
        SCOPED_TRACE(std::string{spelling});
        const std::string shape = "id " + std::string{spelling} + " id";
        expect_shape("a " + std::string{spelling} + "\nb", shape);
        // Blank lines, comments and a block comment with a break are all joined.
        expect_shape("a " + std::string{spelling} + "\n\n// c\n/* d\ne */\nb", shape);
        expect_shape("a " + std::string{spelling} + "\n", "id " + std::string{spelling});
    }
    // The rule is about the token before the break, not the line after it.
    expect_shape("{ a =\n}", "{ id = }");
    expect_lexed("a +\nb\nc +\nd", "id + id NL id + id", std::to_array<std::uint64_t>({2}));
}

struct Spelled {
    std::string_view spelling;
    std::string_view word;
};

// The tokens after which a line break is an nl. > is the one comparison that is not a
// continuation, and each of the others cannot end a line that continues.
TEST(LexerNewlines, Rule4TheListIsClosedAndGreaterThanIsNotOnIt) {
    constexpr std::array kEnding{
        Spelled{.spelling = ">", .word = ">"},
        Spelled{.spelling = "?", .word = "?"},
        Spelled{.spelling = "!", .word = "!"},
        Spelled{.spelling = "|", .word = "|"},
        Spelled{.spelling = ";", .word = ";"},
        Spelled{.spelling = "^", .word = "^"},
        Spelled{.spelling = "@", .word = "@"},
        Spelled{.spelling = "return", .word = "return"},
        Spelled{.spelling = "throw", .word = "throw"},
        Spelled{.spelling = "throws", .word = "throws"},
        Spelled{.spelling = "else", .word = "else"},
        Spelled{.spelling = "as", .word = "as"},
        Spelled{.spelling = "in", .word = "in"},
        Spelled{.spelling = "let", .word = "let"},
        Spelled{.spelling = "true", .word = "true"},
        Spelled{.spelling = "self", .word = "self"},
        Spelled{.spelling = "_", .word = "_"},
        Spelled{.spelling = "1", .word = "int"},
        Spelled{.spelling = "1.5", .word = "flt"},
        Spelled{.spelling = "\"s\"", .word = "str"},
        Spelled{.spelling = "sizeof", .word = "rsv"},
    };
    for (const auto& [spelling, word] : kEnding) {
        SCOPED_TRACE(std::string{spelling});
        expect_shape("a " + std::string{spelling} + "\nb", "id " + std::string{word} + " NL id");
    }
    expect_shape("(a)\nb", "( id ) NL id");
    expect_shape("[a]\nb", "[ id ] NL id");
    expect_shape("{a}\nb", "{ id } NL id");
    // >= is a continuation and > is not, which the two lines show side by side.
    expect_shape("a >=\nb", "id >= id");
    expect_shape("a >\nb", "id > NL id");
}

// Rule 5: no nl before a line whose first token is . (not ..).
TEST(LexerNewlines, Rule5NoNlBeforeALineThatStartsWithADot) {
    expect_shape("a\n.b", "id . id");
    expect_shape("a\n\n// c\n/* d */\n.b", "id . id");
    expect_shape("a\n/* x\ny */ .b", "id . id");
    expect_shape("a\n.b\n.c\n", "id . id . id");
    expect_shape("{a\n.b}", "{ id . id }");
    // .. is not a dot, and a dot that is not first on its line has nothing to join.
    expect_shape("a\n..b", "id NL .. id");
    expect_shape("a\nb.c", "id NL id . id");
    // Rule 4 comes first, and it already joins.
    expect_shape("a +\n.b", "id + . id");
    // The surprise cases of the reference: return and throw take a leading-dot line.
    expect_shape("return\n.x", "return . id");
    expect_shape("throw\n.truncated", "throw . id");
    expect_shape("return\nx", "return NL id");
    expect_lexed("a\n.b\nc\n.d", "id . id NL id . id", std::to_array<std::uint64_t>({2}));
}

// The exception to rule 5, in a match body: a line that starts with . begins an arm, unless rule 4
// joined it.
TEST(LexerNewlines, Rule5InAMatchBodyALeadingDotBeginsAnArmUnlessRule4JoinedIt) {
    expect_lexed("match x {\n.a => 1\n.b => 2\n}", "match id { . id => int NL . id => int }",
                 std::to_array<std::uint64_t>({2}));
    expect_lexed("return match r {\n.a =>\n.some(1)\n.b => .none\n}",
                 "return match id { . id => . id ( int ) NL . id => . id }",
                 std::to_array<std::uint64_t>({3}));
    // A chain cannot continue on its own line directly in an arm: the line is an arm.
    expect_lexed("match x {\n.a => foo\n.bar()\n}", "match id { . id => id NL . id ( ) }",
                 std::to_array<std::uint64_t>({2}));
    // Inside a paren in the body the break is suppressed by rule 2 before rule 5 is asked.
    expect_shape("match x {\n.a => f(\n.b\n.c)\n}", "match id { . id => id ( . id . id ) }");
}

TEST(LexerNewlines, ABraceIsAMatchBodyOnlyWhenAMatchClaimedIt) {
    expect_shape("if x {\na\n.b\n}", "if id { id . id }");
    expect_shape("match x {\na\n.b\n}", "match id { id NL . id }");
}

TEST(LexerNewlines, AMatchBodyInCallArgumentsAndAtOnceInDeeperBrackets) {
    expect_lexed("f(match x {\n.a => 1\n.b => 2\n}, 3)",
                 "id ( match id { . id => int NL . id => int } , int )",
                 std::to_array<std::uint64_t>({2}));
    // After the match body closes, the paren is the innermost bracket again.
    expect_shape("f(match x {\n.a => 1\n.b => 2\n}\n, 3)",
                 "id ( match id { . id => int NL . id => int } , int )");
    // The match is in the paren, its { is outside it: the { is at another depth and not claimed.
    expect_shape("f(match x)\n{\na\n.b\n}", "id ( match id ) NL { id . id }");
    // A match is counted at its own depth: this { is inside a paren, the claimed one is not.
    expect_shape("match a (b {\nc\n.d\n}) {\n.x => 1\n.y => 2\n}",
                 "match id ( id { id . id } ) { . id => int NL . id => int }");
}

TEST(LexerNewlines, AMatchClaimsTheFirstBraceThatIsNotACatchBlock) {
    // The ADR's case: the first { is the catch block, the second is the match body.
    expect_lexed("match x catch { fallback() } {\n.a => 1\n}",
                 "match id catch { id ( ) } { . id => int }", {});
    expect_lexed("match x catch { fallback() } {\n.a => 1\n.b => 2\n}",
                 "match id catch { id ( ) } { . id => int NL . id => int }",
                 std::to_array<std::uint64_t>({2}));
    // The catch block is a plain brace: a line that starts with . in it joins, and the match body
    // after it breaks between arms.
    expect_shape("match x catch {\nf()\n.g()\n} {\n.a => 1\n.b => 2\n}",
                 "match id catch { id ( ) . id ( ) } { . id => int NL . id => int }");
    // The same after the | that closes catch |name|.
    expect_shape("match x catch |e| {\nf()\n.g()\n} {\n.a => 1\n.b => 2\n}",
                 "match id catch | id | { id ( ) . id ( ) } { . id => int NL . id => int }");
    // Only the whole catch |name| is a catch head. A | that closes something else does not make
    // the next { a catch block, so the match claims it.
    expect_shape("match a |b| {\n.x => 1\n.y => 2\n}",
                 "match id | id | { . id => int NL . id => int }");
    expect_shape("match a catch |b {\n.x => 1\n.y => 2\n}",
                 "match id catch | id { . id => int NL . id => int }");
    expect_shape("match a || b {\n.x => 1\n.y => 2\n}",
                 "match id || id { . id => int NL . id => int }");
    // A catch block with no match is a plain brace, and a catch block does not use up a match.
    expect_shape("x catch {\na\n.b\n}", "id catch { id . id }");
}

TEST(LexerNewlines, TwoMatchHeadsInOneStatementClaimTheirOwnBraces) {
    expect_lexed("match match y {\n.a => 1\n.b => 2\n} {\n.c => 3\n.d => 4\n}",
                 "match match id { . id => int NL . id => int } { . id => int NL . id => int }",
                 std::to_array<std::uint64_t>({2, 5}));
    // A third brace has no match left to claim it.
    expect_shape("match match y {\n.a => 1\n.b => 2\n} {\n.c => 3\n.d => 4\n}\n{\na\n.b\n}",
                 "match match id { . id => int NL . id => int } { . id => int NL . id => int }"
                 " NL { id . id }");
    // A match in the head, in parentheses, has a head of its own.
    expect_lexed("match f(match y {\n.a => 1\n.b => 2\n}) {\n.c => 3\n.d => 4\n}",
                 "match id ( match id { . id => int NL . id => int } ) "
                 "{ . id => int NL . id => int }",
                 std::to_array<std::uint64_t>({2, 5}));
    // Two statements, one match each.
    expect_lexed("match a {\n.x => 1\n.y => 2\n}\nmatch b {\n.x => 1\n.y => 2\n}",
                 "match id { . id => int NL . id => int } NL match id "
                 "{ . id => int NL . id => int }",
                 std::to_array<std::uint64_t>({2, 4, 6}));
    // A used match claims no second brace.
    expect_shape("match a {\n.x => 1\n.y => 2\n}\nb {\nc\n.d\n}",
                 "match id { . id => int NL . id => int } NL id { id . id }");
}

TEST(LexerNewlines, ABlockArmContinuesAChainWithALeadingDotAndTheNextArmStillBreaks) {
    expect_lexed("match x {\n.a => {\nfoo\n.bar()\n}\n.b => 1\n}",
                 "match id { . id => { id . id ( ) } NL . id => int }",
                 std::to_array<std::uint64_t>({5}));
    // An if block in an arm is a plain brace as well.
    expect_lexed("match x {\n.a => if c {\nb\n.d\n}\n.z => 1\n}",
                 "match id { . id => if id { id . id } NL . id => int }",
                 std::to_array<std::uint64_t>({5}));
}

TEST(LexerNewlines, AStatementThatEndsInGreaterThanEndsAtTheBreak) {
    expect_lexed("type Bytes = View<u8>\nconst x = 1", "type id = id < id > NL const id = int",
                 std::to_array<std::uint64_t>({1}));
    expect_lexed("let ok = a >\nb", "let id = id > NL id", std::to_array<std::uint64_t>({1}));
}

TEST(LexerNewlines, AClosingGreaterThanThatStartsALineIsJoinedOnlyInsideAParenOrBracket) {
    // Inside ( the break is suppressed: the parameter list's type argument list may break.
    expect_shape("fn f(x: View<u8\n>) { }", "fn id ( id : id < id > ) { }");
    expect_shape("f(View<u8\n>)", "id ( id < id > )");
    expect_shape("[View<u8\n>; 2]", "[ id < id > ; int ]");
    // At the top level, and in a { block, the break is an nl before the >.
    expect_lexed("type Bytes = View<u8\n>", "type id = id < id NL >",
                 std::to_array<std::uint64_t>({1}));
    expect_lexed("{\nlet a: View<u8\n>\n}", "{ let id : id < id NL > }",
                 std::to_array<std::uint64_t>({2}));
    // A type argument list can break after < and after a comma at the top level.
    expect_shape("type T = Pair<\nu8,\nu16\n>", "type id = id < id , id NL >");
    expect_shape("type T = Pair<\nu8,\nu16>", "type id = id < id , id >");
}

TEST(LexerNewlines, ASignatureMayBreakBeforeArrowAndThrowsAndAfterThem) {
    expect_lexed("fn select_field(a: u8)\n-> u8\nthrows E {\nreturn 1\n}",
                 "fn id ( id : id ) NL -> id NL throws id { return int }",
                 std::to_array<std::uint64_t>({1, 2}));
    // throws is not a continuation token, so a break after it is an nl.
    expect_lexed("fn f(a: u8) ->\nu8 throws\nE {\n}", "fn id ( id : id ) -> id throws NL id { }",
                 std::to_array<std::uint64_t>({2}));
    // The nl is there for from, else, catch and { too: the parser, not the lexer, rejects them.
    expect_lexed("fn f(a: u8) -> u8\nfrom E {\n}", "fn id ( id : id ) -> id NL from id { }",
                 std::to_array<std::uint64_t>({1}));
    expect_lexed("if a {\n}\nelse {\n}", "if id { } NL else { }",
                 std::to_array<std::uint64_t>({2}));
    expect_lexed("a\ncatch b", "id NL catch id", std::to_array<std::uint64_t>({1}));
    expect_lexed("fn f()\n{\n}", "fn id ( ) NL { }", std::to_array<std::uint64_t>({1}));
}

TEST(LexerNewlines, ACatchBlockBeforeAnOperatorHasNoBreakInItsBraces) {
    expect_shape("x catch { fallback() } + 1", "id catch { id ( ) } + int");
    expect_shape("(x catch { fallback() }) + 1", "( id catch { id ( ) } ) + int");
    EXPECT_EQ(bracket_operations_of("x catch { fallback() } + 1"), 4U);
    EXPECT_EQ(bracket_operations_of("(x catch { fallback() }) + 1"), 6U);
}

TEST(LexerNewlines, BlankAndCommentOnlyLinesAndBlockCommentsCollapseIntoTheFirstBreak) {
    expect_lexed("a\n\n// c\n/* d */\n/* e\nf */\nb", "id NL id",
                 std::to_array<std::uint64_t>({1}));
    // A block comment with a line break counts as a break at its position, and the nl spans the
    // first break in the comment.
    expect_lexed("a /* x\ny */ b", "id NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("a /* x */\nb", "id NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("a\n/* x\ny */ b", "id NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("a /* \n\n */\n b", "id NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("a\nb /* x\ny */ c\nd", "id NL id NL id NL id",
                 std::to_array<std::uint64_t>({1, 2, 3}));
    expect_lexed("a // c\n// d\nb", "id NL id", std::to_array<std::uint64_t>({1}));
    // A block comment with no break is whitespace.
    expect_shape("a /* x */ b", "id id");
    // A break in a block comment after a continuation token, or inside a paren, is suppressed.
    expect_shape("a +/* x\ny */ b", "id + id");
    expect_shape("f(a /* x\ny */ b)", "id ( id id )");
    // A comment with a break does not hide a leading dot from rule 5.
    expect_shape("a /* x\ny */ .b", "id . id");
}

TEST(LexerNewlines, TheNlSpanIsTheFirstBreakOfTheRun) {
    expect_tokens("a\nb",
                  std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 1, 2), tok(Kind::ident, 2, 3)});
    expect_tokens("a\r\nb",
                  std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 1, 3), tok(Kind::ident, 3, 4)});
    expect_tokens("a\n\n\nb",
                  std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 1, 2), tok(Kind::ident, 4, 5)});
    expect_tokens("a\r\n\r\nb",
                  std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 1, 3), tok(Kind::ident, 5, 6)});
    // The first break of the run may be inside a block comment, or after one.
    expect_tokens("a /* x\ny */ b", std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 6, 7),
                                               tok(Kind::ident, 12, 13)});
    expect_tokens("a /* x\r\ny */ b", std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 6, 8),
                                                 tok(Kind::ident, 13, 14)});
    expect_tokens("a /* x */\n/* y\n*/ b", std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 9, 10),
                                                      tok(Kind::ident, 18, 19)});
    expect_tokens("a // c\nb",
                  std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 6, 7), tok(Kind::ident, 7, 8)});
    // A byte order mark counts in the offsets.
    expect_tokens("\xEF\xBB\xBF"
                  "a\nb",
                  std::array{tok(Kind::ident, 3, 4), tok(Kind::nl, 4, 5), tok(Kind::ident, 5, 6)});
}

TEST(LexerNewlines, ALoneCarriageReturnIsNotALineBreak) {
    expect_tokens(
        "a\rb", std::array{tok(Kind::ident, 0, 1), tok(Kind::error, 1, 2), tok(Kind::ident, 2, 3)});
    expect_tokens("a /* x\ry */ b", std::array{tok(Kind::ident, 0, 1), tok(Kind::ident, 12, 13)});
    // A CR before a CR LF is the lone one, and the CR LF after it is the break.
    expect_tokens("a\r\r\nb", std::array{tok(Kind::ident, 0, 1), tok(Kind::error, 1, 2),
                                         tok(Kind::nl, 2, 4), tok(Kind::ident, 4, 5)});
    // In a block comment a CR before the LF is part of the break, and one after it is not.
    expect_tokens("a /* x\n\ry */ b", std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 6, 7),
                                                 tok(Kind::ident, 13, 14)});
    expect_tokens("a /* \r\r\n */ b", std::array{tok(Kind::ident, 0, 1), tok(Kind::nl, 6, 8),
                                                 tok(Kind::ident, 12, 13)});
    // A CR at the very end is an error, and no nl follows it.
    expect_tokens("a\r", std::array{tok(Kind::ident, 0, 1), tok(Kind::error, 1, 2)});
}

// The decisions where the reference is silent, each pinned.
TEST(LexerNewlines, AnErrorTokenIsAnOrdinaryTokenForTheRules) {
    // An error token ends a line like any token: an nl follows it, and an nl precedes it.
    expect_lexed("&\nb", "err NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("a\n&", "id NL err", std::to_array<std::uint64_t>({1}));
    expect_lexed("a\n&\nb", "id NL err NL id", std::to_array<std::uint64_t>({1, 2}));
    // It is not a continuation token, and it is not a dot.
    expect_shape("a #\nb", "id err NL id");
    expect_shape("a\n#b", "id NL err id");
    // The first token of the file may be an error, and no nl precedes it.
    expect_shape("\n&", "err");
    // An unterminated string is an error token that stops before the break: the nl follows it.
    expect_lexed("\"abc\nx", "err NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("\"abc\\\nx", "err NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("'x\ny", "err id NL id", std::to_array<std::uint64_t>({1}));
    // An unterminated block comment swallows its breaks: no nl is inside it or after it.
    expect_shape("a /* x\n y", "id err");
    expect_shape("a\n/* x\n y", "id NL err");
}

TEST(LexerNewlines, AKeywordLikeReturnEndsALineLikeAnyOtherToken) {
    expect_lexed("return\nx", "return NL id", std::to_array<std::uint64_t>({1}));
    expect_shape("{ return\n}", "{ return }");
    expect_shape("{ return\nx\n}", "{ return NL id }");
}

TEST(LexerNewlines, ACloserWithNoOpenerOrWithABraceInnermostKeepsTheNlBeforeIt) {
    // Only } is exempt from a break before it. ) and ] are exempt only through rule 2, that is,
    // when the innermost bracket is ( or [.
    expect_shape("a\n)", "id NL )");
    expect_shape("a\n]", "id NL ]");
    expect_shape("{a\n)}", "{ id NL ) }");
    expect_shape("{a\n]}", "{ id NL ] }");
    expect_shape("(a\n)", "( id )");
}

// A closer that does not match the innermost bracket must leave the stack as it was, so that the
// text after it is read as it would be without the closer. The one exception is } : it closes the
// ( and [ that are still open inside its brace, because no } can sit in a ( in a valid file, and
// the brace's lines should not be swallowed by a paren that was never closed.
TEST(LexerNewlines, AnUnmatchedCloserIsIgnoredByTheStack) {
    // ) with an empty stack, ] with a paren on top, ) with a bracket or a brace on top.
    expect_shape(")\na", ") NL id");
    expect_shape("( ]\na", "( ] id");
    expect_shape("[ )\na", "[ ) id");
    expect_shape("{ )\na\n}", "{ ) NL id }");
    expect_shape("{ a\n)\nb\n}", "{ id NL ) NL id }");
    expect_shape("( ) )\na", "( ) ) NL id");
    // A } with no brace open pops nothing, even when parens are open.
    expect_shape("}\na", "} NL id");
    expect_shape("( }\na", "( } id");
    expect_shape("[ ( }\na", "[ ( } id");
}

TEST(LexerNewlines, ACloseBraceClosesTheUnclosedParensAndBracketsInsideItsBrace) {
    expect_shape("{ ( }\na", "{ ( } NL id");
    expect_shape("{ [ ( }\na", "{ [ ( } NL id");
    expect_shape("{ { ( }\na\n.b\n}", "{ { ( } NL id . id }");
    // A match body is a brace for this.
    expect_shape("match x { (\n.a }\nb", "match id { ( . id } NL id");
    // A ) or ] still pops nothing through a brace.
    expect_shape("( { )\na", "( { ) NL id");
}

TEST(LexerNewlines, BracketOperationsCountEveryPushAndPopThatHappens) {
    EXPECT_EQ(bracket_operations_of(""), 0U);
    EXPECT_EQ(bracket_operations_of("a b\nc"), 0U);
    EXPECT_EQ(bracket_operations_of("("), 1U);
    EXPECT_EQ(bracket_operations_of("()"), 2U);
    EXPECT_EQ(bracket_operations_of("([{}])"), 6U);
    EXPECT_EQ(bracket_operations_of("match x { }"), 2U);
    EXPECT_EQ(bracket_operations_of("f(a\nb)"), 2U);
    // An unmatched closer is not an operation.
    EXPECT_EQ(bracket_operations_of(")"), 0U);
    EXPECT_EQ(bracket_operations_of("}"), 0U);
    EXPECT_EQ(bracket_operations_of("}{"), 1U);
    EXPECT_EQ(bracket_operations_of("( ]"), 1U);
    EXPECT_EQ(bracket_operations_of("( { )"), 2U);
    EXPECT_EQ(bracket_operations_of("[ )"), 1U);
    EXPECT_EQ(bracket_operations_of("( [ ) ]"), 3U);
    EXPECT_EQ(bracket_operations_of("[ }"), 1U);
    EXPECT_EQ(bracket_operations_of("{{}"), 3U);
    // A } that closes parens inside its brace counts each pop.
    EXPECT_EQ(bracket_operations_of("{ ( }"), 4U);
    EXPECT_EQ(bracket_operations_of("{ ( [ ( }"), 8U);
    EXPECT_EQ(bracket_operations_of("{ { ( }\na\n.b\n}"), 6U);
    // Brackets in a comment, a string or an error are not brackets.
    EXPECT_EQ(bracket_operations_of("// ( { [\n\"(\" /* ) */ '(' &"), 0U);
}

// The count of units of the deep and long inputs below. The scan is one pass, so doubling the
// count doubles bytes_examined.
constexpr std::size_t kHuge = 100000;

// Lexes make(kHuge) and make(2 * kHuge), where make(count) is count units of some input. Each
// bytes_examined stays within four steps a byte, and doubling the count doubles it. Returns the
// first result.
template <typename Make> [[nodiscard]] nex::LexResult expect_linear_in_count(Make make) {
    const std::string small = make(kHuge);
    const std::string large = make(2 * kHuge);
    nex::LexResult small_result = lex_text(small);
    const nex::LexResult large_result = lex_text(large);
    const auto small_count = small_result.stats.bytes_examined;
    const auto large_count = large_result.stats.bytes_examined;
    EXPECT_LE(small_count, 4 * small.size());
    EXPECT_LE(large_count, 4 * large.size());
    const double ratio = static_cast<double>(large_count) / static_cast<double>(small_count);
    EXPECT_GT(ratio, 1.9);
    EXPECT_LT(ratio, 2.1);
    return small_result;
}

[[nodiscard]] std::string repeated(std::string_view unit, std::size_t count) {
    std::string text;
    text.reserve(unit.size() * count);
    for (std::size_t index = 0; index < count; ++index) {
        text += unit;
    }
    return text;
}

[[nodiscard]] std::ptrdiff_t count_kind(const nex::LexResult& result, Kind kind) {
    return std::ranges::count(result.tokens, kind, &Token::kind);
}

TEST(LexerNewlines, ManyLinesAreLinear) {
    const nex::LexResult lf =
        expect_linear_in_count([](std::size_t count) { return repeated("a\n", count); });
    // The break after the last name is no nl: 100,000 names and 99,999 breaks.
    EXPECT_EQ(count_kind(lf, Kind::nl), 99999);
    EXPECT_EQ(count_kind(lf, Kind::ident), 100000);
    const nex::LexResult crlf =
        expect_linear_in_count([](std::size_t count) { return repeated("a\r\n", count); });
    EXPECT_EQ(count_kind(crlf, Kind::nl), 99999);
    // Blank lines and comments collapse into one nl, and are still read once.
    const nex::LexResult blank = expect_linear_in_count(
        [](std::size_t count) { return "a" + repeated("\n\n// c\n/* d\n*/\n", count) + "b"; });
    EXPECT_EQ(count_kind(blank, Kind::nl), 1);
}

TEST(LexerNewlines, ADeepStackOfParensAndBracketsIsOneOperationAnOpener) {
    const nex::LexResult open =
        expect_linear_in_count([](std::size_t count) { return repeated("(", count); });
    EXPECT_EQ(open.stats.bracket_operations, kHuge);
    EXPECT_EQ(open.tokens.size(), kHuge + 1);
    // Closed again, one pop each.
    const nex::LexResult closed = expect_linear_in_count(
        [](std::size_t count) { return repeated("(", count) + repeated(")", count); });
    EXPECT_EQ(closed.stats.bracket_operations, 2 * kHuge);
    // Every break in them is suppressed.
    const nex::LexResult lines =
        expect_linear_in_count([](std::size_t count) { return repeated("[\n", count); });
    EXPECT_EQ(lines.stats.bracket_operations, kHuge);
    EXPECT_EQ(count_kind(lines, Kind::nl), 0);
}

TEST(LexerNewlines, ADeepStackOfBracesIsOneOperationAnOpener) {
    const nex::LexResult open =
        expect_linear_in_count([](std::size_t count) { return repeated("{", count); });
    EXPECT_EQ(open.stats.bracket_operations, kHuge);
    const nex::LexResult lines =
        expect_linear_in_count([](std::size_t count) { return repeated("{\n", count); });
    EXPECT_EQ(lines.stats.bracket_operations, kHuge);
    EXPECT_EQ(count_kind(lines, Kind::nl), 0);
    // One } closes every ( open inside its brace: each is popped once, so this is still linear.
    const nex::LexResult healed =
        expect_linear_in_count([](std::size_t count) { return "{" + repeated("(", count) + "}"; });
    EXPECT_EQ(healed.stats.bracket_operations, 2 * (kHuge + 1));
}

// A match keyword that finds no brace is one increment of the counter of its own bracket, and is
// never looked at again: no rescan, so n of them are n steps.
TEST(LexerNewlines, ManyMatchKeywordsThatNeverMeetABraceAreLinear) {
    const nex::LexResult result =
        expect_linear_in_count([](std::size_t count) { return repeated("match ", count); });
    EXPECT_EQ(count_kind(result, Kind::kw_match), static_cast<std::ptrdiff_t>(kHuge));
    EXPECT_EQ(result.stats.bracket_operations, 0U);
    // With a line break after each: match ends a line like any word, so the breaks are nl tokens.
    const nex::LexResult lines =
        expect_linear_in_count([](std::size_t count) { return repeated("match\n", count); });
    EXPECT_EQ(count_kind(lines, Kind::kw_match), static_cast<std::ptrdiff_t>(kHuge));
    EXPECT_EQ(count_kind(lines, Kind::nl), static_cast<std::ptrdiff_t>(kHuge - 1));
    EXPECT_EQ(lines.stats.bracket_operations, 0U);
}

// A match keyword is counted at its own bracket depth, so n nested "match {" make n match bodies,
// and a line that starts with . in the innermost is an arm: one nl. With one brace more, the last
// brace has no match to claim it, and the dot joins. Both are linear.
TEST(LexerNewlines, ManyNestedMatchBodiesAreClaimedInLinearTime) {
    const nex::LexResult claimed = expect_linear_in_count(
        [](std::size_t count) { return repeated("match { ", count) + "a\n.b"; });
    EXPECT_EQ(count_kind(claimed, Kind::nl), 1);
    EXPECT_EQ(claimed.stats.bracket_operations, kHuge);
    const nex::LexResult one_more = expect_linear_in_count(
        [](std::size_t count) { return repeated("match { ", count) + "{ a\n.b"; });
    EXPECT_EQ(count_kind(one_more, Kind::nl), 0);
    EXPECT_EQ(one_more.stats.bracket_operations, kHuge + 1);
    // n matches at one depth and n braces after them claim only the first brace: the others are
    // inside it, at another depth.
    const nex::LexResult flat = expect_linear_in_count([](std::size_t count) {
        return repeated("match ", count) + repeated("{ ", count) + "a\n.b";
    });
    EXPECT_EQ(count_kind(flat, Kind::nl), 0);
    EXPECT_EQ(flat.stats.bracket_operations, kHuge);
}

// The tokens after which the lexer must emit no nl, by kind, listed again here on purpose so that
// the property below does not use the lexer's own table.
constexpr std::array kContinuationKinds{
    Kind::comma,       Kind::dot,           Kind::arrow,         Kind::fat_arrow,
    Kind::equal,       Kind::colon,         Kind::kw_from,       Kind::kw_catch,
    Kind::dot_dot,     Kind::plus,          Kind::minus,         Kind::star,
    Kind::slash,       Kind::percent,       Kind::equal_equal,   Kind::bang_equal,
    Kind::less,        Kind::less_equal,    Kind::greater_equal, Kind::amp_amp,
    Kind::pipe_pipe,   Kind::plus_equal,    Kind::minus_equal,   Kind::star_equal,
    Kind::slash_equal, Kind::percent_equal,
};

// What every nl of every source satisfies, whatever the brackets are: it is not first, not last,
// not next to another nl (lex_text checks those), it does not follow a continuation token or {,
// it does not precede }, and it spans the first break of its run: an LF, or a CR LF, with no LF
// between the token before it and its first byte. And the stack's count: each opener is pushed
// once and popped at most once.
// The nl at index spans a break, the first of its run: nothing between the token before it and its
// first byte is an LF.
void expect_nl_spans_first_break(std::string_view text, const Token& before, const Token& nl) {
    const std::string_view line_break = text.substr(nl.begin, nl.end - nl.begin);
    EXPECT_TRUE(line_break == "\n" || line_break == "\r\n") << hex(text);
    EXPECT_FALSE(text.substr(before.end, nl.begin - before.end).contains('\n')) << hex(text);
}

void expect_nl_token_properties(std::string_view text, std::span<const Token> tokens,
                                std::size_t index) {
    ASSERT_GT(index, 0U);
    ASSERT_LT(index + 1, tokens.size());
    const Token& before = tokens[index - 1];
    EXPECT_NE(before.kind, Kind::l_brace) << hex(text);
    EXPECT_NE(tokens[index + 1].kind, Kind::r_brace) << hex(text);
    EXPECT_FALSE(std::ranges::contains(kContinuationKinds, before.kind)) << hex(text);
    expect_nl_spans_first_break(text, before, tokens[index]);
}

[[nodiscard]] constexpr bool is_opener(Kind kind) noexcept {
    return kind == Kind::l_paren || kind == Kind::l_bracket || kind == Kind::l_brace;
}

void expect_newline_properties(std::string_view text, const nex::LexResult& result) {
    for (std::size_t index = 0; index < result.tokens.size(); ++index) {
        if (result.tokens[index].kind == Kind::nl) {
            expect_nl_token_properties(text, result.tokens, index);
        }
    }
    const auto openers = static_cast<std::uint64_t>(std::ranges::count_if(
        result.tokens, [](const Token& token) { return is_opener(token.kind); }));
    EXPECT_GE(result.stats.bracket_operations, openers) << hex(text);
    EXPECT_LE(result.stats.bracket_operations, 2 * openers) << hex(text);
}

TEST(LexerNewlines, RandomSourcesPlaceTheirNlTokensByTheRules) {
    std::seed_seq seed{0x6E6C31U, 0x726E64U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        const std::string text = random_source(rng);
        expect_newline_properties(text, lex_text(text));
    }
}

// Pieces that make brackets, match, catch, dots and the continuation tokens meet at random.
constexpr std::array kSoupPieces{
    "a",    "x", "1", "match", "catch", "from",    "return",   "(",  ")",  "[",
    "]",    "{", "}", ".",     "..",    ",",       "=>",       "=",  "->", ":",
    "+",    ">", "|", "||",    "// c",  "/* c */", "/* c\n*/", "\n", "\n", "\n",
    "\r\n", " ", " ", "\r",    "\"",    "&",       "'",
};

[[nodiscard]] std::string random_soup(std::mt19937_64& rng) {
    const std::size_t count = rng() % 41U;
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += kSoupPieces.at(rng() % kSoupPieces.size());
        if ((rng() % 3U) == 0U) {
            text += ' ';
        }
    }
    return text;
}

TEST(LexerNewlines, RandomTokenSoupsPlaceTheirNlTokensByTheRules) {
    std::seed_seq seed{0x736F75U, 0x703233U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        const std::string text = random_soup(rng);
        expect_newline_properties(text, lex_text(text));
    }
}

// The same source in LF and in CR LF form: the same tokens at shifted offsets. Lone CRs are left
// out, because the conversion adds a CR before every LF and would turn one into a CR LF break.
TEST(LexerNewlines, RandomSoupsGiveTheSameTokensInLfAndCrlfForm) {
    std::seed_seq seed{0x63726C66U, 0x323032U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 5000; ++round) {
        std::string text = random_soup(rng);
        std::erase(text, '\r');
        const std::vector<Token> lf_tokens = tokens_of(text);
        EXPECT_EQ(tokens_of(crlf_form(text)), crlf_tokens(text, lf_tokens)) << hex(text);
    }
}

// An error token next to the rules: it is a token like any other.
TEST(LexerNewlines, AnErrorTokenNextToOperatorsAndBrackets) {
    expect_lexed("a + &\nb", "id + err NL id", std::to_array<std::uint64_t>({1}));
    expect_lexed("{ &\nb }", "{ err NL id }", std::to_array<std::uint64_t>({1}));
    expect_shape("( & )\n", "( err )");
}

TEST(LexerNewlines, NestedMatchesAndTheTokensAroundALeadingDot) {
    // The inner match body closes, and the outer body is innermost again: .c is an arm.
    expect_lexed("match x {\n.a => match y {\n.b => 1\n}\n.c => 2\n}",
                 "match id { . id => match id { . id => int } NL . id => int }",
                 std::to_array<std::uint64_t>({4}));
    expect_lexed("f(match x catch { g() } {\n.a => 1\n.b => 2\n})",
                 "id ( match id catch { id ( ) } { . id => int NL . id => int } )",
                 std::to_array<std::uint64_t>({2}));
    // .5 is a dot and then an int: a float has its digits first, so rule 5 joins the line.
    expect_lexed("a\n.5", "id . int", {});
    // A comment directly before the leading dot does not hide it.
    expect_lexed("a // c\n.b", "id . id", {});
    // A CR in a block comment is content, so the comment holds no break, and the LF after it is the
    // nl.
    expect_lexed("a /* x\r*/\nb", "id NL id", std::to_array<std::uint64_t>({1}));
}

// The nl between the | that closes catch |e| and the { is kept, and the { is still a catch block:
// the lookbehind skips nl tokens. For a file with a break there the parser rejects the nl (and
// NL before { is not allowed), so which way the { is read is arbitrary. This pins it: the brace is
// plain, so the second arm joins the first.
TEST(LexerNewlines, ABreakBetweenACatchCaptureAndItsBraceIsKeptAndTheBraceStaysACatchBlock) {
    expect_lexed("match x catch |e|\n{\n.a => 1\n.b => 2\n}",
                 "match id catch | id | NL { . id => int . id => int }",
                 std::to_array<std::uint64_t>({1}));
}

// An independent oracle for the nl tokens of balanced sources. A source is built piece by piece, so
// the oracle knows which pieces are tokens and which hold a break, and it walks them with its own
// bracket stack of characters. It has no match keyword (the one rule that needs the claim logic)
// and no unmatched closer, so every nl it expects is by rules 1 to 5 alone, and the lexer's
// deviation for } never applies.
struct Piece {
    std::string text;
    bool is_token;
    bool has_break;
};

constexpr std::array kOracleAtoms{"a", "b", "x", "1", "_", "return", "else",  ">",
                                  "?", "!", "|", ";", "^", "@",      "throws"};

[[nodiscard]] std::string_view random_token(std::mt19937_64& rng) {
    // Half of the tokens are continuation tokens, so that rule 4 is met often.
    if (rng() % 2U == 0U) {
        return kContinuationSpellings.at(rng() % kContinuationSpellings.size());
    }
    return kOracleAtoms.at(rng() % kOracleAtoms.size());
}

constexpr std::array kOracleSeparators{" ",  "\n",      "\n\n",     "// c\n",
                                       "  ", "/* c */", "/* c\n*/", " \t "};

// A space, which keeps tokens apart, and up to two more blanks, comments or breaks.
void add_separator(std::mt19937_64& rng, std::vector<Piece>& pieces) {
    pieces.push_back(Piece{.text = " ", .is_token = false, .has_break = false});
    for (std::size_t extra = rng() % 3U; extra > 0; --extra) {
        const std::string_view text = kOracleSeparators.at(rng() % kOracleSeparators.size());
        pieces.push_back(
            Piece{.text = std::string{text}, .is_token = false, .has_break = text.contains('\n')});
    }
}

// The pieces of a source that is bracket-balanced and nests properly: openers are tracked on an
// explicit stack, and the closers that remain are added at the end.
[[nodiscard]] std::vector<Piece> random_balanced_pieces(std::mt19937_64& rng) {
    constexpr std::array kPairs{std::pair{"(", ")"}, std::pair{"[", "]"}, std::pair{"{", "}"}};
    std::vector<Piece> pieces;
    std::vector<std::string_view> closers;
    add_separator(rng, pieces);
    for (std::size_t step = rng() % 30U; step > 0; --step) {
        const std::uint64_t pick = rng() % 10U;
        std::string_view text;
        if (pick < 2U && closers.size() < 4U) {
            const auto& [opener, closer] = kPairs.at(rng() % kPairs.size());
            text = opener;
            closers.emplace_back(closer);
        } else if (pick < 4U && !closers.empty()) {
            text = closers.back();
            closers.pop_back();
        } else {
            text = random_token(rng);
        }
        pieces.push_back(Piece{.text = std::string{text}, .is_token = true, .has_break = false});
        add_separator(rng, pieces);
    }
    while (!closers.empty()) {
        pieces.push_back(
            Piece{.text = std::string{closers.back()}, .is_token = true, .has_break = false});
        closers.pop_back();
        add_separator(rng, pieces);
    }
    return pieces;
}

[[nodiscard]] std::string text_of(std::span<const Piece> pieces) {
    std::string text;
    for (const Piece& piece : pieces) {
        text += piece.text;
    }
    return text;
}

// Whether a break before next, after previous, in a bracket stack of open characters, is an nl.
[[nodiscard]] bool oracle_keeps_break(std::span<const char> open, std::string_view previous,
                                      std::string_view next) {
    if (previous.empty()) {
        return false;  // rule 1
    }
    if (!open.empty() && (open.back() == '(' || open.back() == '[')) {
        return false;  // rule 2
    }
    if (previous == "{" || next == "}") {
        return false;  // rule 3
    }
    const bool continues =
        std::ranges::any_of(kContinuationSpellings,
                            [previous](std::string_view spelling) { return spelling == previous; });
    return !continues && next != ".";  // rules 4 and 5, with no match body
}

// For each token piece, whether an nl comes directly before it.
[[nodiscard]] std::vector<bool> oracle_nl_flags(std::span<const Piece> pieces) {
    std::vector<bool> flags;
    std::vector<char> open;
    std::string_view previous;
    bool pending = false;
    for (const Piece& piece : pieces) {
        if (!piece.is_token) {
            pending = pending || piece.has_break;
            continue;
        }
        flags.push_back(pending && oracle_keeps_break(open, previous, piece.text));
        pending = false;
        if (piece.text == "(" || piece.text == "[" || piece.text == "{") {
            open.push_back(piece.text.front());
        } else if (piece.text == ")" || piece.text == "]" || piece.text == "}") {
            open.pop_back();
        }
        previous = piece.text;
    }
    return flags;
}

// For each token of the lexer that is not an nl, whether an nl comes directly before it. The
// oracle knows the five rules and not recovery rule R (lexer_recovery_test.cpp), whose item keyword
// the atoms include ("@"), so the flags are those of the stream with the rule off. What holds for
// every file (the file, the one eof, the token extents, the placement of the nl tokens) is checked
// on the stream with the rule on, which lex_text lexes, and on the stream with the rule off.
[[nodiscard]] std::vector<bool> lexed_nl_flags(std::string_view text) {
    std::vector<bool> flags;
    bool after_nl = false;
    static_cast<void>(lex_text(std::string{text}));
    const auto fixture = nex_test::make_fixture(std::string{text});
    const nex::LexResult result =
        nex::lex(fixture.map, fixture.id, nex::LexOptions{.recovery = false}).value();
    EXPECT_EQ(std::ranges::count(result.tokens, Kind::eof, &Token::kind), 1) << hex(text);
    expect_token_extents(result.tokens, text.size());
    expect_nl_placement(result.tokens);
    for (const Token& token : result.tokens) {
        if (token.kind == Kind::eof) {
            continue;
        }
        EXPECT_NE(token.kind, Kind::error) << hex(text);
        if (token.kind == Kind::nl) {
            after_nl = true;
        } else {
            flags.push_back(after_nl);
            after_nl = false;
        }
    }
    return flags;
}

TEST(LexerNewlines, BalancedSourcesHaveTheNlTokensOfAnIndependentOracle) {
    std::seed_seq seed{0x6F7261U, 0x636C65U};
    std::mt19937_64 rng{seed};
    std::size_t with_nl = 0;
    for (int round = 0; round < 20000; ++round) {
        const std::vector<Piece> pieces = random_balanced_pieces(rng);
        const std::string text = text_of(pieces);
        const std::vector<bool> expected = oracle_nl_flags(pieces);
        const std::vector<bool> lf = lexed_nl_flags(text);
        EXPECT_EQ(lf, expected) << hex(text);
        EXPECT_EQ(lexed_nl_flags(crlf_form(text)), expected) << hex(text);
        with_nl += std::ranges::count(expected, true) > 0 ? 1U : 0U;
    }
    // The generator reaches the rules: many sources have an nl, and many have none.
    EXPECT_GT(with_nl, 3000U);
    EXPECT_LT(with_nl, 19000U);
}

}  // namespace
