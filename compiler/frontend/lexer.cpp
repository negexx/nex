#include "frontend/lexer.hpp"

#include "frontend/diagnostic_list.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex {

namespace {

constexpr std::string_view kInvalidUtf8Message = "invalid UTF-8 byte sequence";
constexpr std::string_view kNumberRunMessage = "number runs into a letter, digit or underscore";
constexpr std::string_view kNoDigitsMessage = "0x or 0b must be directly followed by a digit";
constexpr std::string_view kUnknownEscapeMessage = "unknown string escape";
constexpr std::string_view kUnterminatedStringMessage = "unterminated string";
constexpr std::string_view kCharacterLiteralMessage = "character literals are not in the grammar";
// The characters that make an escape with a backslash: n r t 0 \ and ".
constexpr std::string_view kStringEscapes{"nrt0\\\""};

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

// The radix of a number: decimal, or one of the prefixed forms 0b and 0x.
enum class Radix { decimal, binary, hexadecimal };

[[nodiscard]] constexpr bool is_digit_of(char character, Radix radix) noexcept {
    switch (radix) {
        case Radix::decimal:
            return is_digit(character);
        case Radix::binary:
            return character == '0' || character == '1';
        case Radix::hexadecimal:
            return is_digit(character) || (character >= 'a' && character <= 'f') ||
                   (character >= 'A' && character <= 'F');
    }
    std::unreachable();
}

// The open brackets the lexer keeps on its stack. A brace that a match keyword has claimed is a
// match body, and any other brace is a plain one.
enum class Bracket { paren, bracket, brace, match_body };

[[nodiscard]] constexpr bool is_brace(Bracket bracket) noexcept {
    return bracket == Bracket::brace || bracket == Bracket::match_body;
}

// One open bracket, and how many match keywords were seen directly inside it that no brace of the
// same depth has claimed yet.
struct Frame {
    Bracket bracket;
    std::size_t unclaimed_matches;
};

// The first line break of a run of line breaks, blanks and comments: an LF, or a CR LF.
struct LineBreak {
    std::size_t begin;
    std::size_t end;
};

// The continuation tokens of rule 4 of the reference: no nl after one of them. The list is closed.
// It has no ">", which also closes a type argument list, and no "|" (a catch capture) or "?".
constexpr std::array kContinuations{
    TokenKind::comma,         TokenKind::dot,           TokenKind::arrow,
    TokenKind::fat_arrow,     TokenKind::equal,         TokenKind::colon,
    TokenKind::kw_from,       TokenKind::kw_catch,      TokenKind::dot_dot,
    TokenKind::plus,          TokenKind::minus,         TokenKind::star,
    TokenKind::slash,         TokenKind::percent,       TokenKind::equal_equal,
    TokenKind::bang_equal,    TokenKind::less,          TokenKind::less_equal,
    TokenKind::greater_equal, TokenKind::amp_amp,       TokenKind::pipe_pipe,
    TokenKind::plus_equal,    TokenKind::minus_equal,   TokenKind::star_equal,
    TokenKind::slash_equal,   TokenKind::percent_equal,
};

// The tokens that start an item and are never anything else: the next-token set of recovery rule R.
// "test" is left out because it is contextual, an ident to the lexer, and "static", "let", "var"
// and the others start no item. A switch, not a table to search: the test runs at every line break.
[[nodiscard]] constexpr bool starts_item(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::kw_pub:
        case TokenKind::kw_fn:
        case TokenKind::kw_struct:
        case TokenKind::kw_enum:
        case TokenKind::kw_interface:
        case TokenKind::kw_impl:
        case TokenKind::kw_import:
        case TokenKind::kw_type:
        case TokenKind::kw_const:
        case TokenKind::kw_comptime:
        case TokenKind::at:
            return true;
        default:
            return false;
    }
}

