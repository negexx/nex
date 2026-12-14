// The lexer, step by step through the lexical grammar of docs/language/reference.md: names,
// keywords, punctuation with longest match, comments, the byte order mark and the malformed
// tokens that need no number or string. The ill-formed UTF-8 position is checked against
// first_invalid_utf8 as an oracle.
#include "frontend/lexer.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex::Token;
using nex::TokenKind;

constexpr std::string_view kInvalidUtf8Message = "invalid UTF-8 byte sequence";

[[nodiscard]] constexpr Token tok(TokenKind kind, std::uint32_t begin, std::uint32_t end) {
    return Token{.kind = kind, .begin = begin, .end = end};
}

// Lexes text, and checks what holds for every file: the result names the file, and the tokens end
// with exactly one eof token, an empty range at the end of the text.
[[nodiscard]] nex::LexResult lex_text(std::string text) {
    const std::size_t size = text.size();
    const auto fixture = nex_test::make_fixture(std::move(text));
    nex::LexResult result = nex::lex(fixture.map, fixture.id).value();
    EXPECT_EQ(result.file, fixture.id);
    EXPECT_EQ(std::ranges::count(result.tokens, TokenKind::eof, &Token::kind), 1);
    if (!result.tokens.empty()) {
        const auto end = static_cast<std::uint32_t>(size);
        EXPECT_EQ(result.tokens.back(), tok(TokenKind::eof, end, end));
    }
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

void expect_tokens(std::string_view text, const std::vector<Token>& expected) {
    SCOPED_TRACE(std::string{text});
    EXPECT_EQ(tokens_of(std::string{text}), expected);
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
        expect_tokens(text, {tok(kind, 0, size)});
        // Surrounded by spaces and by names.
        expect_tokens(std::string{" "} + std::string{text} + " ", {tok(kind, 1, 1 + size)});
        expect_tokens("a" + std::string{text} + "b",
                      {tok(TokenKind::ident, 0, 1), tok(kind, 1, 1 + size),
                       tok(TokenKind::ident, 1 + size, 2 + size)});
    }
}

