// Tokens of the lexical grammar (docs/language/reference.md#lexical-grammar). A token is a kind and
// a half-open byte range of the source. It holds no text: names and literals are read back from the
// source by span.
#pragma once

#include <cstdint>

namespace nex {

enum class TokenKind {
    // Keywords, one per word of the reference.
    kw_as,
    kw_catch,
    kw_comptime,
    kw_const,
    kw_else,
    kw_enum,
    kw_false,
    kw_fn,
    kw_for,
    kw_from,
    kw_if,
    kw_impl,
    kw_import,
    kw_in,
    kw_interface,
    kw_let,
    kw_match,
    kw_pub,
    kw_return,
    kw_self,
    kw_static,
    kw_struct,
    kw_throw,
    kw_throws,
    kw_true,
    kw_type,
    kw_var,
    // Punctuation. A name says the character, or the pair of characters, it spells.
    l_paren,
    r_paren,
    l_bracket,
    r_bracket,
    l_brace,
    r_brace,
    comma,
    colon,
    semicolon,
    dot,
    dot_dot,
    arrow,
    fat_arrow,
    equal,
    plus_equal,
    minus_equal,
    star_equal,
    slash_equal,
    percent_equal,
    plus,
    minus,
    star,
    slash,
    percent,
    equal_equal,
    bang_equal,
    less,
    less_equal,
    greater,
    greater_equal,
    bang,
    amp_amp,
    pipe_pipe,
    question,
    at,
    pipe,
    caret,
    // Everything else.
    ident,
    int_lit,
    float_lit,
    string_lit,
    // One of the reserved words: never a name, and no production uses it.
    reserved_word,
    // The lone "_".
    underscore,
    // A line break that no newline rule suppresses (see lexer.hpp). It spans the first line break
    // of its run: an LF, or a CR LF. It is never first, never last and never next to another nl.
    nl,
    // A malformed run of source. It has at most one diagnostic of its own. It also has the file's
    // first ill-formed UTF-8 diagnostic when it holds that byte, and no later ill-formed byte has
    // one.
    error,
    // The end of the file, an empty range at the file size. It ends every token list.
    eof,
};

struct Token {
    TokenKind kind{TokenKind::eof};
    std::uint32_t begin{};
    std::uint32_t end{};

    friend bool operator==(const Token&, const Token&) = default;
};

}  // namespace nex
