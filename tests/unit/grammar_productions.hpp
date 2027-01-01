// The productions of the reference's grammar (docs/reference.md, "Grammar"): one
// enumerator for each name that an `ebnf` block defines, in the order of the reference, with its
// name as the reference spells it and its part: the lexical grammar or the syntactic grammar. The
// tests of the grammar share this list (slice 3, step 9): the table of examples gives each
// production an accepting example, the generator counts how often each production appears in the
// programs it makes, and grammar_examples_test reads the reference and requires its names to equal
// this list, so a production added, removed or renamed in the reference fails a test.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace nex_test {

// The part of the grammar a production belongs to.
enum class Layer : std::uint8_t { lexer, parser };

enum class Production : std::uint8_t {
    source_text,
    bom,
    whitespace,
    line_break,
    ht,
    lf,
    cr,
    comment,
    doc_comment,
    line_comment,
    comment_char,
    block_comment,
    block_char,
    token,
    ident,
    ident_text,
    letter,
    digit,
    keyword,
    reserved_word,
    int_lit,
    dec_int,
    bin_int,
    hex_int,
    bin_digit,
    hex_digit,
    float_lit,
    exponent,
    string_lit,
    string_char,
    escape,
    punct,
    nl,
    break_item,
    multiline_comment,
    source_file,
    item,
    import_decl,
    import_list,
    import_item,
    path,
    const_decl,
    const_binding,
    type_decl,
    test_decl,
    comptime_assert,
    struct_decl,
    enum_decl,
    conformance,
    struct_body,
    struct_member,
    drop_block,
    field,
    enum_body,
    enum_case,
    interface_decl,
    impl_decl,
    list_sep,
    fn_decl,
    method_decl,
    method_sig,
    fn_sig,
    fn_body,
    params,
    param,
    access_mode,
    receiver_mode,
    result,
    from_clause,
    throws_clause,
    generics,
    generic_param,
    constraint,
    type,
    named_type,
    type_args,
    array_type,
    block,
    statement,
    binding_stmt,
    discard_stmt,
    assignment_stmt,
    place,
    assign_op,
    if_stmt,
    for_stmt,
    return_stmt,
    throw_stmt,
    expr_stmt,
    expr,
    or_expr,
    and_expr,
    cmp_expr,
    cmp_op,
    catch_expr,
    catch_capture,
    add_expr,
    mul_expr,
    unary_expr,
    postfix_expr,
    suffix,
    args,
    arg,
    subscript,
    bound,
    primary,
    literal,
    struct_literal,
    field_init,
    array_literal,
    element,
    match_expr,
    arm,
    pattern,
    case_pattern,
    attribute,
    attr_arg,
};

struct ProductionInfo {
    Production production;
    std::string_view name;
    Layer layer;
};

