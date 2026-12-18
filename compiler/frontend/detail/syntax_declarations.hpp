// The declaration nodes of the syntax tree: imports, aliases, constants, functions, tests,
// attributes, structs, enums, interfaces and impls, with the list kinds they use. Part of
// syntax.hpp, which documents them: include that.
#pragma once

#include "frontend/detail/syntax_ids.hpp"
#include "frontend/detail/syntax_nodes.hpp"
#include "frontend/tree_storage.hpp"

#include <cstdint>
#include <optional>
#include <variant>

namespace nex {

// import_decl without an alias or a list: the whole module.
struct ImportPlain {};

// "as" IDENT
struct ImportAlias {
    LocalSpan name;
};

// IDENT [ "as" IDENT ]
struct ImportItem {
    Span name;
    std::optional<Span> alias;
};

// An import item without its file, which is the tree's. The alias is the last two offsets, and
// has_alias says whether they mean anything.
struct LocalImportItem {
    std::uint32_t name_begin{};
    std::uint32_t name_end{};
    std::uint32_t alias_begin{};
    std::uint32_t alias_end{};
    bool has_alias{};
};

struct ImportItemCodec {
    using Local = LocalImportItem;
    using Value = ImportItem;

    [[nodiscard]] static constexpr Local encode(const ImportItem& item) noexcept {
        const Span alias = item.alias.value_or(Span{});
        return Local{.name_begin = item.name.begin,
                     .name_end = item.name.end,
                     .alias_begin = alias.begin,
                     .alias_end = alias.end,
                     .has_alias = item.alias.has_value()};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        std::optional<Span> alias;
        if (local.has_alias) {
            alias = Span{.file = file, .begin = local.alias_begin, .end = local.alias_end};
        }
        return Value{.name = Span{.file = file, .begin = local.name_begin, .end = local.name_end},
                     .alias = alias};
    }
};

// The items of an import list.
struct ImportItemTag;
using ImportItemKind = ListKind<ImportItemTag, ImportItemCodec>;
using ImportItemListId = ListId<ImportItemKind>;
using ImportItemList = LocalList<ImportItemCodec>;

// "." "{" import_item { "," import_item } [ "," ] "}": at least one item, a trailing comma not
// kept.
struct ImportList {
    ImportItemListId items;
};

// [ "pub" ] "import" path [ "as" IDENT | "." import_list ]. The span starts at pub when there is
// one.
struct ImportDecl {
    bool pub{};
    Path path;
    std::variant<ImportPlain, ImportAlias, ImportList> tail;
};

// [ "pub" ] "type" IDENT "=" type
struct TypeAlias {
    bool pub{};
    LocalSpan name;
    TypeId type;
};

// A skipped region of source: its span is the region, from its first token to the end of its last.
struct ErrorDecl {};

// [ "pub" ] "const" IDENT [ ":" type ] "=" expr. The span starts at pub when there is one.
struct ConstDecl {
    bool pub{};
    LocalSpan name;
    std::optional<TypeId> type;
    ExprId init;
};

// The access mode of a parameter. A parameter that writes none is read, and the tree keeps that
// apart from a written read.
enum class AccessMode : std::uint8_t { implicit_read, read, edit, take };

// A parameter: [ access_mode ] IDENT ":" type.
struct Param {
    AccessMode mode{AccessMode::implicit_read};
    Span name;
    TypeId type;
};

// A parameter without its file, which is the tree's.
struct LocalParam {
    AccessMode mode{AccessMode::implicit_read};
    std::uint32_t name_begin{};
    std::uint32_t name_end{};
    TypeId type;
};

struct ParamCodec {
    using Local = LocalParam;
    using Value = Param;

    [[nodiscard]] static constexpr Local encode(const Param& param) noexcept {
        return Local{.mode = param.mode,
                     .name_begin = param.name.begin,
                     .name_end = param.name.end,
                     .type = param.type};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.mode = local.mode,
                     .name = Span{.file = file, .begin = local.name_begin, .end = local.name_end},
                     .type = local.type};
    }
};

