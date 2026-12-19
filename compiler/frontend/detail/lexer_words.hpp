// The words of the lexer: the one table of keywords and reserved words, and the kind of a whole
// name. Included by lexer.cpp alone: the table has internal linkage on purpose (with external
// linkage the lexer was slower), so a second includer would break the one-definition rule.
#pragma once

#include "frontend/token.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace nex::detail {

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

}  // namespace nex::detail
