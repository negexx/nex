// The lexer, step by step through the lexical grammar of docs/language/reference.md: names,
// keywords, punctuation with longest match, comments, the byte order mark, numbers, strings,
// character quotes and the malformed tokens of each. The ill-formed UTF-8 position is checked
// against first_invalid_utf8 as an oracle, in comments, in code and in strings.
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

// Every token but the last is non-empty, ends no later than the next one begins, and lies inside
// the text. The last token is eof, which lex_text checks.
void expect_token_extents(const std::vector<Token>& tokens, std::size_t size) {
    const auto text_end = static_cast<std::uint32_t>(size);
    for (std::size_t index = 0; index + 1 < tokens.size(); ++index) {
        const Token& token = tokens[index];
        EXPECT_LT(token.begin, token.end);
        EXPECT_LE(token.end, tokens[index + 1].begin);
        EXPECT_LE(token.end, text_end);
    }
}

// Lexes text, and checks what holds for every file: the result names the file, the tokens end
// with exactly one eof token, an empty range at the end of the text, and the other tokens have
// the extents that expect_token_extents describes.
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
    expect_token_extents(result.tokens, size);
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

// body has no LF or CR. It is checked in a line comment, in code (after a space), in a block
// comment, where the lexer reads the same bytes by different paths, in a string literal, after an
// unknown escape (the string's own problem, which must not hide the byte), and in a character
// literal. A string body with a quote or backslash, and a quote body with a quote, would end the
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
    for (std::size_t index = 0; index < first.diagnostics.size(); ++index) {
        EXPECT_EQ(first.diagnostics[index].message, second.diagnostics[index].message);
        EXPECT_EQ(span_of(first.diagnostics[index]).begin,
                  span_of(second.diagnostics[index]).begin);
    }
    EXPECT_EQ(first.stats.bytes_examined, second.stats.bytes_examined);
}

// Numbers. The rules are the reference's Literals section, and where it is silent the test that
// pins a result states the rule.

TEST(Lexer, IntegerLiteralsOfEachRadix) {
    expect_tokens("4_096", {tok(TokenKind::int_lit, 0, 5)});
    expect_tokens("0", {tok(TokenKind::int_lit, 0, 1)});
    // There is no octal prefix: a leading zero is an ordinary decimal digit.
    expect_tokens("007", {tok(TokenKind::int_lit, 0, 3)});
    expect_tokens("0b1010_0101", {tok(TokenKind::int_lit, 0, 11)});
    expect_tokens("0b0", {tok(TokenKind::int_lit, 0, 3)});
    expect_tokens("0xFF", {tok(TokenKind::int_lit, 0, 4)});
    expect_tokens("0xdead_BEEF", {tok(TokenKind::int_lit, 0, 11)});
    expect_tokens("0x0_1", {tok(TokenKind::int_lit, 0, 5)});
}

TEST(Lexer, FloatLiterals) {
    expect_tokens("1_000.5", {tok(TokenKind::float_lit, 0, 7)});
    expect_tokens("2.5e-3", {tok(TokenKind::float_lit, 0, 6)});
    expect_tokens("1e9", {tok(TokenKind::float_lit, 0, 3)});
    expect_tokens("2.5E+3", {tok(TokenKind::float_lit, 0, 6)});
    expect_tokens("1e1_0", {tok(TokenKind::float_lit, 0, 5)});
    expect_tokens("1_0.0_1", {tok(TokenKind::float_lit, 0, 7)});
    expect_tokens("0.5", {tok(TokenKind::float_lit, 0, 3)});
}

