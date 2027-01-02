// The table of accepting examples of the reference's grammar (slice 3, step 9): one or more rows
// for each of its 117 productions (see grammar_productions.hpp).
//
// A lexer row holds source text and the token kinds that the lexer must give for it, without the
// final eof, and no diagnostic. A parser row holds a fragment of source and the context that the
// fragment needs: a production such as `param` or `pattern` is not a program by itself, so the row
// names the smallest text that makes it one (the wrapper of its Context), and the program of the
// row is the wrapper's text around the fragment. The fragment is the example of the production.
// Where a row shows a production by a whole item (a `struct` for `conformance`), the fragment is
// that item and the production is the part of it that the comment of the row names.
//
// The text of a row uses LF line breaks only. The tests run each row in the LF form and in the
// CR LF form: a line break is the one thing that changes between the two.
#pragma once

#include "frontend/token.hpp"
#include "grammar_productions.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex_test {

// What surrounds the fragment of a parser row.
enum class Context : std::uint8_t {
    none,              // a lexer row: the text is lexed as it is
    module,            // whole items
    body,              // statements in the body of a function
    expression,        // `const c = <fragment>`
    type,              // `type T = <fragment>`
    pattern,           // the pattern of the arm of a match
    struct_member,     // members in the body of a struct
    enum_case,         // cases in the body of an enum
    interface_member,  // signatures in the body of an interface
    params,            // the parameters of a function
    generics,          // the generics of a function
    signature_tail,    // what follows the parameters of a function: result, from, throws
    import_path,       // the path of an import
    import_tail,       // what follows the path of an import: `.{a, b as c}`
    attribute,         // attributes before a struct
};

inline constexpr std::size_t kContextCount = 15;

struct Wrapper {
    std::string_view before;
    std::string_view after;
};

inline constexpr std::array kWrappers{
    Wrapper{.before = "", .after = ""},
    Wrapper{.before = "", .after = ""},
    Wrapper{.before = "fn host() {\n", .after = "\n}\n"},
    Wrapper{.before = "const c = ", .after = "\n"},
    Wrapper{.before = "type T = ", .after = "\n"},
    Wrapper{.before = "fn host() {\n    match x {\n        ", .after = " => 1\n    }\n}\n"},
    Wrapper{.before = "struct S {\n    ", .after = "\n}\n"},
    Wrapper{.before = "enum E {\n    ", .after = "\n}\n"},
    Wrapper{.before = "interface I {\n    ", .after = "\n}\n"},
    Wrapper{.before = "fn f(", .after = ") { }\n"},
    Wrapper{.before = "fn f", .after = "(a: T) { }\n"},
    Wrapper{.before = "fn f(input: View<u8>) ", .after = " { }\n"},
    Wrapper{.before = "import ", .after = "\n"},
    Wrapper{.before = "import m", .after = "\n"},
    Wrapper{.before = "", .after = "\nstruct S { a: u8 }\n"},
};

static_assert(kWrappers.size() == kContextCount);

struct Example {
    Production production;
    Context context;
    std::string fragment;
    // Lexer rows only: the token kinds of the fragment, not counting the eof.
    std::vector<nex::TokenKind> tokens;
};

// The program of an example, in LF form: the fragment between the wrapper's two texts.
[[nodiscard]] inline std::string program_of(const Example& example) {
    const Wrapper& wrapper = kWrappers.at(static_cast<std::size_t>(example.context));
    return std::string{wrapper.before} + example.fragment + std::string{wrapper.after};
}

