// Items: imports, type aliases, constants, functions, tests, compile-time asserts and attributes.
// Part of the parser: parser.cpp includes it, and nothing else does.
#pragma once

#include "frontend/detail/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>

namespace nex::detail {

// ----- Items -----

// item = { attribute [ NL ] } ( import_decl | const_decl | type_decl | struct_decl | enum_decl
//        | interface_decl | impl_decl | fn_decl | test_decl | comptime_assert ). The attributes
// make an AttributedDecl that holds the declaration, and a declaration with none is itself the
// item: the span of the wrapper begins at the first attribute.
inline Parsed<DeclId> Parser::parse_item() {
    const Token first = cursor_.peek();
    if (first.kind != Kind::at) {
        return parse_plain_item(first);
    }
    const Parsed<AttributeListId> attributes = parse_attributes();
    if (!attributes) {
        return stop();
    }
    const Parsed<DeclId> inner = parse_plain_item(cursor_.peek());
    if (!inner) {
        return stop();
    }
    const AttributedDecl wrapper{.attributes = *attributes, .inner = *inner};
    return tree_.add(DeclNode{.span = range_from(first.begin), .data = wrapper});
}

// An item without attributes: [ "pub" ] ( import_decl | type_decl | const_decl | struct_decl |
// enum_decl | interface_decl | fn_decl ) | impl_decl | test_decl | comptime_assert. A test, an
// impl and a compile-time assert take no pub. first is the token that begins it.
inline Parsed<DeclId> Parser::parse_plain_item(const Token& first) {
    bool pub = false;
    Token head = first;
    if (first.kind == Kind::kw_pub) {
        cursor_.advance();
        pub = true;
        head = cursor_.peek();
    }
    switch (head.kind) {
        case Kind::kw_import:
            return parse_import(first.begin, pub);
        case Kind::kw_type:
            return parse_type_alias(first.begin, pub);
        case Kind::kw_const:
            return parse_const(first.begin, pub);
        case Kind::kw_fn:
            return parse_fn(first.begin, pub);
        case Kind::kw_struct:
            return parse_struct(first.begin, pub);
        case Kind::kw_enum:
            return parse_enum(first.begin, pub);
        case Kind::kw_interface:
            return parse_interface(first.begin, pub);
        case Kind::kw_impl:
            if (!pub) {
                return parse_impl(first.begin);
            }
            break;
        case Kind::kw_comptime:
            if (!pub) {
                return parse_comptime_item(first.begin);
            }
            break;
        case Kind::ident:
            // "test" is a name everywhere else, so it starts an item only before a string.
            if (!pub && spelling(head) == "test" && cursor_.peek(1).kind == Kind::string_lit) {
                return parse_test(first.begin);
            }
            break;
        default:
            break;
    }
    return report(Problem::unexpected_token, head, "an item");
}

// import_decl = [ "pub" ] "import" path [ "as" IDENT | "." import_list ]. At "import".
inline Parsed<DeclId> Parser::parse_import(std::uint32_t begin, bool pub) {
    cursor_.advance();
    const Parsed<Path> path = parse_path(PathEnd::before_import_list);
    if (!path) {
        return stop();
    }
    std::variant<ImportPlain, ImportAlias, ImportList> tail = ImportPlain{};
    const Token next = cursor_.peek();
    if (next.kind == Kind::kw_as) {
        cursor_.advance();
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        tail = ImportAlias{.name = token_range(*name)};
    } else if (next.kind == Kind::dot) {
        // The path stopped before this dot only because a { follows it.
        cursor_.advance();
        const Parsed<ImportList> list = parse_import_list();
        if (!list) {
            return stop();
        }
        tail = *list;
    }
    return tree_.add(DeclNode{.span = range_from(begin),
                              .data = ImportDecl{.pub = pub, .path = *path, .tail = tail}});
}

// import_list = "{" import_item { "," import_item } [ "," ] "}". The "." is consumed.
inline Parsed<ImportList> Parser::parse_import_list() {
    if (!expect(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, Body::module_brace};
    Gathered<ImportItem> items{scratch_items_};
    while (true) {
        // `test` is a name, but not where it begins a line and a string follows: an item.
        if (test_item_here() && tokens_.starts_line(cursor_.index())) {
            return report(Problem::unexpected_token, cursor_.peek(), "a name");
        }
        const Parsed<Token> name = expect_name();
        if (!name) {
            return stop();
        }
        ImportItem item{.name = token_span(*name), .alias = std::nullopt};
        if (cursor_.peek().kind == Kind::kw_as) {
            cursor_.advance();
            const Parsed<Token> alias = expect_name();
            if (!alias) {
                return stop();
            }
            item.alias = token_span(*alias);
        }
        items.push(item);
        if (cursor_.peek().kind != Kind::comma) {
            break;
        }
        cursor_.advance();
        if (cursor_.peek().kind == Kind::r_brace) {
            break;
        }
    }
    if (!expect(Kind::r_brace, "`,` or `}`")) {
        return stop();
    }
    return ImportList{.items = tree_.add_list<ImportItemKind>(items.elements())};
}

// type_decl = [ "pub" ] "type" IDENT "=" type. At "type".
inline Parsed<DeclId> Parser::parse_type_alias(std::uint32_t begin, bool pub) {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name || !expect(Kind::equal, "`=`")) {
        return stop();
    }
    const Parsed<TypeId> type = parse_type();
    if (!type) {
        return stop();
    }
    return tree_.add(
        DeclNode{.span = range_from(begin),
                 .data = TypeAlias{.pub = pub, .name = token_range(*name), .type = *type}});
}

// [ ":" type ]: the optional type of a constant or a binding.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<std::optional<TypeId>> Parser::parse_annotation() {
    if (cursor_.peek().kind != Kind::colon) {
        return std::optional<TypeId>{};
    }
    cursor_.advance();
    const Parsed<TypeId> type = parse_type();
    if (!type) {
        return stop();
    }
    return std::optional<TypeId>{*type};
}

