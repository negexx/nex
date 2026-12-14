#include "frontend/lexer.hpp"

#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex {

namespace {

constexpr std::string_view kInvalidUtf8Message = "invalid UTF-8 byte sequence";

[[nodiscard]] constexpr bool is_letter(char character) noexcept {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
}

[[nodiscard]] constexpr bool is_digit(char character) noexcept {
    return character >= '0' && character <= '9';
}

[[nodiscard]] constexpr bool is_name_start(char character) noexcept {
    return is_letter(character) || character == '_';
}

[[nodiscard]] constexpr bool is_name_part(char character) noexcept {
    return is_name_start(character) || is_digit(character);
}

// A byte below 0x20 other than HT, LF and CR, or DEL. Those three are whitespace or a line break.
[[nodiscard]] constexpr bool is_control(char character) noexcept {
    const auto byte = static_cast<std::uint8_t>(character);
    return (byte < 0x20U && character != '\t' && character != '\n' && character != '\r') ||
           byte == 0x7FU;
}

[[nodiscard]] constexpr bool is_ascii(char character) noexcept {
    return static_cast<std::uint8_t>(character) < 0x80U;
}

struct Word {
    std::string_view spelling;
    TokenKind kind;
};

[[nodiscard]] constexpr Word word(std::string_view spelling, TokenKind kind) noexcept {
    return Word{.spelling = spelling, .kind = kind};
}

// The keywords and the reserved words. Every other name is an ident.
constexpr std::array kWords{
    word("as", TokenKind::kw_as),
    word("catch", TokenKind::kw_catch),
    word("comptime", TokenKind::kw_comptime),
    word("const", TokenKind::kw_const),
    word("else", TokenKind::kw_else),
    word("enum", TokenKind::kw_enum),
    word("false", TokenKind::kw_false),
    word("fn", TokenKind::kw_fn),
    word("for", TokenKind::kw_for),
    word("from", TokenKind::kw_from),
    word("if", TokenKind::kw_if),
    word("impl", TokenKind::kw_impl),
    word("import", TokenKind::kw_import),
    word("in", TokenKind::kw_in),
    word("interface", TokenKind::kw_interface),
    word("let", TokenKind::kw_let),
    word("match", TokenKind::kw_match),
    word("pub", TokenKind::kw_pub),
    word("return", TokenKind::kw_return),
    word("self", TokenKind::kw_self),
    word("static", TokenKind::kw_static),
    word("struct", TokenKind::kw_struct),
    word("throw", TokenKind::kw_throw),
    word("throws", TokenKind::kw_throws),
    word("true", TokenKind::kw_true),
    word("type", TokenKind::kw_type),
    word("var", TokenKind::kw_var),
    word("alignof", TokenKind::reserved_word),
    word("async", TokenKind::reserved_word),
    word("await", TokenKind::reserved_word),
    word("dyn", TokenKind::reserved_word),
    word("init", TokenKind::reserved_word),
    word("meta", TokenKind::reserved_word),
    word("nameof", TokenKind::reserved_word),
    word("offsetof", TokenKind::reserved_word),
    word("sizeof", TokenKind::reserved_word),
    word("typeof", TokenKind::reserved_word),
    word("unsafe", TokenKind::reserved_word),
    word("where", TokenKind::reserved_word),
};

// The kind of a whole name: a keyword, a reserved word, the wildcard, or an ident.
[[nodiscard]] constexpr TokenKind classify_word(std::string_view name) noexcept {
    if (name == "_") {
        return TokenKind::underscore;
    }
    const auto found = std::ranges::find(kWords, name, &Word::spelling);
    return found == kWords.end() ? TokenKind::ident : found->kind;
}

// A punctuation token that starts at the scan position.
struct Punctuation {
    TokenKind kind;
    std::size_t length;
};

class Lexer {
public:
    Lexer(std::string_view text, FileId file) : text_{text}, file_{file} {}

    [[nodiscard]] LexResult run() {
        skip_byte_order_mark();
        while (position_ < text_.size()) {
            scan_one();
        }
        // SourceMap rejects text above UINT32_MAX bytes, so every offset here fits in 32 bits.
        const auto end = static_cast<std::uint32_t>(text_.size());
        tokens_.push_back(Token{.kind = TokenKind::eof, .begin = end, .end = end});
        return LexResult{.file = file_,
                         .tokens = std::move(tokens_),
                         .diagnostics = std::move(diagnostics_),
                         .stats = stats_};
    }

private:
    // The byte at index, which must be inside the text. Every look at the source goes through here
    // or through utf8_sequence_at, so the count of examined bytes is complete.
    [[nodiscard]] char byte_at(std::size_t index) {
        ++stats_.bytes_examined;
        return text_[index];
    }