// The four tokens before the "{" of a catch block that has a capture: catch |name|.
constexpr std::array kCatchCapture{TokenKind::kw_catch, TokenKind::pipe, TokenKind::ident,
                                   TokenKind::pipe};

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

// What a string or a character literal has been found to hold, as its body is scanned.
struct Body {
    // A malformed token is one error token. A well-formed one is a string_lit.
    bool malformed = false;
    // The literal's own diagnostic is given: its first own problem. Later own problems have none.
    bool own_reported = false;
};

class Lexer {
public:
    Lexer(std::string_view text, FileId file, bool recovery, DiagnosticList& diagnostics)
        : text_{text}, file_{file}, recovery_{recovery}, diagnostics_{diagnostics} {}

    [[nodiscard]] LexResult run() {
        skip_byte_order_mark();
        while (position_ < text_.size()) {
            scan_one();
        }
        // SourceMap rejects text above UINT32_MAX bytes, so every offset here fits in 32 bits.
        // A line break still waiting is after the last token of the file: rule 1, no nl.
        const auto end = static_cast<std::uint32_t>(text_.size());
        tokens_.push_back(Token{.kind = TokenKind::eof, .begin = end, .end = end});
        return LexResult{
            .file = file_, .tokens = std::move(tokens_), .diagnostics = {}, .stats = stats_};
    }

private:
    // The byte at index, which must be inside the text. Every look at the source goes through here
    // or through utf8_sequence_at, so the count of examined bytes is complete.
    [[nodiscard]] char byte_at(std::size_t index) noexcept {
        ++stats_.bytes_examined;
        return text_[index];
    }

    // True when the byte after the one at the scan position is expected.
    [[nodiscard]] bool next_is(char expected) noexcept {
        return position_ + 1 < text_.size() && byte_at(position_ + 1) == expected;
    }