// const_binding = "const" IDENT [ ":" type ] "=" expr, without a pub. At "const". The item and
// the statement share it.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<ConstParts> Parser::parse_const_binding() {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    const Parsed<std::optional<TypeId>> type = parse_annotation();
    if (!type || !expect(Kind::equal, "`=`")) {
        return stop();
    }
    const Parsed<ExprId> init = parse_expression(StructLiterals::allowed);
    if (!init) {
        return stop();
    }
    return ConstParts{.name = token_range(*name), .type = *type, .init = *init};
}

// const_decl = [ "pub" ] const_binding. At the token after pub, which is "const".
inline Parsed<DeclId> Parser::parse_const(std::uint32_t begin, bool pub) {
    const Parsed<ConstParts> parts = parse_const_binding();
    if (!parts) {
        return stop();
    }
    return tree_.add(DeclNode{
        .span = range_from(begin),
        .data =
            ConstDecl{.pub = pub, .name = parts->name, .type = parts->type, .init = parts->init}});
}

// ----- Functions, tests and compile-time asserts -----

// fn_decl = [ "pub" ] "fn" fn_sig fn_body, as an item. At "fn" (or at the pub before it, which
// begin is).
inline Parsed<DeclId> Parser::parse_fn(std::uint32_t begin, bool pub) {
    const Parsed<FnId> fn = parse_fn_declaration(pub);
    if (!fn) {
        return stop();
    }
    return tree_.add(DeclNode{.span = range_from(begin), .data = *fn});
}