    // True when the byte after the one at the scan position is expected.
    [[nodiscard]] bool next_is(char expected) {
        return position_ + 1 < text_.size() && byte_at(position_ + 1) == expected;
    }

    // The one adapter to support/utf8.hpp: the length of the well-formed sequence that starts at
    // index, or nullopt when the bytes there are ill-formed. Counts the bytes it looked at.
    [[nodiscard]] std::optional<std::size_t> utf8_sequence_at(std::size_t index) {
        const std::optional<std::size_t> length = utf8_sequence_size(text_, index);
        stats_.bytes_examined += length.value_or(1);
        return length;
    }

    void skip_byte_order_mark() {
        if (text_.starts_with(kByteOrderMark)) {
            stats_.bytes_examined += kByteOrderMark.size();
            position_ = kByteOrderMark.size();
        }
    }

    // The casts to 32 bits here and in report are safe: SourceMap rejects text above UINT32_MAX
    // bytes, and every offset is at most the size of the text.
    void emit(TokenKind kind, std::size_t begin, std::size_t end) {
        tokens_.push_back(Token{.kind = kind,
                                .begin = static_cast<std::uint32_t>(begin),
                                .end = static_cast<std::uint32_t>(end)});
    }

    void report(std::string_view message, std::size_t begin, std::size_t end) {
        diagnostics_.push_back(Diagnostic{
            .code = codes::kMalformedToken,
            .severity = Severity::error,
            .message = std::string{message},
            .primary = Span{.file = file_,
                            .begin = static_cast<std::uint32_t>(begin),
                            .end = static_cast<std::uint32_t>(end)},
            .related = {},
            .help = std::nullopt,
        });
    }

    // One error token over [begin, end), and one diagnostic over [begin, diagnostic_end).
    void malformed(std::string_view message, std::size_t begin, std::size_t end,
                   std::size_t diagnostic_end) {
        emit(TokenKind::error, begin, end);
        report(message, begin, diagnostic_end);
    }

    // The first ill-formed UTF-8 sequence of the file is reported. Later ones are not.
    void report_invalid_utf8(std::size_t at) {
        if (!invalid_utf8_reported_) {
            invalid_utf8_reported_ = true;
            report(kInvalidUtf8Message, at, at + 1);
        }
    }

    void scan_one() {
        const char current = byte_at(position_);
        if (current == ' ' || current == '\t' || current == '\n') {
            // A line break is whitespace until the lexer produces nl tokens.
            ++position_;
        } else if (current == '\r') {
            scan_carriage_return();
        } else if (current == '/' && next_is('/')) {
            skip_line_comment();
        } else if (current == '/' && next_is('*')) {
            // Step 3 uses the result: a block comment that holds a line break counts as one.
            static_cast<void>(skip_block_comment());
        } else if (is_name_start(current)) {
            scan_word();
        } else if (const std::optional<Punctuation> punctuation = scan_punctuation(current)) {
            emit(punctuation->kind, position_, position_ + punctuation->length);
            position_ += punctuation->length;
        } else {
            scan_bad_character(current);
        }
    }

    // CR LF is a line break. A CR with no LF is an error.
    void scan_carriage_return() {
        if (next_is('\n')) {
            position_ += 2;
        } else {
            malformed("carriage return without line feed", position_, position_ + 1, position_ + 1);
            ++position_;
        }
    }

    void scan_word() {
        const std::size_t begin = position_;
        while (position_ < text_.size() && is_name_part(byte_at(position_))) {
            ++position_;
        }
        emit(classify_word(text_.substr(begin, position_ - begin)), begin, position_);
    }