namespace examples {

[[nodiscard]] inline Example lexer_row(Production production, std::string fragment,
                                       std::vector<nex::TokenKind> tokens) {
    return Example{.production = production,
                   .context = Context::none,
                   .fragment = std::move(fragment),
                   .tokens = std::move(tokens)};
}

[[nodiscard]] inline Example parser_row(Production production, Context context,
                                        std::string fragment) {
    return Example{.production = production,
                   .context = context,
                   .fragment = std::move(fragment),
                   .tokens = {}};
}

// The lexical grammar, characters and comments: source_text to token.
[[nodiscard]] inline std::vector<Example> lexical_text_rows() {
    using enum nex::TokenKind;
    // The byte order mark is three bytes. It is written apart from the word after it, so that a
    // hexadecimal digit of the word cannot join the escape.
    const std::string mark = std::string{"\xEF\xBB\xBF"};
    return {
        lexer_row(Production::source_text, "const a = 1\nfn f() {}\n",
                  {kw_const, ident, equal, int_lit, nl, kw_fn, ident, l_paren, r_paren, l_brace,
                   r_brace}),
        lexer_row(Production::bom, mark + "let", {kw_let}),
        lexer_row(Production::whitespace, "a \t b", {ident, ident}),
        // The two forms of the row are the two spellings of a line break: LF, and CR LF. The rows
        // of line_break, lf, cr and nl are one text, and only the form of the run (CR LF) tells
        // them apart; that is as far as the lexer lets a test see these four productions.
        lexer_row(Production::line_break, "a\nb", {ident, nl, ident}),
        lexer_row(Production::ht, "a\tb", {ident, ident}),
        lexer_row(Production::lf, "a\nb", {ident, nl, ident}),
        lexer_row(Production::cr, "a\nb", {ident, nl, ident}),
        lexer_row(Production::comment, "a // trailing\nb", {ident, nl, ident}),
        lexer_row(Production::doc_comment, "/// Documents the next item.\nfn f() {}",
                  {kw_fn, ident, l_paren, r_paren, l_brace, r_brace}),
        lexer_row(Production::line_comment, "// a plain comment\nfn", {kw_fn}),
        lexer_row(Production::comment_char, "// caf\xC3\xA9 \xE2\x82\xAC\nlet", {kw_let}),
        lexer_row(Production::block_comment, "/* outer /* nested */ still a comment */ a", {ident}),
        lexer_row(Production::block_char, "/* a * b / c \xC3\xA9 */ x", {ident}),
        lexer_row(Production::token, "fn f 1 \"s\" +", {kw_fn, ident, int_lit, string_lit, plus}),
    };
}

// The lexical grammar, names and keywords: IDENT to reserved_word.
[[nodiscard]] inline std::vector<Example> lexical_name_rows() {
    using enum nex::TokenKind;
    return {
        lexer_row(Production::ident, "foo _x user_id", {ident, ident, ident}),
        lexer_row(Production::ident_text, "_a1_b __", {ident, ident}),
        lexer_row(Production::letter, "aZ", {ident}),
        lexer_row(Production::digit, "x9", {ident}),
        lexer_row(Production::keyword,
                  "as catch comptime const else enum false fn for from if impl import in "
                  "interface let match pub return self static struct throw throws true type var",
                  {kw_as,        kw_catch, kw_comptime, kw_const, kw_else,   kw_enum,   kw_false,
                   kw_fn,        kw_for,   kw_from,     kw_if,    kw_impl,   kw_import, kw_in,
                   kw_interface, kw_let,   kw_match,    kw_pub,   kw_return, kw_self,   kw_static,
                   kw_struct,    kw_throw, kw_throws,   kw_true,  kw_type,   kw_var}),
        lexer_row(Production::reserved_word,
                  "alignof async await dyn init meta nameof offsetof sizeof typeof unsafe where",
                  std::vector<nex::TokenKind>(12, reserved_word)),
    };
}

// The lexical grammar, literals and punctuation: INT_LIT to punct.
[[nodiscard]] inline std::vector<Example> lexical_literal_rows() {
    using enum nex::TokenKind;
    return {
        lexer_row(Production::int_lit, "42 0b1 0x1F", {int_lit, int_lit, int_lit}),
        lexer_row(Production::dec_int, "4_096", {int_lit}),
        lexer_row(Production::bin_int, "0b1010_0101", {int_lit}),
        lexer_row(Production::hex_int, "0xdead_BEEF", {int_lit}),
        lexer_row(Production::bin_digit, "0b01", {int_lit}),
        lexer_row(Production::hex_digit, "0x09afAF", {int_lit}),
        lexer_row(Production::float_lit, "1_000.5 2.5e-3 1e9", {float_lit, float_lit, float_lit}),
        lexer_row(Production::exponent, "2.5e-3 1E+2 7e5", {float_lit, float_lit, float_lit}),
        lexer_row(Production::string_lit, R"("say \"hi\"")", {string_lit}),
        lexer_row(Production::string_char, "\"caf\xC3\xA9 \xE2\x82\xAC\"", {string_lit}),
        lexer_row(Production::escape, R"("\n\r\t\0\\\"")", {string_lit}),
        lexer_row(Production::punct,
                  "( ) [ ] { } , : ; . .. -> => = += -= *= /= %= + - * / % == != < <= > >= ! "
                  "&& || ? @ | ^ _",
                  {l_paren,       r_paren,    l_bracket,  r_bracket,   l_brace,    r_brace,
                   comma,         colon,      semicolon,  dot,         dot_dot,    arrow,
                   fat_arrow,     equal,      plus_equal, minus_equal, star_equal, slash_equal,
                   percent_equal, plus,       minus,      star,        slash,      percent,
                   equal_equal,   bang_equal, less,       less_equal,  greater,    greater_equal,
                   bang,          amp_amp,    pipe_pipe,  question,    at,         pipe,
                   caret,         underscore}),
        lexer_row(Production::nl, "a\nb", {ident, nl, ident}),
        lexer_row(Production::break_item, "a\n\n  // note\n\nb", {ident, nl, ident}),
        lexer_row(Production::multiline_comment, "a /* two\nlines */ b", {ident, nl, ident}),
    };
}

// The syntactic grammar: modules, imports, constants, tests, structs, enums, interfaces and impls.
[[nodiscard]] inline std::vector<Example> item_rows() {
    using enum Context;
    return {
        parser_row(Production::source_file, module, "import a\nconst c = 1\ntype T = u8"),
        parser_row(Production::item, module, "@export(C)\npub fn size() -> usize { return 1 }"),
        parser_row(Production::import_decl, module,
                   "import std.fs.{File, IoError}\nimport records as rec\npub import version.{v}"),
        parser_row(Production::import_list, import_tail, ".{a, b as c,}"),
        parser_row(Production::import_item, import_tail, ".{version as current}"),
        parser_row(Production::path, import_path, "std.fs.file"),
        parser_row(Production::const_decl, module, "pub const capacity: usize = 4_096"),
        parser_row(Production::const_binding, body, "const limit = 8"),
        parser_row(Production::type_decl, module, "pub type Bytes = View<u8>"),
        parser_row(Production::test_decl, module,
                   "test \"empty input\" {\n    expect.error(payload([]), .missing_length)\n}"),
        parser_row(Production::comptime_assert, module, "comptime assert(block_size > 0)"),
        parser_row(Production::struct_decl, module,
                   "pub struct Config<T> {\n    port: u16,\n    retries: u8 = max_retries,\n}"),
        parser_row(Production::enum_decl, module,
                   "enum Lookup {\n    found(UserId),\n    missing,\n    unavailable,\n}"),
        // The conformance is the `: Closable + Debug` of the struct.
        parser_row(Production::conformance, module,
                   "struct File: Closable + Debug { handle: Handle }"),
        parser_row(Production::struct_body, module, "struct S { a: u8, b: u8 }"),
        parser_row(Production::struct_member, struct_member,
                   "@a pub take fn close() throws(IoError) {\n        handle.close()?\n    }"),
        parser_row(Production::drop_block, struct_member, "drop {\n        count = 0\n    }"),
        parser_row(Production::field, struct_member, "pub count: usize = 0"),
        parser_row(Production::enum_body, module, "enum E { a, b(u8), pub take fn close() { } }"),
        parser_row(Production::enum_case, enum_case, "found(UserId, u8,)"),
        parser_row(Production::enum_case, enum_case, "io(from IoError,)"),
        parser_row(Production::interface_decl, module,
                   "pub interface Closable {\n    take fn close() throws(IoError)\n}"),
        parser_row(Production::impl_decl, module,
                   "impl Closable for File {\n    fn close() { }\n}"),
        // The row has the three separators: a comma, a line break, and a trailing comma.
        parser_row(Production::list_sep, module, "struct S { a: u8,\n b: u8\n c: u8, }"),
    };
}

// The syntactic grammar: functions, methods, generics and types.
[[nodiscard]] inline std::vector<Example> function_rows() {
    using enum Context;
    return {
        parser_row(Production::fn_decl, module,
                   "pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {\n"
                   "    return input\n}"),
        parser_row(Production::method_decl, struct_member, "pub edit fn reset() { count = 0 }"),
        parser_row(Production::method_sig, interface_member, "take fn close() throws(IoError)"),
        // The signature breaks before `->` and before `throws`.
        parser_row(Production::fn_sig, module,
                   "fn add(a: u8)\n    -> u8\n    throws(MathError) { return a }"),
        parser_row(Production::fn_body, module, "fn area() -> f32 => width * height"),
        parser_row(Production::params, params, "a: u8, edit b: u8,"),
        parser_row(Production::param, params, "read src: View<u8>"),
        parser_row(Production::access_mode, params, "read a: u8, edit b: u8, take c: u8"),
        parser_row(Production::receiver_mode, struct_member,
                   "static fn make() { }\n    read fn m() { }\n    edit fn e() { }\n"
                   "    take fn t() { }"),
        parser_row(Production::result, signature_tail, "-> usize"),
        parser_row(Production::from_clause, signature_tail, "-> View<u8> from input"),
        parser_row(Production::from_clause, signature_tail, "-> View<u8> from self"),
        parser_row(Production::from_clause, signature_tail, "-> str from static"),
        parser_row(Production::throws_clause, signature_tail, "throws(IoError)"),
        parser_row(Production::generics, generics, "<T: Ordered + Copy, U,>"),
        parser_row(Production::generic_param, generics, "<T: Ordered>"),
        parser_row(Production::constraint, generics, "<T: std.Ordered>"),
        parser_row(Production::type, type, "[u8; 16]"),
        parser_row(Production::named_type, type, "fs.File"),
        parser_row(Production::type_args, type, "Result<void, Option<View<u8>>>"),
        parser_row(Production::array_type, type, "[T; n]"),
    };
}

// The syntactic grammar: statements.
[[nodiscard]] inline std::vector<Example> statement_rows() {
    using enum Context;
    return {
        parser_row(Production::block, body, "{\n    let inner = 1\n}"),
        parser_row(Production::statement, body,
                   "f()\nlet a = 1\n_ = g()\ncomptime assert(a > 0)\n{\n    let b = 2\n}"),
        parser_row(Production::binding_stmt, body, "let count = usize(input[0])\nvar n: u8 = 1"),
        parser_row(Production::discard_stmt, body, "_ = save()?"),
        parser_row(Production::assignment_stmt, body, "dst[i] = a[i] + b[i]"),
        parser_row(Production::place, body, "self.count = count\nname = 1\nitems[i] = 2"),
        parser_row(Production::assign_op, body, "a = 1\na += 1\na -= 1\na *= 1\na /= 1\na %= 1"),
        parser_row(Production::if_stmt, body,
                   "if count > body.len {\n    throw .truncated\n} else if count == 0 {\n"
                   "    return\n} else {\n    packet.clear()\n}"),
        parser_row(Production::for_stmt, body,
                   "for i in 0..dst.len {\n    dst[i] = a[i]\n}\nfor _ in 0..3 {\n    ping()\n}"),
        parser_row(Production::return_stmt, body, "return\nreturn x"),
        parser_row(Production::throw_stmt, body, "throw .truncated"),
        parser_row(Production::expr_stmt, body,
                   "f()\ng()?\nh() catch |e| { return }\nk() catch 0\nmatch x { _ => 1 }"),
    };
}

// The syntactic grammar: expressions and patterns.
[[nodiscard]] inline std::vector<Example> expression_rows() {
    using enum Context;
    return {
        parser_row(Production::expr, expression, "a + b * c"),
        parser_row(Production::or_expr, expression, "a.len != dst.len || b.len != dst.len"),
        parser_row(Production::and_expr, expression, "a && b && c"),
        parser_row(Production::cmp_expr, expression, "a <= b"),
        parser_row(Production::cmp_op, expression,
                   "[a == b, a != b, a < b, a <= b, a > b, a >= b]"),
        parser_row(Production::catch_expr, expression, "load() catch 0"),
        parser_row(Production::catch_capture, expression, "load() catch |err| { return 0 }"),
        parser_row(Production::add_expr, expression, "a + b - c"),
        parser_row(Production::mul_expr, expression, "a * b / c % d"),
        parser_row(Production::unary_expr, expression, "-x + !ok"),
        parser_row(Production::postfix_expr, expression, "fetch()?.decode()?"),
        parser_row(Production::suffix, expression, "a.b(c)[0]?.d"),
        parser_row(Production::args, expression, "send(connect()?, read_message()?,)"),
        parser_row(Production::arg, expression, "move(edit dst, take src, len)"),
        parser_row(Production::subscript, expression, "input[1..] + body[..count] + x[a..b]"),
        parser_row(Production::bound, expression, "tail[^1]"),
        parser_row(Production::primary, expression, "(a) + self + .missing + 4"),
        parser_row(Production::literal, expression, "[1_000, 0xFF, 2.5, \"s\", true, false]"),
        parser_row(Production::struct_literal, expression, "Counter { count: block_size }"),
        parser_row(Production::field_init, expression, "P { x: 1, y: 2 }"),
        parser_row(Production::array_literal, expression, "[]"),
        parser_row(Production::element, expression, "[0, ..a]"),
        parser_row(Production::match_expr, expression,
                   "match r {\n    .a => 1\n    .b => { return }\n}"),
        parser_row(Production::arm, body,
                   "match r {\n    .ok(data) => print(data.len),\n"
                   "    .err(err) => print(err)\n}"),
        // The fragment is followed by `=> 1`, so each arm but the last gives its own.
        parser_row(Production::pattern, pattern,
                   "_ => 1\n        value => 2\n        .none => 3\n        .ok(data)"),
        parser_row(Production::case_pattern, pattern,
                   "Lookup.found(.some(x), _) => 1\n        .ok(data,) => 2\n        .missing"),
        parser_row(Production::attribute, attribute, "@repr(C)"),
        parser_row(Production::attr_arg, attribute, "@a(b.c, 1, \"s\")"),
    };
}

}  // namespace examples

// Every row of the table.
[[nodiscard]] inline std::vector<Example> grammar_examples() {
    std::vector<Example> rows;
    const auto append = [&rows](std::vector<Example> part) {
        std::ranges::move(part, std::back_inserter(rows));
    };
    append(examples::lexical_text_rows());
    append(examples::lexical_name_rows());
    append(examples::lexical_literal_rows());
    append(examples::item_rows());
    append(examples::function_rows());
    append(examples::statement_rows());
    append(examples::expression_rows());
    return rows;
}

}  // namespace nex_test