// "fn" fn_sig fn_body. At "fn". The item and the method of a struct or an impl share it.
inline Parsed<FnId> Parser::parse_fn_declaration(bool pub) {
    cursor_.advance();
    const Parsed<FnSignature> signature = parse_fn_signature();
    if (!signature) {
        return stop();
    }
    const Parsed<FnBody> body = parse_fn_body(body_expected(
        signature->result.has_value(), signature->from.has_value(), signature->throws.has_value()));
    if (!body) {
        return stop();
    }
    return tree_.add(FnDecl{.pub = pub, .signature = *signature, .body = *body});
}

// fn_sig = IDENT [ generics ] params [ [ NL ] "->" type [ from ] ] [ [ NL ] "throws" "(" type
// ")" ], after the "fn". A line break is allowed only before "->" and "throws", never before
// the body. A function, a method and the method signature of an interface share it: the
// signature ends where the body or the separator of a signature list would begin.
inline Parsed<FnSignature> Parser::parse_fn_signature() {
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    const Parsed<GenericListId> generics = parse_generics();
    if (!generics) {
        return stop();
    }
    const Parsed<ParamListId> params = parse_params();
    if (!params) {
        return stop();
    }
    std::optional<TypeId> result;
    std::optional<FromClause> from;
    if (take_signature_token(Kind::arrow)) {
        const Parsed<TypeId> type = parse_type();
        if (!type) {
            return stop();
        }
        result = *type;
        if (cursor_.peek().kind == Kind::kw_from) {
            const Parsed<FromClause> clause = parse_from_clause();
            if (!clause) {
                return stop();
            }
            from = *clause;
        }
    }
    std::optional<TypeId> throws;
    if (take_signature_token(Kind::kw_throws)) {
        if (!expect(Kind::l_paren, "`(`")) {
            return stop();
        }
        const Parsed<TypeId> type = parse_type();
        if (!type || !expect(Kind::r_paren, "`)`")) {
            return stop();
        }
        throws = *type;
    }
    return FnSignature{.name = token_range(*name),
                       .generics = *generics,
                       .params = *params,
                       .result = result,
                       .from = from,
                       .throws = throws};
}

// Consumes the token of a signature that is kind, when it comes next or after one line break
// (the break is part of the signature then). Returns whether it did. Otherwise nothing is
// consumed.
inline bool Parser::take_signature_token(Kind kind) {
    if (cursor_.peek().kind == Kind::nl && cursor_.peek(1).kind == kind) {
        cursor_.advance();
    }
    if (cursor_.peek().kind != kind) {
        return false;
    }
    cursor_.advance();
    return true;
}

// "from" ( IDENT | "self" | "static" ), after the result type. At "from".
inline Parsed<FromClause> Parser::parse_from_clause() {
    cursor_.advance();
    const Token name = cursor_.peek();
    if (name.kind == Kind::kw_self) {
        cursor_.advance();
        return FromClause{.name = token_range(name), .self = true};
    }
    if (name.kind == Kind::kw_static) {
        cursor_.advance();
        return FromClause{.name = token_range(name), .static_data = true};
    }
    if (name.kind != Kind::ident && name.kind != Kind::error) {
        return report(Problem::unexpected_token, name, "a name, `self` or `static`");
    }
    cursor_.advance();
    return FromClause{.name = token_range(name), .self = false};
}

// fn_body = block | "=>" expr. The expected text names what could have come, for a body that
// is missing.
inline Parsed<FnBody> Parser::parse_fn_body(std::string_view expected) {
    const Token token = cursor_.peek();
    if (token.kind == Kind::l_brace) {
        const Parsed<StmtId> block = parse_block();
        if (!block) {
            return stop();
        }
        return FnBody{*block};
    }
    if (token.kind == Kind::fat_arrow) {
        cursor_.advance();
        const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
        if (!value) {
            return stop();
        }
        return FnBody{*value};
    }
    return report(Problem::unexpected_token, token, expected);
}