// One row for each production, at the index of its enumerator.
inline constexpr std::array kProductions{
    ProductionInfo{
        .production = Production::source_text, .name = "source_text", .layer = Layer::lexer},
    ProductionInfo{.production = Production::bom, .name = "BOM", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::whitespace, .name = "whitespace", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::line_break, .name = "line_break", .layer = Layer::lexer},
    ProductionInfo{.production = Production::ht, .name = "HT", .layer = Layer::lexer},
    ProductionInfo{.production = Production::lf, .name = "LF", .layer = Layer::lexer},
    ProductionInfo{.production = Production::cr, .name = "CR", .layer = Layer::lexer},
    ProductionInfo{.production = Production::comment, .name = "comment", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::doc_comment, .name = "doc_comment", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::line_comment, .name = "line_comment", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::comment_char, .name = "comment_char", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::block_comment, .name = "block_comment", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::block_char, .name = "block_char", .layer = Layer::lexer},
    ProductionInfo{.production = Production::token, .name = "token", .layer = Layer::lexer},
    ProductionInfo{.production = Production::ident, .name = "IDENT", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::ident_text, .name = "ident_text", .layer = Layer::lexer},
    ProductionInfo{.production = Production::letter, .name = "letter", .layer = Layer::lexer},
    ProductionInfo{.production = Production::digit, .name = "digit", .layer = Layer::lexer},
    ProductionInfo{.production = Production::keyword, .name = "keyword", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::reserved_word, .name = "reserved_word", .layer = Layer::lexer},
    ProductionInfo{.production = Production::int_lit, .name = "INT_LIT", .layer = Layer::lexer},
    ProductionInfo{.production = Production::dec_int, .name = "dec_int", .layer = Layer::lexer},
    ProductionInfo{.production = Production::bin_int, .name = "bin_int", .layer = Layer::lexer},
    ProductionInfo{.production = Production::hex_int, .name = "hex_int", .layer = Layer::lexer},
    ProductionInfo{.production = Production::bin_digit, .name = "bin_digit", .layer = Layer::lexer},
    ProductionInfo{.production = Production::hex_digit, .name = "hex_digit", .layer = Layer::lexer},
    ProductionInfo{.production = Production::float_lit, .name = "FLOAT_LIT", .layer = Layer::lexer},
    ProductionInfo{.production = Production::exponent, .name = "exponent", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::string_lit, .name = "STRING_LIT", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::string_char, .name = "string_char", .layer = Layer::lexer},
    ProductionInfo{.production = Production::escape, .name = "escape", .layer = Layer::lexer},
    ProductionInfo{.production = Production::punct, .name = "punct", .layer = Layer::lexer},
    ProductionInfo{.production = Production::nl, .name = "NL", .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::break_item, .name = "break_item", .layer = Layer::lexer},
    ProductionInfo{.production = Production::multiline_comment,
                   .name = "multiline_comment",
                   .layer = Layer::lexer},
    ProductionInfo{
        .production = Production::source_file, .name = "source_file", .layer = Layer::parser},
    ProductionInfo{.production = Production::item, .name = "item", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::import_decl, .name = "import_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::import_list, .name = "import_list", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::import_item, .name = "import_item", .layer = Layer::parser},
    ProductionInfo{.production = Production::path, .name = "path", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::const_decl, .name = "const_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::const_binding, .name = "const_binding", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::type_decl, .name = "type_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::test_decl, .name = "test_decl", .layer = Layer::parser},
    ProductionInfo{.production = Production::comptime_assert,
                   .name = "comptime_assert",
                   .layer = Layer::parser},
    ProductionInfo{
        .production = Production::struct_decl, .name = "struct_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::enum_decl, .name = "enum_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::conformance, .name = "conformance", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::struct_body, .name = "struct_body", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::struct_member, .name = "struct_member", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::drop_block, .name = "drop_block", .layer = Layer::parser},
    ProductionInfo{.production = Production::field, .name = "field", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::enum_body, .name = "enum_body", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::enum_case, .name = "enum_case", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::interface_decl, .name = "interface_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::impl_decl, .name = "impl_decl", .layer = Layer::parser},
    ProductionInfo{.production = Production::list_sep, .name = "list_sep", .layer = Layer::parser},
    ProductionInfo{.production = Production::fn_decl, .name = "fn_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::method_decl, .name = "method_decl", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::method_sig, .name = "method_sig", .layer = Layer::parser},
    ProductionInfo{.production = Production::fn_sig, .name = "fn_sig", .layer = Layer::parser},
    ProductionInfo{.production = Production::fn_body, .name = "fn_body", .layer = Layer::parser},
    ProductionInfo{.production = Production::params, .name = "params", .layer = Layer::parser},
    ProductionInfo{.production = Production::param, .name = "param", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::access_mode, .name = "access_mode", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::receiver_mode, .name = "receiver_mode", .layer = Layer::parser},
    ProductionInfo{.production = Production::result, .name = "result", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::from_clause, .name = "from_clause", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::throws_clause, .name = "throws_clause", .layer = Layer::parser},
    ProductionInfo{.production = Production::generics, .name = "generics", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::generic_param, .name = "generic_param", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::constraint, .name = "constraint", .layer = Layer::parser},
    ProductionInfo{.production = Production::type, .name = "type", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::named_type, .name = "named_type", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::type_args, .name = "type_args", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::array_type, .name = "array_type", .layer = Layer::parser},
    ProductionInfo{.production = Production::block, .name = "block", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::statement, .name = "statement", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::binding_stmt, .name = "binding_stmt", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::discard_stmt, .name = "discard_stmt", .layer = Layer::parser},
    ProductionInfo{.production = Production::assignment_stmt,
                   .name = "assignment_stmt",
                   .layer = Layer::parser},
    ProductionInfo{.production = Production::place, .name = "place", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::assign_op, .name = "assign_op", .layer = Layer::parser},
    ProductionInfo{.production = Production::if_stmt, .name = "if_stmt", .layer = Layer::parser},
    ProductionInfo{.production = Production::for_stmt, .name = "for_stmt", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::return_stmt, .name = "return_stmt", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::throw_stmt, .name = "throw_stmt", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::expr_stmt, .name = "expr_stmt", .layer = Layer::parser},
    ProductionInfo{.production = Production::expr, .name = "expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::or_expr, .name = "or_expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::and_expr, .name = "and_expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::cmp_expr, .name = "cmp_expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::cmp_op, .name = "cmp_op", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::catch_expr, .name = "catch_expr", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::catch_capture, .name = "catch_capture", .layer = Layer::parser},
    ProductionInfo{.production = Production::add_expr, .name = "add_expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::mul_expr, .name = "mul_expr", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::unary_expr, .name = "unary_expr", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::postfix_expr, .name = "postfix_expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::suffix, .name = "suffix", .layer = Layer::parser},
    ProductionInfo{.production = Production::args, .name = "args", .layer = Layer::parser},
    ProductionInfo{.production = Production::arg, .name = "arg", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::subscript, .name = "subscript", .layer = Layer::parser},
    ProductionInfo{.production = Production::bound, .name = "bound", .layer = Layer::parser},
    ProductionInfo{.production = Production::primary, .name = "primary", .layer = Layer::parser},
    ProductionInfo{.production = Production::literal, .name = "literal", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::struct_literal, .name = "struct_literal", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::field_init, .name = "field_init", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::array_literal, .name = "array_literal", .layer = Layer::parser},
    ProductionInfo{.production = Production::element, .name = "element", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::match_expr, .name = "match_expr", .layer = Layer::parser},
    ProductionInfo{.production = Production::arm, .name = "arm", .layer = Layer::parser},
    ProductionInfo{.production = Production::pattern, .name = "pattern", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::case_pattern, .name = "case_pattern", .layer = Layer::parser},
    ProductionInfo{
        .production = Production::attribute, .name = "attribute", .layer = Layer::parser},
    ProductionInfo{.production = Production::attr_arg, .name = "attr_arg", .layer = Layer::parser},
};

inline constexpr std::size_t kProductionCount = 117;

static_assert(kProductions.size() == kProductionCount);
static_assert(static_cast<std::size_t>(Production::attr_arg) + 1 == kProductionCount);

// The index of a production in kProductions.
[[nodiscard]] constexpr std::size_t index_of(Production production) noexcept {
    return static_cast<std::size_t>(production);
}

// Not noexcept: `at` throws on an index that no enumerator has.
[[nodiscard]] constexpr const ProductionInfo& info_of(Production production) {
    return kProductions.at(index_of(production));
}

}  // namespace nex_test
