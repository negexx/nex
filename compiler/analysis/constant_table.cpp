#include "analysis/constant_table.hpp"

#include "analysis/integer.hpp"
#include "frontend/lexer.hpp"
#include "frontend/token.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace nex::analysis {

namespace {

// nullopt: over 64 bits.
[[nodiscard]] std::optional<ConstantInteger> signed_integer(std::string_view digits,
                                                            bool negative) {
    const std::optional<detail::ExactInteger> value = detail::ExactInteger::parse(digits);
    const std::optional<std::uint64_t> magnitude = value ? value->as_unsigned() : std::nullopt;
    if (!magnitude) {
        return std::nullopt;
    }
    return ConstantInteger{.magnitude = *magnitude, .negative = negative && *magnitude != 0};
}

// The character that a backslash and this one stand for.
[[nodiscard]] constexpr char escaped(char character) noexcept {
    switch (character) {
        case 'n':
            return '\n';
        case 'r':
            return '\r';
        case 't':
            return '\t';
        case '0':
            return '\0';
        default:
            return character;  // a backslash or a quote
    }
}

}  // namespace

std::optional<ConstantInteger> integer_literal(std::string_view text) {
    // Most literals are one token, which needs no lexer.
    if (const std::optional<ConstantInteger> plain = signed_integer(text, false)) {
        return plain;
    }
    SourceMap map;
    const auto file = map.add("literal", std::string{text});
    const auto lexed = file ? lex(map, *file) : std::unexpected{file.error()};
    if (!lexed) {
        return std::nullopt;
    }
    bool negative = false;
    for (const Token& token : lexed->tokens) {
        if (token.kind == TokenKind::minus) {
            negative = true;
        } else if (token.kind == TokenKind::int_lit) {
            return signed_integer(text.substr(token.begin, token.end - token.begin), negative);
        }
    }
    return std::nullopt;
}

std::string text_literal(std::string_view token) {
    std::string text;
    if (token.size() < 2) {
        return text;
    }
    const std::string_view body = token.substr(1, token.size() - 2);
    text.reserve(body.size());
    for (std::size_t at = 0; at < body.size(); ++at) {
        if (body[at] == '\\' && at + 1 < body.size()) {
            ++at;
            text += escaped(body[at]);
        } else {
            text += body[at];
        }
    }
    return text;
}

}  // namespace nex::analysis