// generics = "<" generic_param { "," generic_param } [ "," ] ">", or nothing. At "<" or at the
// token after the name.
inline Parsed<GenericListId> Parser::parse_generics() {
    if (cursor_.peek().kind != Kind::less) {
        return GenericListId{};
    }
    cursor_.advance();
    Gathered<GenericParam> generics{scratch_generics_};
    while (true) {
        const Parsed<GenericParam> generic = parse_generic_param();
        if (!generic) {
            return stop();
        }
        generics.push(*generic);
        if (cursor_.peek().kind != Kind::comma) {
            break;
        }
        cursor_.advance();
        if (cursor_.peek().kind == Kind::greater) {
            break;
        }
    }
    if (!expect_close_angle()) {
        return stop();
    }
    return tree_.add_list<GenericParamKind>(generics.elements());
}

// generic_param = IDENT [ ":" constraint { "+" constraint } ], constraint = path.
inline Parsed<GenericParam> Parser::parse_generic_param() {
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    ConstraintListId constraints;
    if (cursor_.peek().kind == Kind::colon) {
        cursor_.advance();
        const Parsed<ConstraintListId> paths = parse_path_sum();
        if (!paths) {
            return stop();
        }
        constraints = *paths;
    }
    return GenericParam{.name = token_span(*name), .constraints = constraints};
}

// path { "+" path }: the constraints of a generic parameter and the conformances of a type. At the
// first path.
inline Parsed<ConstraintListId> Parser::parse_path_sum() {
    Gathered<Path> paths{scratch_constraints_};
    while (true) {
        const Parsed<Path> path = parse_path(PathEnd::whole);
        if (!path) {
            return stop();
        }
        paths.push(*path);
        if (cursor_.peek().kind != Kind::plus) {
            break;
        }
        cursor_.advance();
    }
    return tree_.add_list<ConstraintKind>(paths.elements());
}

// params = "(" [ param { "," param } [ "," ] ] ")". At "(".
inline Parsed<ParamListId> Parser::parse_params() {
    if (!expect(Kind::l_paren, "`(`")) {
        return stop();
    }
    Gathered<Param> params{scratch_params_};
    while (cursor_.peek().kind != Kind::r_paren) {
        const Parsed<Param> param = parse_param();
        if (!param) {
            return stop();
        }
        params.push(*param);
        if (cursor_.peek().kind != Kind::comma) {
            break;
        }
        cursor_.advance();
    }
    if (!expect(Kind::r_paren, "`,` or `)`")) {
        return stop();
    }
    return tree_.add_list<ParamKind>(params.elements());
}

// param = [ access_mode ] IDENT ":" type. A word is a mode only before a name, so a parameter
// named read is still a name.
inline Parsed<Param> Parser::parse_param() {
    AccessMode mode = AccessMode::implicit_read;
    const Token first = cursor_.peek();
    if (const std::optional<AccessMode> written = access_mode_of(first);
        written && cursor_.peek(1).kind == Kind::ident) {
        cursor_.advance();
        mode = *written;
    }
    const Parsed<Token> name = expect_name();
    if (!name || !expect(Kind::colon, "`:`")) {
        return stop();
    }
    const Parsed<TypeId> type = parse_type();
    if (!type) {
        return stop();
    }
    return Param{.mode = mode, .name = token_span(*name), .type = *type};
}

// test_decl = "test" STRING_LIT block. At "test". The caller has seen the string after it.
inline Parsed<DeclId> Parser::parse_test(std::uint32_t begin) {
    cursor_.advance();
    const Token name = cursor_.advance();
    const Parsed<StmtId> body = parse_block();
    if (!body) {
        return stop();
    }
    return tree_.add(DeclNode{.span = range_from(begin),
                              .data = TestDecl{.name = token_range(name), .body = *body}});
}