// A point after a number belongs to it only when a digit follows the point: "1." is 1 and then
// ".", and "0..n" is 0, "..", n.
TEST(Lexer, APointJoinsANumberOnlyWhenADigitFollowsIt) {
    expect_tokens("1.", {tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot, 1, 2)});
    expect_tokens(".5", {tok(TokenKind::dot, 0, 1), tok(TokenKind::int_lit, 1, 2)});
    expect_tokens("0..n", {tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot_dot, 1, 3),
                           tok(TokenKind::ident, 3, 4)});
    expect_tokens("1..2", {tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot_dot, 1, 3),
                           tok(TokenKind::int_lit, 3, 4)});
    expect_tokens("1+2,3", {tok(TokenKind::int_lit, 0, 1), tok(TokenKind::plus, 1, 2),
                            tok(TokenKind::int_lit, 2, 3), tok(TokenKind::comma, 3, 4),
                            tok(TokenKind::int_lit, 4, 5)});
    // The reference's rejected lines, as the lexer sees them: the point of "1." is a dot, and the
    // parser rejects the line. ".5" is a dot and an integer.
    expect_tokens("let x = 1.", {tok(TokenKind::kw_let, 0, 3), tok(TokenKind::ident, 4, 5),
                                 tok(TokenKind::equal, 6, 7), tok(TokenKind::int_lit, 8, 9),
                                 tok(TokenKind::dot, 9, 10)});
    expect_tokens("let y = .5", {tok(TokenKind::kw_let, 0, 3), tok(TokenKind::ident, 4, 5),
                                 tok(TokenKind::equal, 6, 7), tok(TokenKind::dot, 8, 9),
                                 tok(TokenKind::int_lit, 9, 10)});
}

