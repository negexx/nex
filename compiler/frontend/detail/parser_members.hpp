// Structs, enums, interfaces and impls, with their members. Part of the parser: parser.cpp includes
// it, and nothing else does.
#pragma once

#include "frontend/detail/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"

#include <cstdint>
#include <optional>
#include <utility>

namespace nex::detail {

// ----- Structs, enums, interfaces and impls -----

// At the keyword. The brace of the body stays on this line: a line break before it is the
// syntax error that the reference lists, found by the caller's expect.
inline Parsed<TypeHead> Parser::parse_type_head() {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    const Parsed<GenericListId> generics = parse_generics();
    if (!generics) {
        return stop();
    }
    ConstraintListId conformances;
    if (cursor_.peek().kind == Kind::colon) {
        cursor_.advance();
        const Parsed<ConstraintListId> paths = parse_path_sum();
        if (!paths) {
            return stop();
        }
        conformances = *paths;
    }
    return TypeHead{
        .name = token_range(*name), .generics = *generics, .conformances = conformances};
}

// The receiver that a method names before its "fn": nothing consumed when "fn" is next, the
// word consumed for "static", "read", "edit" or "take" followed by "fn", and nothing for any
// other token, which then is no method. A word that is not followed by "fn" is a name: a
// field called take stays a field.
inline std::optional<Receiver> Parser::take_receiver() {
    const Token first = cursor_.peek();
    if (first.kind == Kind::kw_fn) {
        return Receiver::none;
    }
    if (cursor_.peek(1).kind != Kind::kw_fn) {
        return std::nullopt;
    }
    const std::optional<Receiver> receiver = receiver_of(first);
    if (receiver) {
        cursor_.advance();
    }
    return receiver;
}

// The receiver that a word is: "static", or "read", "edit" or "take" (names, spelled).
inline std::optional<Receiver> Parser::receiver_of(const Token& token) const noexcept {
    if (token.kind == Kind::kw_static) {
        return Receiver::static_fn;
    }
    switch (access_mode_of(token).value_or(AccessMode::implicit_read)) {
        case AccessMode::read:
            return Receiver::read;
        case AccessMode::edit:
            return Receiver::edit;
        case AccessMode::take:
            return Receiver::take;
        case AccessMode::implicit_read:
            return std::nullopt;
    }
    std::unreachable();
}

// struct_decl = [ "pub" ] "struct" IDENT [ generics ] [ conformance ] struct_body. At "struct".
inline Parsed<DeclId> Parser::parse_struct(std::uint32_t begin, bool pub) {
    const Parsed<TypeHead> head = parse_type_head();
    if (!head) {
        return stop();
    }
    if (!expect(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, Body::type_body};
    Gathered<MemberId> members{scratch_members_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (at_body_end()) {
            return report_unclosed_body();
        }
        const Parsed<MemberId> member = parse_struct_member();
        if (!member) {
            return stop();
        }
        members.push(*member);
        if (!take_list_separator()) {
            break;
        }
    }
    if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
        return stop();
    }
    const StructId id =
        tree_.add(StructDecl{.pub = pub,
                             .name = head->name,
                             .generics = head->generics,
                             .conformances = head->conformances,
                             .members = tree_.add_list<StructMemberKind>(members.elements())});
    return tree_.add(DeclNode{.span = range_from(begin), .data = id});
}

// struct_member = { attribute [ NL ] } ( field | method_decl ) | drop_block, with the attributes
// kept in the node. field = [ "pub" ] IDENT ":" type [ "=" expr ].
inline Parsed<MemberId> Parser::parse_struct_member() {
    const std::uint32_t begin = cursor_.peek().begin;
    const Parsed<AttributeListId> attributes = parse_attributes();
    if (!attributes) {
        return stop();
    }
    const bool pub = cursor_.peek().kind == Kind::kw_pub;
    if (pub) {
        cursor_.advance();
    }
    if (const std::optional<Receiver> receiver = take_receiver()) {
        return parse_method(begin, *attributes, pub, *receiver);
    }
    const Token name = cursor_.peek();
    if (name.kind != Kind::ident) {
        return report(Problem::unexpected_token, name, "a field or a method");
    }
    // The word opens a block only as the first token of the member, and is a name elsewhere.
    if (name.begin == begin && spelling(name) == "drop" && cursor_.peek(1).kind == Kind::l_brace) {
        return parse_drop_block(begin);
    }
    cursor_.advance();
    if (!expect(Kind::colon, "`:`")) {
        return stop();
    }
    const Parsed<TypeId> type = parse_type();
    if (!type) {
        return stop();
    }
    std::optional<ExprId> default_value;
    if (cursor_.peek().kind == Kind::equal) {
        cursor_.advance();
        const Parsed<ExprId> value = parse_expression(StructLiterals::allowed);
        if (!value) {
            return stop();
        }
        default_value = *value;
    }
    return tree_.add(MemberNode{
        .span = range_from(begin),
        .attributes = *attributes,
        .data = Field{
            .pub = pub, .name = token_range(name), .type = *type, .default_value = default_value}});
}

// drop_block = "drop" block. At "drop".
inline Parsed<MemberId> Parser::parse_drop_block(std::uint32_t begin) {
    cursor_.advance();
    const Parsed<StmtId> body = parse_block();
    if (!body) {
        return stop();
    }
    return tree_.add(
        MemberNode{.span = range_from(begin), .attributes = {}, .data = DropBlock{.body = *body}});
}

// A method of a struct or of an impl, after its receiver word: "fn" fn_sig fn_body. The pub is
// that of the function.
inline Parsed<MemberId> Parser::parse_method(std::uint32_t begin, AttributeListId attributes,
                                             bool pub, Receiver receiver) {
    const Parsed<FnId> fn = parse_fn_declaration(pub);
    if (!fn) {
        return stop();
    }
    return tree_.add(MemberNode{.span = range_from(begin),
                                .attributes = attributes,
                                .data = MethodDecl{.receiver = receiver, .fn = *fn}});
}

// enum_decl = [ "pub" ] "enum" IDENT [ generics ] [ conformance ] enum_body. At "enum".
// enum_body = "{" [ enum_case { list_sep enum_case }
//                   { list_sep { attribute [ NL ] } method_decl } [ list_sep ] ] "}"
inline Parsed<DeclId> Parser::parse_enum(std::uint32_t begin, bool pub) {
    const Parsed<TypeHead> head = parse_type_head();
    if (!head || !expect(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, Body::type_body};
    Gathered<EnumCase> cases{scratch_cases_};
    Gathered<MemberId> methods{scratch_members_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (at_body_end()) {
            return report_unclosed_body();
        }
        // Methods come after all the cases, of which there is at least one.
        if (!cases.elements().empty() && starts_enum_method()) {
            const Parsed<MemberId> method = parse_enum_method();
            if (!method) {
                return stop();
            }
            methods.push(*method);
        } else if (!methods.elements().empty()) {
            return report(Problem::unexpected_token, cursor_.peek(), "a method");
        } else {
            const Parsed<EnumCase> enum_case = parse_enum_case();
            if (!enum_case) {
                return stop();
            }
            cases.push(*enum_case);
        }
        if (!take_list_separator()) {
            break;
        }
    }
    if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
        return stop();
    }
    const EnumId id =
        tree_.add(EnumDecl{.pub = pub,
                           .name = head->name,
                           .generics = head->generics,
                           .conformances = head->conformances,
                           .cases = tree_.add_list<EnumCaseKind>(cases.elements()),
                           .methods = tree_.add_list<EnumMethodKind>(methods.elements())});
    return tree_.add(DeclNode{.span = range_from(begin), .data = id});
}

// enum_case = IDENT [ "(" ( "from" type | type { "," type } ) [ "," ] ")" ]
inline Parsed<EnumCase> Parser::parse_enum_case() {
    const Parsed<Token> name = expect_name();
    if (!name) {
        return stop();
    }
    PayloadTypeListId payload;
    bool from = false;
    if (cursor_.peek().kind == Kind::l_paren) {
        cursor_.advance();
        from = cursor_.peek().kind == Kind::kw_from;
        if (from) {
            cursor_.advance();
        }
        Gathered<TypeId> types{scratch_types_};
        while (true) {
            const Parsed<TypeId> type = parse_type();
            if (!type) {
                return stop();
            }
            types.push(*type);
            if (cursor_.peek().kind != Kind::comma) {
                break;
            }
            cursor_.advance();
            if (cursor_.peek().kind == Kind::r_paren) {
                break;
            }
            if (from) {
                break;  // a second payload: `)` was expected
            }
        }
        if (!expect(Kind::r_paren, from ? "`)`" : "`,` or `)`")) {
            return stop();
        }
        payload = tree_.add_list<PayloadTypeKind>(types.elements());
    }
    return EnumCase{.name = token_span(*name), .payload = payload, .from = from};
}

// interface_decl = [ "pub" ] "interface" IDENT "{" [ method_sig { list_sep method_sig }
// [ list_sep ] ] "}". At "interface".
inline Parsed<DeclId> Parser::parse_interface(std::uint32_t begin, bool pub) {
    cursor_.advance();
    const Parsed<Token> name = expect_name();
    if (!name || !expect(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, Body::type_body};
    Gathered<SigId> sigs{scratch_sigs_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (at_body_end()) {
            return report_unclosed_body();
        }
        const Parsed<SigId> sig = parse_method_sig();
        if (!sig) {
            return stop();
        }
        sigs.push(*sig);
        if (!take_list_separator()) {
            break;
        }
    }
    if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
        return stop();
    }
    const InterfaceId id =
        tree_.add(InterfaceDecl{.pub = pub,
                                .name = token_range(*name),
                                .sigs = tree_.add_list<SigListKind>(sigs.elements())});
    return tree_.add(DeclNode{.span = range_from(begin), .data = id});
}

// method_sig = [ receiver_mode ] "fn" fn_sig. There is no body: a "{" after it is not a
// separator.
inline Parsed<SigId> Parser::parse_method_sig() {
    const Token first = cursor_.peek();
    const std::optional<Receiver> receiver = take_receiver();
    if (!receiver) {
        return report(Problem::unexpected_token, first, "a method signature");
    }
    cursor_.advance();
    const Parsed<FnSignature> signature = parse_fn_signature();
    if (!signature) {
        return stop();
    }
    return tree_.add(SigNode{.span = range_from(first.begin),
                             .data = MethodSig{.receiver = *receiver, .signature = *signature}});
}

// impl_decl = "impl" path "for" type "{" [ method_decl { list_sep method_decl } [ list_sep ] ]
// "}". At "impl".
inline Parsed<DeclId> Parser::parse_impl(std::uint32_t begin) {
    cursor_.advance();
    const Parsed<Path> path = parse_path(PathEnd::whole);
    if (!path || !expect(Kind::kw_for, "`for`")) {
        return stop();
    }
    const Parsed<TypeId> type = parse_type();
    if (!type || !expect(Kind::l_brace, "`{`")) {
        return stop();
    }
    const BodyScope scope{body_, Body::type_body};
    Gathered<MemberId> methods{scratch_members_};
    while (cursor_.peek().kind != Kind::r_brace) {
        if (at_body_end()) {
            return report_unclosed_body();
        }
        const Parsed<MemberId> method = parse_impl_method();
        if (!method) {
            return stop();
        }
        methods.push(*method);
        if (!take_list_separator()) {
            break;
        }
    }
    if (!expect(Kind::r_brace, "`,`, a line break or `}`")) {
        return stop();
    }
    const ImplId id =
        tree_.add(ImplDecl{.path = *path,
                           .type = *type,
                           .methods = tree_.add_list<ImplMethodKind>(methods.elements())});
    return tree_.add(DeclNode{.span = range_from(begin), .data = id});
}

// method_decl = [ "pub" ] [ receiver_mode ] "fn" fn_sig fn_body, after the attributes of the
// member, which begins at begin.
inline Parsed<MemberId> Parser::parse_method_decl(std::uint32_t begin, AttributeListId attributes) {
    const bool pub = cursor_.peek().kind == Kind::kw_pub;
    if (pub) {
        cursor_.advance();
    }
    const std::optional<Receiver> receiver = take_receiver();
    if (!receiver) {
        return report(Problem::unexpected_token, cursor_.peek(), "a method");
    }
    return parse_method(begin, attributes, pub, *receiver);
}

// A method of an impl has no attribute: the grammar gives an attribute to an item and to a member
// of a struct or an enum only.
inline Parsed<MemberId> Parser::parse_impl_method() {
    return parse_method_decl(cursor_.peek().begin, AttributeListId{});
}

// Whether what follows in an enum body is a method and no case: an attribute, "pub", "fn", or a
// receiver word before "fn". A case called take stays a case.
inline bool Parser::starts_enum_method() noexcept {
    const Token first = cursor_.peek();
    if (first.kind == Kind::at || first.kind == Kind::kw_pub || first.kind == Kind::kw_fn) {
        return true;
    }
    return cursor_.peek(1).kind == Kind::kw_fn && receiver_of(first).has_value();
}

inline Parsed<MemberId> Parser::parse_enum_method() {
    const std::uint32_t begin = cursor_.peek().begin;
    const Parsed<AttributeListId> attributes = parse_attributes();
    if (!attributes) {
        return stop();
    }
    return parse_method_decl(begin, *attributes);
}

}  // namespace nex::detail