// comptime_assert = "comptime" "assert" "(" expr ")". At "comptime". Returns the condition. The
// item and the statement share it.
// NOLINTNEXTLINE(misc-no-recursion): bounded by the parser depth guard
inline Parsed<ExprId> Parser::parse_comptime_condition() {
    cursor_.advance();
    const Token word = cursor_.peek();
    if (word.kind != Kind::ident || spelling(word) != "assert") {
        return report(Problem::unexpected_token, word, "`assert`");
    }
    cursor_.advance();
    if (!expect(Kind::l_paren, "`(`")) {
        return stop();
    }
    const Parsed<ExprId> condition = parse_expression(StructLiterals::allowed);
    if (!condition || !expect(Kind::r_paren, "`)`")) {
        return stop();
    }
    return *condition;
}

// The compile-time assert as an item. At "comptime".
inline Parsed<DeclId> Parser::parse_comptime_item(std::uint32_t begin) {
    const Parsed<ExprId> condition = parse_comptime_condition();
    if (!condition) {
        return stop();
    }
    return tree_.add(
        DeclNode{.span = range_from(begin), .data = ComptimeAssert{.condition = *condition}});
}

// ----- Attributes -----

// { attribute [ NL ] }: the attributes before an item or a member, as a list (empty when the
// next token is no "@"). A line break may follow each attribute (the lexer emits one where the
// attribute ends a line).
inline Parsed<AttributeListId> Parser::parse_attributes() {
    Gathered<Attribute> attributes{scratch_attributes_};
    while (cursor_.peek().kind == Kind::at) {
        const Parsed<Attribute> attribute = parse_attribute();
        if (!attribute) {
            return stop();
        }
        attributes.push(*attribute);
        if (cursor_.peek().kind == Kind::nl) {
            cursor_.advance();
        }
    }
    return tree_.add_list<AttributeKind>(attributes.elements());
}

// attribute = "@" IDENT [ "(" [ attr_arg { "," attr_arg } [ "," ] ] ")" ]. At "@". Any name
// parses: resolution decides whether the attribute exists.
inline Parsed<Attribute> Parser::parse_attribute() {
    const Token at = cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    const bool has_parens = cursor_.peek().kind == Kind::l_paren;
    AttrArgListId args;
    if (has_parens) {
        const Parsed<AttrArgListId> list = parse_attribute_arguments();
        if (!list) {
            return stop();
        }
        args = *list;
    }
    return Attribute{.span = span_from(at.begin),
                     .name = token_span(*name),
                     .args = args,
                     .has_parens = has_parens};
}

// "(" [ attr_arg { "," attr_arg } [ "," ] ] ")". At "(".
inline Parsed<AttrArgListId> Parser::parse_attribute_arguments() {
    cursor_.advance();
    Gathered<AttrArg> args{scratch_attr_args_};
    while (cursor_.peek().kind != Kind::r_paren) {
        const Parsed<AttrArg> arg = parse_attribute_argument();
        if (!arg) {
            return stop();
        }
        args.push(*arg);
        if (cursor_.peek().kind != Kind::comma) {
            break;
        }
        cursor_.advance();
    }
    if (!expect(Kind::r_paren, "`,` or `)`")) {
        return stop();
    }
    return tree_.add_list<AttrArgKind>(args.elements());
}

// attr_arg = path | INT_LIT | STRING_LIT
inline Parsed<AttrArg> Parser::parse_attribute_argument() {
    const Token first = cursor_.peek();
    switch (first.kind) {
        case Kind::int_lit:
        case Kind::string_lit:
            cursor_.advance();
            return AttrArg{.form = first.kind == Kind::int_lit ? AttrArgForm::integer
                                                               : AttrArgForm::string,
                           .span = token_span(first),
                           .path = Path{}};
        case Kind::ident:
        case Kind::error: {
            const Parsed<Path> path = parse_path(PathEnd::whole);
            if (!path) {
                return stop();
            }
            return AttrArg{
                .form = AttrArgForm::path, .span = span_from(first.begin), .path = *path};
        }
        default:
            return report(Problem::unexpected_token, first, "a name, an integer or a string");
    }
}

}  // namespace nex::detail