// The parameters of a function, in order. No parameters is the empty list.
struct ParamTag;
using ParamKind = ListKind<ParamTag, ParamCodec>;
using ParamListId = ListId<ParamKind>;
using ParamList = LocalList<ParamCodec>;

// A constraint is a path. The constraints of one generic parameter are a list of paths, which are
// stored as they are.
struct ConstraintTag;
using ConstraintKind = ListKind<ConstraintTag, IdCodec<Path>>;
using ConstraintListId = ListId<ConstraintKind>;

// generic_param = IDENT [ ":" constraint { "+" constraint } ]. The constraints are a list, and an
// empty list is a parameter with none.
struct GenericParam {
    Span name;
    ConstraintListId constraints;
};

// A generic parameter without its file, which is the tree's.
struct LocalGenericParam {
    std::uint32_t name_begin{};
    std::uint32_t name_end{};
    ConstraintListId constraints;
};

struct GenericParamCodec {
    using Local = LocalGenericParam;
    using Value = GenericParam;

    [[nodiscard]] static constexpr Local encode(const GenericParam& param) noexcept {
        return Local{.name_begin = param.name.begin,
                     .name_end = param.name.end,
                     .constraints = param.constraints};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.name = Span{.file = file, .begin = local.name_begin, .end = local.name_end},
                     .constraints = local.constraints};
    }
};

// The generic parameters of a function or of a type, in order. No generics is the empty list.
struct GenericParamTag;
using GenericParamKind = ListKind<GenericParamTag, GenericParamCodec>;
using GenericListId = ListId<GenericParamKind>;
using GenericParamList = LocalList<GenericParamCodec>;

// "from" ( IDENT | "self" ) (Prototype). The name is the identifier, or the self token when self is
// set. A from clause names one parameter (ADR 0006), so it is not a list.
struct FromClause {
    LocalSpan name;
    bool self{};
};

// The body of a function: a block (the ID of a BlockStmt), or "=>" and an expression.
using FnBody = std::variant<StmtId, ExprId>;

// The signature of a function: fn_sig = IDENT [ generics ] params [ result ] [ throws_clause ]. It
// is the one part that a function declaration (FnDecl), a method (MethodDecl, through its FnDecl)
// and a method signature of an interface (MethodSig) have in common. The result is the type after
// "->", and the throws clause is the type inside throws(...).
struct FnSignature {
    LocalSpan name;
    GenericListId generics;
    ParamListId params;
    std::optional<TypeId> result;
    std::optional<FromClause> from;
    std::optional<TypeId> throws;
};

// [ "pub" ] "fn" fn_sig fn_body. The span starts at pub when there is one. A method of a struct or
// of an impl is a MethodDecl that holds the FnId of one of these, and its pub is this pub: it is
// written once, in the function, and the method does not repeat it.
struct FnDecl {
    bool pub{};
    FnSignature signature;
    FnBody body;
};

// "test" STRING_LIT block. The name is the string token, quotes included.
struct TestDecl {
    LocalSpan name;
    StmtId body;
};

// The mode that a method takes its receiver in: a method with no word reads it, and a method with
// "static" has none (reference, functions and methods). A free function has none either, and the
// parser makes no FnDecl with a receiver: only MethodDecl and MethodSig have one.
enum class Receiver : std::uint8_t { none, read, edit, take, static_fn };

// ----- Attributes -----

// attr_arg = path | INT_LIT | STRING_LIT. The span covers the argument's tokens (a path's span runs
// from its first segment to its last), and the path is set for the path form only: the other forms
// leave it as the default, which is no list.
enum class AttrArgForm : std::uint8_t { path, integer, string };

struct AttrArg {
    AttrArgForm form{AttrArgForm::path};
    Span span;
    Path path;
};

// An attribute argument without its file, which is the tree's.
struct LocalAttrArg {
    AttrArgForm form{AttrArgForm::path};
    std::uint32_t begin{};
    std::uint32_t end{};
    Path path;
};

struct AttrArgCodec {
    using Local = LocalAttrArg;
    using Value = AttrArg;