    // The one adapter to support/utf8.hpp: the length of the well-formed sequence that starts at
    // index, or nullopt when the bytes there are ill-formed. Counts the bytes it looked at.
    [[nodiscard]] std::optional<std::size_t> utf8_sequence_at(std::size_t index) noexcept {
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
    // bytes, and every offset is at most the size of the text. Every token but eof, and so every
    // error token, comes through here: the line break since the last token is settled first, with
    // this token as the next one, and then the bracket stack sees the token.
    void emit(TokenKind kind, std::size_t begin, std::size_t end) {
        settle_line_break(kind);
        track_brackets(kind);
        remember(kind);
        push_token(kind, begin, end);
    }

    void push_token(TokenKind kind, std::size_t begin, std::size_t end) {
        tokens_.push_back(Token{.kind = kind,
                                .begin = static_cast<std::uint32_t>(begin),
                                .end = static_cast<std::uint32_t>(end)});
    }

    // A line break is not a token until the next token shows whether a rule suppresses it. A run of
    // line breaks, blanks and comments keeps its first break: the nl spans that one.
    void note_line_break(std::size_t begin, std::size_t end) {
        if (!pending_break_) {
            pending_break_ = LineBreak{.begin = begin, .end = end};
        }
    }

    // The nl of the pending line break, if any, which comes before the next token. The rules are
    // those of the reference, "Newlines and statement continuation", in its order. An error token
    // is a token like any other here: an nl follows it, and it is neither a continuation token nor
    // a dot. The nl before a ) or ] is kept unless rule 2 drops it: only } is exempt by rule 3.
    // Recovery rule R, when it applies, keeps the break whatever the rules say.
    void settle_line_break(TokenKind next) {
        const std::optional<LineBreak> line_break = std::exchange(pending_break_, std::nullopt);
        if (!line_break || !seen_token_) {
            return;
        }
        const bool suppressed = breaks_are_suppressed(next);
        if (recovery_applies(next)) {
            recover(suppressed);
        } else if (suppressed) {
            return;
        }
        push_token(TokenKind::nl, line_break->begin, line_break->end);
    }

    // Recovery rule R, for invalid input only: a line break before an item keyword, with no brace
    // or match body open. No valid program has an open ( or [ there, or a match keyword that waits
    // for its brace, or a continuation token before an item. Tokens are never added, only the nl
    // of a real line break, so the spans stay real source ranges.
    [[nodiscard]] bool recovery_applies(TokenKind next) const noexcept {
        return recovery_ && braces_open_ == 0 && starts_item(next);
    }

    // Pops every open ( and [, which are all of the stack when no brace is open, and forgets the
    // match keywords of the module level, so a match head that lost its brace cannot claim the
    // brace of the next item. Each pop is a counted bracket operation, as for any pop. The break
    // counts when the rules would have dropped it, or when a match keyword was forgotten.
    void recover(bool suppressed) {
        if (suppressed || base_unclaimed_matches_ != 0) {
            ++stats_.recovery_breaks;
        }
        while (!stack_.empty()) {
            pop();
        }
        base_unclaimed_matches_ = 0;
    }

    // Rule 1, no nl before the first token, is the seen_token_ test of the caller.
    [[nodiscard]] bool breaks_are_suppressed(TokenKind next) const noexcept {
        const std::optional<Bracket> innermost = innermost_bracket();
        // Rule 2: the innermost open bracket is ( or [.
        if (innermost == Bracket::paren || innermost == Bracket::bracket) {
            return true;
        }
        // Rule 3: directly after { or directly before }.
        const TokenKind previous = recent_.back();
        if (previous == TokenKind::l_brace || next == TokenKind::r_brace) {
            return true;
        }
        // Rule 4: after a continuation token. It is checked before rule 5.
        if (std::ranges::contains(kContinuations, previous)) {
            return true;
        }
        // Rule 5: before a line that starts with ".", except in a match body, where it is an arm.
        return next == TokenKind::dot && innermost != Bracket::match_body;
    }

    [[nodiscard]] std::optional<Bracket> innermost_bracket() const noexcept {
        return stack_.empty() ? std::nullopt : std::optional{stack_.back().bracket};
    }

    // The tokens before the one that is being added, not counting nl tokens.
    void remember(TokenKind kind) {
        seen_token_ = true;
        std::ranges::rotate(recent_, std::next(recent_.begin()));
        recent_.back() = kind;
    }

    // The counter of match keywords that wait for a brace, at the depth of the innermost bracket.
    [[nodiscard]] std::size_t& unclaimed_matches() {
        return stack_.empty() ? base_unclaimed_matches_ : stack_.back().unclaimed_matches;
    }

    // Keeps the stack of open brackets. Each opener is pushed once and each push is popped at most
    // once, so the work is linear in the tokens whatever the nesting. A closer that does not close
    // the innermost bracket does nothing: ")" and "]" pop only a paren or a bracket on top. The
    // one exception is "}", which closes every ( and [ still open inside the brace it closes, since
    // a } cannot sit inside a ( in a valid file and an unclosed ( must not hide the lines of the
    // rest of the brace. With no brace open it does nothing. A match keyword adds one to the
    // counter of its own depth, and a "{" at that depth takes one off and becomes a match body,
    // unless it opens a catch block.
    void track_brackets(TokenKind kind) {
        switch (kind) {
            case TokenKind::kw_match:
                ++unclaimed_matches();
                break;
            case TokenKind::l_paren:
                push(Bracket::paren);
                break;
            case TokenKind::l_bracket:
                push(Bracket::bracket);
                break;
            case TokenKind::l_brace:
                open_brace();
                break;
            case TokenKind::r_paren:
                pop_if(Bracket::paren);
                break;
            case TokenKind::r_bracket:
                pop_if(Bracket::bracket);
                break;
            case TokenKind::r_brace:
                close_brace();
                break;
            default:
                break;
        }
    }

    // A { is a match body when a match at its depth is waiting and it opens no catch block.
    void open_brace() {
        std::size_t& waiting = unclaimed_matches();
        if (waiting > 0 && !opens_catch_block()) {
            --waiting;
            push(Bracket::match_body);
        } else {
            push(Bracket::brace);
        }
    }

    // The token before the { is catch, or it is the | that ends catch |name|.
    [[nodiscard]] bool opens_catch_block() const noexcept {
        return recent_.back() == TokenKind::kw_catch || recent_ == kCatchCapture;
    }

    void push(Bracket bracket) {
        stack_.push_back(Frame{.bracket = bracket, .unclaimed_matches = 0});
        braces_open_ += is_brace(bracket) ? 1U : 0U;
        ++stats_.bracket_operations;
    }

    void pop() {
        braces_open_ -= is_brace(stack_.back().bracket) ? 1U : 0U;
        stack_.pop_back();
        ++stats_.bracket_operations;
    }

    void pop_if(Bracket bracket) {
        if (innermost_bracket() == bracket) {
            pop();
        }
    }

    void close_brace() {
        if (braces_open_ == 0) {
            return;
        }
        while (!is_brace(stack_.back().bracket)) {
            pop();
        }
        pop();
    }

    void report(std::string_view message, std::size_t begin, std::size_t end) {
        const Span at{.file = file_,
                      .begin = static_cast<std::uint32_t>(begin),
                      .end = static_cast<std::uint32_t>(end)};
        if (!diagnostics_.get().admit(at)) {
            return;
        }
        diagnostics_.get().add(Diagnostic{
            .code = codes::kMalformedToken,
            .severity = Severity::error,
            .message = std::string{message},
            .primary = at,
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

    // Reports the file's first ill-formed UTF-8 sequence, at its lead byte, whatever token holds
    // it. Every call marks its sequence as seen, so a later one is not reported.
    void report_invalid_utf8(std::size_t at) {
        if (!std::exchange(invalid_utf8_seen_, true)) {
            report(kInvalidUtf8Message, at, at + 1);
        }
    }

    // A literal's own problem, such as an unknown escape or no closing quote. It makes the literal
    // malformed. The first own problem of the literal is reported, as the scan meets it, and a
    // later one has no diagnostic.
    void report_own_problem(Body& body, std::string_view message, std::size_t begin,
                            std::size_t end) {
        body.malformed = true;
        if (!body.own_reported) {
            body.own_reported = true;
            report(message, begin, end);
        }
    }

    void scan_one() {
        const char current = byte_at(position_);
        if (current == ' ' || current == '\t') {
            ++position_;
        } else if (current == '\n') {
            note_line_break(position_, position_ + 1);
            ++position_;
        } else if (current == '\r') {
            scan_carriage_return();
        } else if (current == '/' && next_is('/')) {
            skip_line_comment();
        } else if (current == '/' && next_is('*')) {
            // A block comment that holds a line break counts as a line break at its position.
            if (const std::optional<LineBreak> line_break = skip_block_comment()) {
                note_line_break(line_break->begin, line_break->end);
            }
        } else if (is_name_start(current)) {
            scan_word();
        } else if (is_digit(current)) {
            scan_number();
        } else if (current == '"') {
            scan_string();
        } else if (current == '\'') {
            scan_quote();
        } else if (const std::optional<Punctuation> punctuation = scan_punctuation(current)) {
            emit(punctuation->kind, position_, position_ + punctuation->length);
            position_ += punctuation->length;
        } else {
            scan_bad_character(current);
        }
    }

    // CR LF is a line break, and one nl spans both bytes. A CR with no LF is an error.
    void scan_carriage_return() {
        if (next_is('\n')) {
            note_line_break(position_, position_ + 2);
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
    [[nodiscard]] Punctuation one_or_two(TokenKind single, char second, TokenKind pair) noexcept {
        if (next_is(second)) {
            return Punctuation{.kind = pair, .length = 2};
        }
        return Punctuation{.kind = single, .length = 1};
    }

    // True when the byte at index exists and is expected. Counts the look.
    [[nodiscard]] bool byte_is(std::size_t index, char expected) noexcept {
        return index < text_.size() && byte_at(index) == expected;
    }

    // True when the byte at index exists and is a digit of radix. Counts the look.
    [[nodiscard]] bool digit_at(std::size_t index, Radix radix) noexcept {
        return index < text_.size() && is_digit_of(byte_at(index), radix);
    }

    // True when the byte at index exists and is a letter, a digit or "_": the bytes a number may
    // not run into. Counts the look.
    [[nodiscard]] bool name_part_at(std::size_t index) noexcept {
        return index < text_.size() && is_name_part(byte_at(index));
    }

    // The end of the digits of radix that start at index. An underscore is allowed only between
    // two digits. Returns index when no digit starts there.
    [[nodiscard]] std::size_t digits_end(std::size_t index, Radix radix) noexcept {
        if (!digit_at(index, radix)) {
            return index;
        }
        std::size_t end = index + 1;
        for (;;) {
            if (digit_at(end, radix)) {
                ++end;
            } else if (byte_is(end, '_') && digit_at(end + 1, radix)) {
                end += 2;
            } else {
                return end;
            }
        }
    }

    // The end of an exponent at index: e or E, an optional sign, then decimal digits. Returns index
    // when no exponent starts there.
    [[nodiscard]] std::size_t exponent_end(std::size_t index) noexcept {
        if (!byte_is(index, 'e') && !byte_is(index, 'E')) {
            return index;
        }
        std::size_t digits = index + 1;
        if (byte_is(digits, '+') || byte_is(digits, '-')) {
            ++digits;
        }
        return digit_at(digits, Radix::decimal) ? digits_end(digits, Radix::decimal) : index;
    }

    // A number that starts with a digit: an INT_LIT or a FLOAT_LIT of the grammar, or a malformed
    // run. The grammar's token is the longest one that matches at the start. What follows it is
    // decided by finish_number.
    void scan_number() {
        const std::size_t begin = position_;
        if (byte_is(begin, '0') && byte_is(begin + 1, 'x')) {
            scan_prefixed_number(begin, Radix::hexadecimal);
        } else if (byte_is(begin, '0') && byte_is(begin + 1, 'b')) {
            scan_prefixed_number(begin, Radix::binary);
        } else {
            scan_decimal_number(begin);
        }
    }

    // 0x or 0b and the digits of that radix. With no digit right after the prefix, the number is
    // malformed.
    void scan_prefixed_number(std::size_t begin, Radix radix) {
        const std::size_t digits_begin = begin + 2;
        const std::size_t end = digits_end(digits_begin, radix);
        if (end == digits_begin) {
            malformed_number(kNoDigitsMessage, begin, digits_begin, false);
        } else {
            finish_number(begin, end, TokenKind::int_lit, false);
        }
    }

    // Digits, then an optional point and digits, then an optional exponent. The point is taken
    // only when a digit follows it, and the exponent only when a digit follows its e and the
    // optional sign.
    void scan_decimal_number(std::size_t begin) {
        std::size_t end = digits_end(begin, Radix::decimal);
        TokenKind kind = TokenKind::int_lit;
        if (byte_is(end, '.') && digit_at(end + 1, Radix::decimal)) {
            end = digits_end(end + 1, Radix::decimal);
            kind = TokenKind::float_lit;
        }
        const std::size_t exponent_stop = exponent_end(end);
        if (exponent_stop != end) {
            end = exponent_stop;
            kind = TokenKind::float_lit;
        }
        finish_number(begin, end, kind, true);
    }

    // The grammar's token from begin to valid_end. A letter, a digit or "_" right after it makes
    // the number malformed. Otherwise the token is kind, and the next character starts the next
    // token.
    void finish_number(std::size_t begin, std::size_t valid_end, TokenKind kind, bool decimal) {
        if (name_part_at(valid_end)) {
            malformed_number(kNumberRunMessage, begin, valid_end, decimal);
            return;
        }
        emit(kind, begin, valid_end);
        position_ = valid_end;
    }

    // One malformed number: one error token over the run from begin, and one diagnostic at the
    // first character of the number. The run starts at from.
    void malformed_number(std::string_view message, std::size_t begin, std::size_t from,
                          bool decimal) {
        const std::size_t end = malformed_number_end(from, decimal);
        malformed(message, begin, end, begin + 1);
        position_ = end;
    }

    // The end of a malformed number's run, from the index from. It takes every letter, digit and
    // "_", and for a decimal number a sign right after an e or E of the run. A radix number has no
    // exponent, so its sign is not taken.
    [[nodiscard]] std::size_t malformed_number_end(std::size_t from, bool decimal) noexcept {
        std::size_t end = from;
        while (name_part_at(end) ||
               (decimal && end > from && (byte_is(end, '+') || byte_is(end, '-')) &&
                (byte_is(end - 1, 'e') || byte_is(end - 1, 'E')))) {
            ++end;
        }
        return end;
    }

    // A string literal: the quote, the body and the closing quote. A line break or the end of the
    // file before the closing quote leaves the string unterminated, which is an own problem found
    // last. A malformed string is one error token over everything scanned. Its own problems give
    // it one diagnostic, the first met. An ill-formed byte in it has its diagnostic only as the
    // file's first one, and then it is reported whatever else the string holds.
    void scan_string() {
        const std::size_t opening = position_;
        Body body;
        bool closed = false;
        position_ = opening + 1;
        while (position_ < text_.size()) {
            const char current = byte_at(position_);
            if (current == '"') {
                closed = true;
                ++position_;
                break;
            }
            if (current == '\n' || current == '\r') {
                break;
            }
            scan_string_character(current, body);
        }
        if (!closed) {
            report_own_problem(body, kUnterminatedStringMessage, opening, opening + 1);
        }
        emit(body.malformed ? TokenKind::error : TokenKind::string_lit, opening, position_);
    }

    // One character of a string body at the scan position, which is neither the closing quote nor
    // a line break. A backslash and the character after it are an escape when that character is in
    // kStringEscapes. A backslash before a line break, or at the end of the file, is not an escape:
    // it is one byte, and the string is then unterminated. Otherwise the backslash is an unknown
    // escape, and the character after it is scanned on its own. An ill-formed byte is one byte of
    // the body, reported as the file's first one when it is, as report_invalid_utf8 decides.
    void scan_string_character(char current, Body& body) {
        if (current == '\\' && position_ + 1 < text_.size()) {
            const char next = byte_at(position_ + 1);
            if (next == '\n' || next == '\r') {
                ++position_;
                return;
            }
            if (kStringEscapes.contains(next)) {
                position_ += 2;
                return;
            }
            report_own_problem(body, kUnknownEscapeMessage, position_, position_ + 1);
            ++position_;
            return;
        }
        if (is_ascii(current)) {
            ++position_;
            return;
        }
        const std::optional<std::size_t> length = utf8_sequence_at(position_);
        if (length) {
            position_ += *length;
            return;
        }
        body.malformed = true;
        report_invalid_utf8(position_);
        ++position_;
    }

    // A single quote. Character literals are not in the grammar, so the quote and the text up to a
    // closing quote on the same line are one error token, with one diagnostic of its own at the
    // opening quote. With no closing quote before the line break or the end of the file, the quote
    // alone is the token. An ill-formed byte inside a closed one is reported after the quote's
    // diagnostic, when it is the file's first ill-formed sequence.
    void scan_quote() {
        const std::size_t opening = position_;
        std::size_t at = opening + 1;
        bool closed = false;
        std::optional<std::size_t> first_ill_formed;
        while (at < text_.size()) {
            const char current = byte_at(at);
            if (current == '\'') {
                closed = true;
                break;
            }
            if (current == '\n' || current == '\r') {
                break;
            }
            if (is_ascii(current)) {
                ++at;
            } else {
                const std::optional<std::size_t> length = utf8_sequence_at(at);
                if (!length && !first_ill_formed) {
                    first_ill_formed = at;
                }
                at += length.value_or(1);
            }
        }
        if (!closed) {
            malformed(kCharacterLiteralMessage, opening, opening + 1, opening + 1);
            position_ = opening + 1;
            return;
        }
        malformed(kCharacterLiteralMessage, opening, at + 1, opening + 1);
        if (first_ill_formed) {
            report_invalid_utf8(*first_ill_formed);
        }
        position_ = at + 1;
    }

    // A character that starts no token: a control character, a non-ASCII character, ill-formed
    // UTF-8, or one of & # $ ~ and the backtick.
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
    // outermost "/*" to the end of the file, reported at that "/*", and holds no line break: the
    // result is empty. Otherwise the result is the first line break in the comment, if it holds
    // one, which is an LF, with the CR before it when that is there. A CR with no LF is comment
    // content here (a block_char of the reference), not a line break and not an error.
    [[nodiscard]] std::optional<LineBreak> skip_block_comment() {
        const std::size_t opening = position_;
        std::size_t depth = 0;
        std::optional<LineBreak> first_break;
        bool after_carriage_return = false;
        while (position_ < text_.size()) {
            const char current = byte_at(position_);
            if (current == '\n' && !first_break) {
                first_break = LineBreak{.begin = position_ - (after_carriage_return ? 1U : 0U),
                                        .end = position_ + 1};
            }
            after_carriage_return = current == '\r';
            if (current == '/' && next_is('*')) {
                ++depth;
                position_ += 2;
            } else if (current == '*' && next_is('/')) {
                position_ += 2;
                if (--depth == 0) {
                    return first_break;
                }
            } else {
                skip_comment_character(current);
            }
        }
        malformed("unterminated block comment", opening, text_.size(), opening + 2);
        return std::nullopt;
    }

    std::string_view text_;
    FileId file_;
    bool recovery_;
    std::size_t position_ = 0;
    bool invalid_utf8_seen_ = false;
    // The line break that has been seen since the last token, which the next token turns into an nl
    // or drops.
    std::optional<LineBreak> pending_break_;
    // Whether any token has been added, for rule 1.
    bool seen_token_ = false;
    // The kinds of the last four tokens, not counting nl, oldest first. Before four tokens exist
    // the missing ones are eof, which no test looks for.
    std::array<TokenKind, 4> recent_{TokenKind::eof, TokenKind::eof, TokenKind::eof,
                                     TokenKind::eof};
    // The open brackets, innermost last: at most one entry for each opener of the text.
    std::vector<Frame> stack_;
    // The match keywords at the depth of no bracket that no brace has claimed yet.
    std::size_t base_unclaimed_matches_ = 0;
    // How many entries of the stack are braces or match bodies, so that a } with no brace open can
    // see that it has nothing to close without a scan.
    std::size_t braces_open_ = 0;
    std::vector<Token> tokens_;
    std::reference_wrapper<DiagnosticList> diagnostics_;
    LexStats stats_;
};

}  // namespace

std::expected<LexResult, SourceError> lex_into(const SourceMap& map, FileId file, bool recovery,
                                               DiagnosticList& diagnostics) {
    const std::expected<std::string_view, SourceError> text = map.text(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    return Lexer{*text, file, recovery, diagnostics}.run();
}

std::expected<LexResult, SourceError> lex(const SourceMap& map, FileId file, LexOptions options) {
    DiagnosticList diagnostics{options.max_diagnostics};
    std::expected<LexResult, SourceError> result =
        lex_into(map, file, options.recovery, diagnostics);
    if (result) {
        result->diagnostics = std::move(diagnostics).take();
    }
    return result;
}

}  // namespace nex