    // The longest punctuation token that starts with current, or nullopt when none does.
    [[nodiscard]] std::optional<Punctuation> scan_punctuation(char current) {
        switch (current) {
            case '(':
                return Punctuation{.kind = TokenKind::l_paren, .length = 1};
            case ')':
                return Punctuation{.kind = TokenKind::r_paren, .length = 1};
            case '[':
                return Punctuation{.kind = TokenKind::l_bracket, .length = 1};
            case ']':
                return Punctuation{.kind = TokenKind::r_bracket, .length = 1};
            case '{':
                return Punctuation{.kind = TokenKind::l_brace, .length = 1};
            case '}':
                return Punctuation{.kind = TokenKind::r_brace, .length = 1};
            case ',':
                return Punctuation{.kind = TokenKind::comma, .length = 1};
            case ':':
                return Punctuation{.kind = TokenKind::colon, .length = 1};
            case ';':
                return Punctuation{.kind = TokenKind::semicolon, .length = 1};
            case '?':
                return Punctuation{.kind = TokenKind::question, .length = 1};
            case '@':
                return Punctuation{.kind = TokenKind::at, .length = 1};
            case '^':
                return Punctuation{.kind = TokenKind::caret, .length = 1};
            case '.':
                return one_or_two(TokenKind::dot, '.', TokenKind::dot_dot);
            case '-':
                if (next_is('>')) {
                    return Punctuation{.kind = TokenKind::arrow, .length = 2};
                }
                return one_or_two(TokenKind::minus, '=', TokenKind::minus_equal);
            case '=':
                if (next_is('>')) {
                    return Punctuation{.kind = TokenKind::fat_arrow, .length = 2};
                }
                return one_or_two(TokenKind::equal, '=', TokenKind::equal_equal);
            case '+':
                return one_or_two(TokenKind::plus, '=', TokenKind::plus_equal);
            case '*':
                return one_or_two(TokenKind::star, '=', TokenKind::star_equal);
            case '/':
                return one_or_two(TokenKind::slash, '=', TokenKind::slash_equal);
            case '%':
                return one_or_two(TokenKind::percent, '=', TokenKind::percent_equal);
            case '!':
                return one_or_two(TokenKind::bang, '=', TokenKind::bang_equal);
            case '<':
                return one_or_two(TokenKind::less, '=', TokenKind::less_equal);
            case '>':
                return one_or_two(TokenKind::greater, '=', TokenKind::greater_equal);
            case '|':
                return one_or_two(TokenKind::pipe, '|', TokenKind::pipe_pipe);
            case '&':
                // A single & starts no token. Only && is one.
                if (next_is('&')) {
                    return Punctuation{.kind = TokenKind::amp_amp, .length = 2};
                }
                return std::nullopt;
            default:
                return std::nullopt;
        }
    }

    // The token of one character, or of two when the next character is second.
    [[nodiscard]] Punctuation one_or_two(TokenKind single, char second, TokenKind pair) {
        if (next_is(second)) {
            return Punctuation{.kind = pair, .length = 2};
        }
        return Punctuation{.kind = single, .length = 1};
    }

    // A character that starts no token: a control character, a non-ASCII character, ill-formed
    // UTF-8, or one of & # $ ~ and the backtick. Digits and quotes land here too until the literals
    // are lexed (the next step replaces that).
    void scan_bad_character(char current) {
        if (is_ascii(current)) {
            const std::string_view message = is_control(current)
                                                 ? "control character outside a comment or string"
                                                 : "character starts no token";
            malformed(message, position_, position_ + 1, position_ + 1);
            ++position_;
            return;
        }
        const std::optional<std::size_t> length = utf8_sequence_at(position_);
        if (!length) {
            // One byte: the lead byte, or a stray one. The next byte is looked at on its own.
            emit(TokenKind::error, position_, position_ + 1);
            report_invalid_utf8(position_);
            ++position_;
            return;
        }
        malformed("non-ASCII character outside a comment or string", position_, position_ + *length,
                  position_ + *length);
        position_ += *length;
    }

    // Past one character inside a comment. A byte that is not part of a well-formed sequence is
    // one byte, and the first of those in the file is reported.
    void skip_comment_character(char current) {
        if (is_ascii(current)) {
            ++position_;
            return;
        }
        const std::optional<std::size_t> length = utf8_sequence_at(position_);
        if (!length) {
            report_invalid_utf8(position_);
        }
        position_ += length.value_or(1);
    }

    // "//" and "///" up to, and not including, the line break.
    void skip_line_comment() {
        position_ += 2;
        while (position_ < text_.size()) {
            const char current = byte_at(position_);
            if (current == '\n' || current == '\r') {
                return;
            }
            skip_comment_character(current);
        }
    }

    // A block comment, nested to any depth. One that never closes is an error token from its
    // outermost "/*" to the end of the file, reported at that "/*". The result is true when the
    // comment holds a line break, which is an LF, alone or after a CR. A CR with no LF is comment
    // content here (a block_char of the reference), not a line break and not an error.
    bool skip_block_comment() {
        const std::size_t opening = position_;
        std::size_t depth = 0;
        bool has_line_break = false;
        while (position_ < text_.size()) {
            const char current = byte_at(position_);
            has_line_break = has_line_break || current == '\n';
            if (current == '/' && next_is('*')) {
                ++depth;
                position_ += 2;
            } else if (current == '*' && next_is('/')) {
                position_ += 2;
                if (--depth == 0) {
                    return has_line_break;
                }
            } else {
                skip_comment_character(current);
            }
        }
        malformed("unterminated block comment", opening, text_.size(), opening + 2);
        return has_line_break;
    }

    std::string_view text_;
    FileId file_;
    std::size_t position_ = 0;
    bool invalid_utf8_reported_ = false;
    std::vector<Token> tokens_;
    std::vector<Diagnostic> diagnostics_;
    LexStats stats_;
};

}  // namespace

std::expected<LexResult, SourceError> lex(const SourceMap& map, FileId file) {
    const std::expected<std::string_view, SourceError> text = map.text(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    return Lexer{*text, file}.run();
}

}  // namespace nex