    [[nodiscard]] static constexpr Local encode(const AttrArg& arg) noexcept {
        return Local{
            .form = arg.form, .begin = arg.span.begin, .end = arg.span.end, .path = arg.path};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.form = local.form,
                     .span = Span{.file = file, .begin = local.begin, .end = local.end},
                     .path = local.path};
    }
};

// The arguments of an attribute, in order. No arguments is the empty list.
struct AttrArgTag;
using AttrArgKind = ListKind<AttrArgTag, AttrArgCodec>;
using AttrArgListId = ListId<AttrArgKind>;
using AttrArgList = LocalList<AttrArgCodec>;

// attribute = "@" IDENT [ "(" [ attr_arg { "," attr_arg } [ "," ] ] ")" ]. The span runs from the
// "@" to the last token of the attribute, and the name is the identifier. Any name parses: name
// resolution decides whether it exists (reference, attributes). The parentheses are kept apart from
// the arguments: `@a()` has them and an empty list, and `@a` has neither.
struct Attribute {
    Span span;
    Span name;
    AttrArgListId args;
    bool has_parens{};
};

// An attribute without its file, which is the tree's.
struct LocalAttribute {
    std::uint32_t span_begin{};
    std::uint32_t span_end{};
    std::uint32_t name_begin{};
    std::uint32_t name_end{};
    AttrArgListId args;
    bool has_parens{};
};

struct AttributeCodec {
    using Local = LocalAttribute;
    using Value = Attribute;

    [[nodiscard]] static constexpr Local encode(const Attribute& attribute) noexcept {
        return Local{.span_begin = attribute.span.begin,
                     .span_end = attribute.span.end,
                     .name_begin = attribute.name.begin,
                     .name_end = attribute.name.end,
                     .args = attribute.args,
                     .has_parens = attribute.has_parens};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.span = Span{.file = file, .begin = local.span_begin, .end = local.span_end},
                     .name = Span{.file = file, .begin = local.name_begin, .end = local.name_end},
                     .args = local.args,
                     .has_parens = local.has_parens};
    }
};

// The attributes of an item or of a member, in source order. No attribute is the empty list.
struct AttributeTag;
using AttributeKind = ListKind<AttributeTag, AttributeCodec>;
using AttributeListId = ListId<AttributeKind>;
using AttributeList = LocalList<AttributeCodec>;

// ----- Structs, enums, interfaces and impls -----

// [ "pub" ] IDENT ":" type [ "=" expr ]. The default is the expression after "=".
struct Field {
    bool pub{};
    LocalSpan name;
    TypeId type;
    std::optional<ExprId> default_value;
};

// [ receiver_mode ] "fn" ..., as a member of a struct or of an impl. The function is the FnDecl
// that the FnId names, with the method's pub and its body; the receiver is the word before "fn".
struct MethodDecl {
    Receiver receiver{Receiver::none};
    FnId fn;
};

using MemberData = std::variant<Field, MethodDecl>;

// A member of a struct (a field or a method) or a method of an impl, with its attributes. The span
// begins at the first attribute when there is one, as the span of an item does.
struct MemberNode {
    LocalSpan span;
    AttributeListId attributes;
    MemberData data;
};

// The members of a struct, in order. A kind of list of its own, whose elements are IDs: the list of
// the methods of an impl holds the same IDs and is another kind.
struct StructMemberTag;
using MemberIdCodec = IdCodec<MemberId>;
using StructMemberKind = ListKind<StructMemberTag, MemberIdCodec>;
using StructMemberListId = ListId<StructMemberKind>;

struct ImplMethodTag;
using ImplMethodKind = ListKind<ImplMethodTag, MemberIdCodec>;
using ImplMethodListId = ListId<ImplMethodKind>;

// [ "pub" ] "struct" IDENT [ generics ] [ ":" path ] "{" ... "}". The conformance is the one
// interface that the struct declares (reference: conformance = ":" path), or nothing. The span
// is the declaration node's.
struct StructDecl {
    bool pub{};
    LocalSpan name;
    GenericListId generics;
    std::optional<Path> conformance;
    StructMemberListId members;
};