TEST(Lexer, LongestMatchWins) {
    expect_tokens("..", {tok(TokenKind::dot_dot, 0, 2)});
    // "..." is not a token: it is ".." then ".".
    expect_tokens("...", {tok(TokenKind::dot_dot, 0, 2), tok(TokenKind::dot, 2, 3)});
    expect_tokens("....", {tok(TokenKind::dot_dot, 0, 2), tok(TokenKind::dot_dot, 2, 4)});
    expect_tokens("a..b", {tok(TokenKind::ident, 0, 1), tok(TokenKind::dot_dot, 1, 3),
                           tok(TokenKind::ident, 3, 4)});
    // There is no shift or arrow-like token beyond the table.
    expect_tokens(">>", {tok(TokenKind::greater, 0, 1), tok(TokenKind::greater, 1, 2)});
    expect_tokens("<-", {tok(TokenKind::less, 0, 1), tok(TokenKind::minus, 1, 2)});
    expect_tokens("-=>", {tok(TokenKind::minus_equal, 0, 2), tok(TokenKind::greater, 2, 3)});
    expect_tokens("==>", {tok(TokenKind::equal_equal, 0, 2), tok(TokenKind::greater, 2, 3)});
    expect_tokens("=>=", {tok(TokenKind::fat_arrow, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("===", {tok(TokenKind::equal_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("!==", {tok(TokenKind::bang_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("<==", {tok(TokenKind::less_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens(">==", {tok(TokenKind::greater_equal, 0, 2), tok(TokenKind::equal, 2, 3)});
    expect_tokens("|||", {tok(TokenKind::pipe_pipe, 0, 2), tok(TokenKind::pipe, 2, 3)});
    expect_tokens("&&&", {tok(TokenKind::amp_amp, 0, 2), tok(TokenKind::error, 2, 3)});
    expect_tokens("->>", {tok(TokenKind::arrow, 0, 2), tok(TokenKind::greater, 2, 3)});
    expect_tokens("=>>", {tok(TokenKind::fat_arrow, 0, 2), tok(TokenKind::greater, 2, 3)});
}

TEST(Lexer, EveryKeywordIsItsOwnKind) {
    for (const auto& [text, kind] : kKeywords) {
        const auto size = static_cast<std::uint32_t>(text.size());
        expect_tokens(text, {tok(kind, 0, size)});
        // A longer name is a name, and a different case is a name.
        expect_tokens(std::string{text} + "x", {tok(TokenKind::ident, 0, size + 1)});
        expect_tokens(std::string{text} + "_", {tok(TokenKind::ident, 0, size + 1)});
        expect_tokens(std::string{text} + "1", {tok(TokenKind::ident, 0, size + 1)});
        expect_tokens("x" + std::string{text}, {tok(TokenKind::ident, 0, size + 1)});
        std::string upper{text};
        upper.front() = static_cast<char>(upper.front() - 'a' + 'A');
        expect_tokens(upper, {tok(TokenKind::ident, 0, size)});
    }
}

TEST(Lexer, EveryReservedWordIsReserved) {
    for (const std::string_view text : kReservedWords) {
        const auto size = static_cast<std::uint32_t>(text.size());
        expect_tokens(text, {tok(TokenKind::reserved_word, 0, size)});
        expect_tokens(std::string{text} + "s", {tok(TokenKind::ident, 0, size + 1)});
        expect_tokens("_" + std::string{text}, {tok(TokenKind::ident, 0, size + 1)});
    }
}

TEST(Lexer, ContextualWordsAreOrdinaryNames) {
    expect_tokens("read edit take test assert",
                  {tok(TokenKind::ident, 0, 4), tok(TokenKind::ident, 5, 9),
                   tok(TokenKind::ident, 10, 14), tok(TokenKind::ident, 15, 19),
                   tok(TokenKind::ident, 20, 26)});
    // Words that no document defines as forms or types are names too.
    for (const std::string_view text :
         {"while", "loop", "break", "continue", "u8", "Option", "usize"}) {
        expect_tokens(text, {tok(TokenKind::ident, 0, static_cast<std::uint32_t>(text.size()))});
    }
    expect_tokens("option.take()", {tok(TokenKind::ident, 0, 6), tok(TokenKind::dot, 6, 7),
                                    tok(TokenKind::ident, 7, 11), tok(TokenKind::l_paren, 11, 12),
                                    tok(TokenKind::r_paren, 12, 13)});
}

TEST(Lexer, NamesAreAsciiLettersDigitsAndUnderscores) {
    expect_tokens("a", {tok(TokenKind::ident, 0, 1)});
    expect_tokens("user_id", {tok(TokenKind::ident, 0, 7)});
    expect_tokens("Point2D", {tok(TokenKind::ident, 0, 7)});
    expect_tokens("Z9_z", {tok(TokenKind::ident, 0, 4)});
    expect_tokens("a b", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 2, 3)});
    expect_tokens("a\tb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 2, 3)});
}

TEST(Lexer, LoneUnderscoreIsATokenAndOtherUnderscoreNamesAreNames) {
    expect_tokens("_", {tok(TokenKind::underscore, 0, 1)});
    expect_tokens("_x", {tok(TokenKind::ident, 0, 2)});
    expect_tokens("__", {tok(TokenKind::ident, 0, 2)});
    expect_tokens("___", {tok(TokenKind::ident, 0, 3)});
    expect_tokens("_1", {tok(TokenKind::ident, 0, 2)});
    expect_tokens("_ _", {tok(TokenKind::underscore, 0, 1), tok(TokenKind::underscore, 2, 3)});
    expect_tokens("_,_", {tok(TokenKind::underscore, 0, 1), tok(TokenKind::comma, 1, 2),
                          tok(TokenKind::underscore, 2, 3)});
}

TEST(Lexer, ByteOrderMarkAtTheStartIsSkippedAndOffsetsCountIt) {
    expect_tokens("\xEF\xBB\xBF"
                  "ab",
                  {tok(TokenKind::ident, 3, 5)});
    expect_tokens("\xEF\xBB\xBF", {});
    expect_tokens("\xEF\xBB\xBF // c\n"
                  "x",
                  {tok(TokenKind::ident, 9, 10)});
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
    expect_tokens("a // note\nb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 10, 11)});
    expect_tokens("a // note\r\nb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 11, 12)});
    expect_tokens("a /// doc\nb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 10, 11)});
    // A //! line is an ordinary line comment.
    expect_tokens("//! expect: pass\nx", {tok(TokenKind::ident, 17, 18)});
    // A comment at the end of the file with no line break.
    expect_tokens("a // end", {tok(TokenKind::ident, 0, 1)});
    expect_tokens("//", {});
    expect_tokens("///", {});
    // A comment hides punctuation, and strings are not lexed inside it.
    expect_tokens("// ( ) \" ' &", {});
    // A division is not a comment.
    expect_tokens("a / b", {tok(TokenKind::ident, 0, 1), tok(TokenKind::slash, 2, 3),
                            tok(TokenKind::ident, 4, 5)});
    expect_tokens("a /= b", {tok(TokenKind::ident, 0, 1), tok(TokenKind::slash_equal, 2, 4),
                             tok(TokenKind::ident, 5, 6)});
}

TEST(Lexer, BlockCommentsNest) {
    expect_tokens("a /* x */ b", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 10, 11)});
    expect_tokens("/* outer /* nested */ still a comment */x", {tok(TokenKind::ident, 40, 41)});
    expect_tokens("/**/x", {tok(TokenKind::ident, 4, 5)});
    expect_tokens("/***/x", {tok(TokenKind::ident, 5, 6)});
    expect_tokens("/* a\nb\r\nc */x", {tok(TokenKind::ident, 12, 13)});
    expect_tokens("/* // line */x", {tok(TokenKind::ident, 13, 14)});
    expect_tokens("// /* not a block\nx", {tok(TokenKind::ident, 18, 19)});
    expect_tokens("/* /* */ */ /* */", {});
    // "/*/" opens a comment, and the slash does not close it.
    expect_tokens("/*/ x */y", {tok(TokenKind::ident, 8, 9)});
    EXPECT_TRUE(lex_text("/* outer /* nested */ still a comment */").diagnostics.empty());
}

TEST(Lexer, LineBreaksAreSkippedForNow) {
    // Step 3 adds the nl token. Until then a line break is whitespace.
    expect_tokens("a\nb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 2, 3)});
    expect_tokens("a\r\nb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::ident, 3, 4)});
    EXPECT_TRUE(lex_text("a\r\nb\n").diagnostics.empty());
}

TEST(Lexer, ALoneCarriageReturnEndsALineComment) {
    // "// a" is the comment. The CR with no LF after it is its own error, then lexing goes on.
    const auto result = lex_text("// a\rb");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(result.diagnostics.front().code, nex::codes::kMalformedToken);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 4U);
    EXPECT_EQ(span_of(result.diagnostics.front()).end, 5U);
    expect_tokens("// a\rb", {tok(TokenKind::error, 4, 5), tok(TokenKind::ident, 5, 6)});
}

TEST(Lexer, ALoneCarriageReturnInABlockCommentIsCommentText) {
    // The reference's block_char is any scalar value that does not begin "/*" or "*/", and a CR
    // with no LF is not a line break. It is content: no diagnostic, no token.
    EXPECT_TRUE(lex_text("/* a\rb */x").diagnostics.empty());
    expect_tokens("/* a\rb */x", {tok(TokenKind::ident, 9, 10)});
    expect_tokens("/*\r*/x", {tok(TokenKind::ident, 5, 6)});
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
    expect_tokens("a & b", {tok(TokenKind::ident, 0, 1), tok(TokenKind::error, 2, 3),
                            tok(TokenKind::ident, 4, 5)});
    expect_tokens("a\rb", {tok(TokenKind::ident, 0, 1), tok(TokenKind::error, 1, 2),
                           tok(TokenKind::ident, 2, 3)});
    expect_tokens(
        "a\xC3\xA9"
        "b",
        {tok(TokenKind::ident, 0, 1), tok(TokenKind::error, 1, 3), tok(TokenKind::ident, 3, 4)});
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
    expect_tokens("// \xE2\nx", {tok(TokenKind::ident, 5, 6)});
    // The same before the "*/" that closes a block comment.
    const auto block = lex_text("/* \xE2*/x");
    ASSERT_EQ(block.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(block.diagnostics.front()).begin, 3U);
    expect_tokens("/* \xE2*/x", {tok(TokenKind::ident, 6, 7)});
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
        out += kDigits[value >> 4U];
        out += kDigits[value & 0xFU];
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

// body has no LF or CR. It is checked in a line comment, in code (after a space) and in a block
// comment, where the lexer reads the same bytes by different paths.
void expect_agrees_with_the_oracle(std::string_view body) {
    expect_agrees_in_context("//", body, "");
    expect_agrees_in_context(" ", body, "");
    expect_agrees_in_context("/*", body, "*/");
}

TEST(Lexer, UtfOracleEveryOneByteInput) {
    for (int first = 0; first < 256; ++first) {
        if (first == '\n' || first == '\r') {
            continue;
        }
        const std::string body{static_cast<char>(first)};
        expect_agrees_with_the_oracle(body);
    }
}

TEST(Lexer, UtfOracleEveryTwoByteInput) {
    for (int first = 0; first < 256; ++first) {
        for (int second = 0; second < 256; ++second) {
            if (first == '\n' || first == '\r' || second == '\n' || second == '\r') {
                continue;
            }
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
    for (const std::string_view unit : {"abc ", "// x\n", "/* x */", "&", "..", "\x80"}) {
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
    for (std::size_t index = 0; index < first.diagnostics.size(); ++index) {
        EXPECT_EQ(first.diagnostics[index].message, second.diagnostics[index].message);
        EXPECT_EQ(span_of(first.diagnostics[index]).begin,
                  span_of(second.diagnostics[index]).begin);
    }
    EXPECT_EQ(first.stats.bytes_examined, second.stats.bytes_examined);
}

}  // namespace