// What ends a numeric run, when no letter, digit or "_" follows the token. The grammar's token is
// the longest that matches at the start. A float takes its point, and its exponent, only when a
// digit follows them. A radix literal takes no point and no exponent. The next character then
// starts the next token.
TEST(Lexer, WhatEndsANumericRun) {
    // 1.5.2 is the float 1.5, a dot (no digit joins it) and the integer 2.
    expect_tokens("1.5.2", {tok(TokenKind::float_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                            tok(TokenKind::int_lit, 4, 5)});
    // 1.e3 has no digit after the point: the integer 1, a dot and the name e3.
    expect_tokens("1.e3", {tok(TokenKind::int_lit, 0, 1), tok(TokenKind::dot, 1, 2),
                           tok(TokenKind::ident, 2, 4)});
    expect_tokens("0b1.0", {tok(TokenKind::int_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                            tok(TokenKind::int_lit, 4, 5)});
    expect_tokens("0x1.8", {tok(TokenKind::int_lit, 0, 3), tok(TokenKind::dot, 3, 4),
                            tok(TokenKind::int_lit, 4, 5)});
    // 1e5.5: the exponent ends the float, and the point after it is a dot.
    expect_tokens("1e5.5", {tok(TokenKind::float_lit, 0, 3), tok(TokenKind::dot, 3, 4),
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
    expect_tokens("0x_e+1", {tok(TokenKind::error, 0, 4), tok(TokenKind::plus, 4, 5),
                             tok(TokenKind::int_lit, 5, 6)});
    expect_tokens("0x1ge+", {tok(TokenKind::error, 0, 5), tok(TokenKind::plus, 5, 6)});
    expect_tokens("0b1e+", {tok(TokenKind::error, 0, 4), tok(TokenKind::plus, 4, 5)});
    const auto binary = lex_text("0b1e+");
    ASSERT_EQ(binary.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(binary.diagnostics.front()).begin, 0U);
    // A hex e is a digit, so the 0xFFe is a whole literal, and the + after it is a token of its
    // own.
    expect_tokens("0xFFe+1", {tok(TokenKind::int_lit, 0, 5), tok(TokenKind::plus, 5, 6),
                              tok(TokenKind::int_lit, 6, 7)});
    // The underscores of a decimal exponent are between digits, so the float is one token.
    expect_tokens("1_0e1_0", {tok(TokenKind::float_lit, 0, 7)});
}

// A number followed by a non-ASCII character is a number token, then the character's error token.
TEST(Lexer, ANonAsciiCharacterAfterANumberIsTheNextToken) {
    expect_tokens("1\xC3\xA9", {tok(TokenKind::int_lit, 0, 1), tok(TokenKind::error, 1, 3)});
    const auto result = lex_text("1\xC3\xA9");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).end, 3U);
}

// Strings. The escapes are \n \r \t \0 \\ and \" (Literals section). A string holds any scalar
// value except the quote, the backslash, LF and CR.

TEST(Lexer, StringLiteralsSpanTheirQuotes) {
    expect_tokens("\"\"", {tok(TokenKind::string_lit, 0, 2)});
    expect_tokens("\"abc\"", {tok(TokenKind::string_lit, 0, 5)});
    expect_tokens(R"("a""b")",
                  {tok(TokenKind::string_lit, 0, 3), tok(TokenKind::string_lit, 3, 6)});
    expect_tokens("\"a\"b", {tok(TokenKind::string_lit, 0, 3), tok(TokenKind::ident, 3, 4)});
}

TEST(Lexer, EveryEscapeIsPartOfOneString) {
    // In the third one from the end, the backslash escapes the backslash, so the quote after it
    // closes the string: a backslash before a closing quote does not take that quote.
    constexpr std::array kTexts{R"("\n")", R"("\r")", R"("\t")",        R"("\0")",
                                R"("\\")", R"("\"")", R"("say \"hi\"")"};
    for (const std::string_view text : kTexts) {
        expect_tokens(text,
                      {tok(TokenKind::string_lit, 0, static_cast<std::uint32_t>(text.size()))});
    }
}

TEST(Lexer, StringsInCode) {
    expect_tokens("let s = \"x\"",
                  {tok(TokenKind::kw_let, 0, 3), tok(TokenKind::ident, 4, 5),
                   tok(TokenKind::equal, 6, 7), tok(TokenKind::string_lit, 8, 11)});
    expect_tokens("f(\"x\", 1)", {tok(TokenKind::ident, 0, 1), tok(TokenKind::l_paren, 1, 2),
                                  tok(TokenKind::string_lit, 2, 5), tok(TokenKind::comma, 5, 6),
                                  tok(TokenKind::int_lit, 7, 8), tok(TokenKind::r_paren, 8, 9)});
}

TEST(Lexer, StringContentIsAnyScalarValueExceptQuoteBackslashAndLineBreaks) {
    // Text that is a comment, a quote or a number outside a string is content inside one.
    for (const std::string_view text :
         {"\"// x\"", "\"/* x\"", "\"'\"", "\"1_ 0x\"", "\"&\"", "\"let x\""}) {
        expect_tokens(text,
                      {tok(TokenKind::string_lit, 0, static_cast<std::uint32_t>(text.size()))});
    }
    // A tab and another control character are content. The control-character error applies
    // outside comments and strings only.
    expect_tokens("\"a\tb\"", {tok(TokenKind::string_lit, 0, 5)});
    expect_tokens("\"a\x01"
                  "b\"",
                  {tok(TokenKind::string_lit, 0, 5)});
    // The reference's example "caf\xC3\xA9\n" is one string of nine bytes.
    expect_tokens("\"caf\xC3\xA9\\n\"", {tok(TokenKind::string_lit, 0, 9)});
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
    expect_tokens("\"abc\\\nx", {tok(TokenKind::error, 0, 5), tok(TokenKind::ident, 6, 7)});
    expect_tokens("\"abc\\\r\nx", {tok(TokenKind::error, 0, 5), tok(TokenKind::ident, 7, 8)});
    // A lone CR is an error of its own, and its diagnostic comes after the string's.
    const auto lone = lex_text("\"abc\\\rx");
    ASSERT_EQ(lone.diagnostics.size(), 2U);
    EXPECT_EQ(lone.diagnostics[0].message, "unterminated string");
    EXPECT_EQ(span_of(lone.diagnostics[0]).begin, 0U);
    EXPECT_EQ(lone.diagnostics[1].message, "carriage return without line feed");
    EXPECT_EQ(span_of(lone.diagnostics[1]).begin, 5U);
    expect_tokens("\"abc\\\rx", {tok(TokenKind::error, 0, 5), tok(TokenKind::error, 5, 6),
                                 tok(TokenKind::ident, 6, 7)});
}

TEST(Lexer, AStringHasOneOwnDiagnosticAndItsFirstProblemWins) {
    // The unknown escape comes before the line break that ends the string. The diagnostic is at the
    // backslash, and the error token runs up to the line break.
    const auto escape_then_break = lex_text("\"a\\q\nb");
    ASSERT_EQ(escape_then_break.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(escape_then_break.diagnostics.front()).begin, 2U);
    expect_tokens("\"a\\q\nb", {tok(TokenKind::error, 0, 4), tok(TokenKind::ident, 5, 6)});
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
    expect_tokens("\"\x80\"", {tok(TokenKind::error, 0, 3)});
    // An unterminated string holding the byte: the byte's diagnostic is found first, and the
    // unterminated one, at the opening quote, comes at the end of the scan.
    const auto unterminated = lex_text("\"\x80");
    ASSERT_EQ(unterminated.diagnostics.size(), 2U);
    EXPECT_EQ(unterminated.diagnostics[0].message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(unterminated.diagnostics[0]).begin, 1U);
    EXPECT_EQ(unterminated.diagnostics[1].message, "unterminated string");
    EXPECT_EQ(span_of(unterminated.diagnostics[1]).begin, 0U);
    expect_tokens("\"\x80", {tok(TokenKind::error, 0, 2)});
    // A character literal holding the byte: its own diagnostic at the opening quote, then the
    // byte's, which is the file's first.
    const auto quoted = lex_text("'\x80'");
    ASSERT_EQ(quoted.diagnostics.size(), 2U);
    EXPECT_EQ(quoted.diagnostics[0].message, "character literals are not in the grammar");
    EXPECT_EQ(span_of(quoted.diagnostics[0]).begin, 0U);
    EXPECT_EQ(quoted.diagnostics[1].message, kInvalidUtf8Message);
    EXPECT_EQ(span_of(quoted.diagnostics[1]).begin, 1U);
    expect_tokens("'\x80'", {tok(TokenKind::error, 0, 3)});
    // A later ill-formed byte, in a string after the character literal, has no diagnostic.
    const auto later = lex_text("'\x80'\"\x80\"");
    ASSERT_EQ(later.diagnostics.size(), 2U);
    EXPECT_EQ(span_of(later.diagnostics[0]).begin, 0U);
    EXPECT_EQ(span_of(later.diagnostics[1]).begin, 1U);
    expect_tokens("'\x80'\"\x80\"", {tok(TokenKind::error, 0, 3), tok(TokenKind::error, 3, 6)});
}

TEST(Lexer, AStringWithALaterIllFormedByteIsAnErrorTokenWithNoDiagnostic) {
    // The comment holds the file's first ill-formed byte. The string's byte is a later one: the
    // string is an error token, and it has no diagnostic of its own.
    const auto result = lex_text("// \x80\n\"\x80\"");
    ASSERT_EQ(result.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 3U);
    expect_tokens("// \x80\n\"\x80\"", {tok(TokenKind::error, 5, 8)});
}

TEST(Lexer, AnUnterminatedStringEndsAtALoneCarriageReturnWhichIsItsOwnError) {
    // The string's error token stops before the CR. The CR is the lexical error of its own. The
    // diagnostics come in the order the lexer reports them: the string's, then the CR's.
    const auto result = lex_text("\"abc\rx");
    ASSERT_EQ(result.diagnostics.size(), 2U);
    EXPECT_EQ(span_of(result.diagnostics.front()).begin, 0U);
    EXPECT_EQ(span_of(result.diagnostics.back()).begin, 4U);
    expect_tokens("\"abc\rx", {tok(TokenKind::error, 0, 4), tok(TokenKind::error, 4, 5),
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
    expect_tokens("'x\n'", {tok(TokenKind::error, 0, 1), tok(TokenKind::ident, 1, 2),
                            tok(TokenKind::error, 3, 4)});
    // "'\''": the first quote closes at the second, so the token is quote, backslash, quote. The
    // last quote has no closing quote, so it is a token of its own.
    expect_tokens("'\\''", {tok(TokenKind::error, 0, 3), tok(TokenKind::error, 3, 4)});
    expect_tokens("'a'b", {tok(TokenKind::error, 0, 3), tok(TokenKind::ident, 3, 4)});
}

TEST(Lexer, DigitsAndQuotesInCommentsAreNotTokens) {
    expect_tokens("// 1_ 'x\n2", {tok(TokenKind::int_lit, 9, 10)});
    expect_tokens("/* 0x 'a */ 3", {tok(TokenKind::int_lit, 12, 13)});
}

TEST(Lexer, LiteralOffsetsCountTheByteOrderMark) {
    expect_tokens("\xEF\xBB\xBF"
                  "42",
                  {tok(TokenKind::int_lit, 3, 5)});
    expect_tokens("\xEF\xBB\xBF"
                  "\"x\"",
                  {tok(TokenKind::string_lit, 3, 6)});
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

}  // namespace