// The payload types of an enum case, in order: a kind of list of its own, whose elements are IDs
// of types. A case with no payload has the empty list, and "a()" is not in the grammar.
struct PayloadTypeTag;
using PayloadTypeKind = ListKind<PayloadTypeTag, TypeIdCodec>;
using PayloadTypeListId = ListId<PayloadTypeKind>;

// enum_case = IDENT [ "(" type { "," type } [ "," ] ")" ]
struct EnumCase {
    Span name;
    PayloadTypeListId payload;
};

// An enum case without its file, which is the tree's.
struct LocalEnumCase {
    std::uint32_t name_begin{};
    std::uint32_t name_end{};
    PayloadTypeListId payload;
};

struct EnumCaseCodec {
    using Local = LocalEnumCase;
    using Value = EnumCase;

    [[nodiscard]] static constexpr Local encode(const EnumCase& enum_case) noexcept {
        return Local{.name_begin = enum_case.name.begin,
                     .name_end = enum_case.name.end,
                     .payload = enum_case.payload};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.name = Span{.file = file, .begin = local.name_begin, .end = local.name_end},
                     .payload = local.payload};
    }
};

// The cases of an enum, in order.
struct EnumCaseTag;
using EnumCaseKind = ListKind<EnumCaseTag, EnumCaseCodec>;
using EnumCaseListId = ListId<EnumCaseKind>;
using EnumCaseList = LocalList<EnumCaseCodec>;

// [ "pub" ] "enum" IDENT [ generics ] [ ":" path ] "{" ... "}"
struct EnumDecl {
    bool pub{};
    LocalSpan name;
    GenericListId generics;
    std::optional<Path> conformance;
    EnumCaseListId cases;
};

// [ receiver_mode ] "fn" fn_sig: a method of an interface, which has no body. It has no FnDecl,
// because a FnDecl has a body, and the parts of a signature are the ones that the two share.
struct MethodSig {
    Receiver receiver{Receiver::none};
    FnSignature signature;
};

// The node of a method signature, with its span: from the receiver word, or "fn", to the last token
// of the signature.
struct SigNode {
    LocalSpan span;
    MethodSig data;
};

// The method signatures of an interface, in order.
struct SigListTag;
using SigIdCodec = IdCodec<SigId>;
using SigListKind = ListKind<SigListTag, SigIdCodec>;
using SigListId = ListId<SigListKind>;

// [ "pub" ] "interface" IDENT "{" [ method_sig { list_sep method_sig } [ list_sep ] ] "}"
struct InterfaceDecl {
    bool pub{};
    LocalSpan name;
    SigListId sigs;
};

// "impl" path "for" type "{" [ method_decl { list_sep method_decl } [ list_sep ] ] "}". The path is
// the interface, and the type is the one that conforms. An impl takes no pub.
struct ImplDecl {
    Path path;
    TypeId type;
    ImplMethodListId methods;
};

// A declaration with attributes: "@a @b item". Its span begins at the first attribute, as the span
// of the item in the reference's grammar does (item = { attribute [ NL ] } ...), and it ends where
// the inner declaration ends. The inner declaration has the span of its own tokens, as if it had no
// attribute, and is never another AttributedDecl: all the attributes of an item are in one list.
// A declaration with no attribute is the declaration itself, with no wrapper.
struct AttributedDecl {
    AttributeListId attributes;
    DeclId inner;
};

// The order of the alternatives of DeclData matters: the digest hashes the index of each one, so a
// new alternative goes last. A function, a struct, an enum, an interface and an impl hold the ID of
// their payload in an arena of their own: inline, they would make every declaration larger (the
// FnDecl was 84 bytes and made every declaration 104).
using DeclData =
    std::variant<ImportDecl, TypeAlias, ErrorDecl, ConstDecl, FnId, TestDecl, ComptimeAssert,
                 StructId, EnumId, InterfaceId, ImplId, AttributedDecl>;

struct DeclNode {
    LocalSpan span;
    DeclData data;
};

}  // namespace nex
