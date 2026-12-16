// The syntax tree: arenas of nodes (declarations, statements, expressions, types, patterns, and the
// payloads of functions, structs, enums, interfaces and impls, their members and the method
// signatures of an interface), and the typed IDs between them.
//
// A node is a source range and a std::variant of one small struct for each production or group
// of productions, with an Error alternative that stands for a skipped region. Children are IDs,
// never pointers or references, so a vector that grows invalidates nothing that a node holds.
// A node holds no container either: a list (the segments of a path, the arguments of a type, the
// items of an import list) is a handle, and SyntaxTree::list(handle) reads it. The tree owns the
// storage of every list: one contiguous pool for each kind of element, and a handle is where its
// list starts in the pool and how many elements it has. A node stays a small value that is copied
// and destroyed flat, and no input makes either recurse.
//
// The tree knows its file, so nothing in it stores one. A node holds the span of its tokens, and a
// payload holds the span of a name, as a LocalSpan: the two offsets, 8 bytes where a Span has 16.
// SyntaxTree::span(local) builds the Span, with the tree's own FileId (index and revision), when a
// reader needs one. A list of spans does the same: its pool holds the offsets of each span, and
// list() gives a read-only view that builds the Span, with the tree's file, when an element is
// read. Every span that is added to such a list must name the tree's file. A list of IDs is stored
// as it is, and list() returns a std::span.
//
// IDs are local to their tree, list handles included. An ID is a plain index and means something
// only with the tree that made it: it is never shared between two trees, and an in-range ID used
// with the wrong tree cannot be detected. Whatever keeps an ID past the life of its tree, or passes
// it across a tree, cache or revision, pairs it with the tree's file(), which names the revision
// the tree was parsed from, and SourceMap then calls an old revision stale.
//
// Creation order is post-order: a node is added after all of its children. Inside one arena that
// makes a child's ID lower than its parent's. Across arenas there is no such order, because each
// category numbers its own nodes (a declaration's type has an index in the type arena). items()
// lists the top-level declarations in source order. Children are listed in source order inside a
// node. Names are the LocalSpan of the identifier token, or of the malformed (`error`) token that
// stands for the name: a binding, a parameter, a `for` binding, a `from` name and any other name
// can be either, and nothing in the node says which. A consumer must refuse a tree whose file has a
// diagnostic, or re-check the spelling of the name. Only the parser adds nodes to a tree in the
// product; the add functions are public so that a test can build a tree with a planted fault.
//
// Post-order also makes a failed region easy to undo: every node that a failed item made comes
// after every node that an earlier item made, so mark() before the item and rollback() after it
// leaves the arenas as they were, and the tree holds only nodes that items() reaches.
//
// A node's span covers its tokens from the first to the last, and nothing else: no line break
// that follows it, and nothing from a neighbour. One exception: the closing > of a type argument
// list can be the first byte of a >= token, which the parser splits (reference, Punctuation). The
// type, and any node that ends with it, then ends one byte into that token, and the next node
// begins at the = that is left.
#pragma once

#include "frontend/list_view.hpp"
#include "frontend/tree_storage.hpp"
#include "support/source_map.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

// A typed index into one arena of one tree. The six types are distinct and do not convert.
struct DeclId {
    std::uint32_t index{};

    friend bool operator==(const DeclId&, const DeclId&) = default;
    friend std::strong_ordering operator<=>(const DeclId&, const DeclId&) = default;
};

// The index of a function declaration in the function arena (FnDecl). A declaration of a function
// holds one, so that DeclNode stays at 36 bytes: its span (8) and the largest alternative of its
// variant, with the tag. An alternative larger than that goes out of line.
struct FnId {
    std::uint32_t index{};

    friend bool operator==(const FnId&, const FnId&) = default;
    friend std::strong_ordering operator<=>(const FnId&, const FnId&) = default;
};

// The indexes of the declaration payloads that live out of line, as FnId does, so that DeclNode
// stays at 36 bytes (the rule: no alternative of DeclData is larger than an ImportDecl or a
// ConstDecl, 24 bytes each): a struct, an enum, an interface and an impl each have an arena of
// their own. The members of a struct or an impl and the method signatures of an interface are nodes
// of two more.
struct StructId {
    std::uint32_t index{};

    friend bool operator==(const StructId&, const StructId&) = default;
    friend std::strong_ordering operator<=>(const StructId&, const StructId&) = default;
};

struct EnumId {
    std::uint32_t index{};

    friend bool operator==(const EnumId&, const EnumId&) = default;
    friend std::strong_ordering operator<=>(const EnumId&, const EnumId&) = default;
};

struct InterfaceId {
    std::uint32_t index{};

    friend bool operator==(const InterfaceId&, const InterfaceId&) = default;
    friend std::strong_ordering operator<=>(const InterfaceId&, const InterfaceId&) = default;
};

struct ImplId {
    std::uint32_t index{};

    friend bool operator==(const ImplId&, const ImplId&) = default;
    friend std::strong_ordering operator<=>(const ImplId&, const ImplId&) = default;
};

struct MemberId {
    std::uint32_t index{};

    friend bool operator==(const MemberId&, const MemberId&) = default;
    friend std::strong_ordering operator<=>(const MemberId&, const MemberId&) = default;
};

struct SigId {
    std::uint32_t index{};

    friend bool operator==(const SigId&, const SigId&) = default;
    friend std::strong_ordering operator<=>(const SigId&, const SigId&) = default;
};

struct StmtId {
    std::uint32_t index{};

    friend bool operator==(const StmtId&, const StmtId&) = default;
    friend std::strong_ordering operator<=>(const StmtId&, const StmtId&) = default;
};

struct ExprId {
    std::uint32_t index{};

    friend bool operator==(const ExprId&, const ExprId&) = default;
    friend std::strong_ordering operator<=>(const ExprId&, const ExprId&) = default;
};

struct TypeId {
    std::uint32_t index{};

    friend bool operator==(const TypeId&, const TypeId&) = default;
    friend std::strong_ordering operator<=>(const TypeId&, const TypeId&) = default;
};

struct PatternId {
    std::uint32_t index{};

    friend bool operator==(const PatternId&, const PatternId&) = default;
    friend std::strong_ordering operator<=>(const PatternId&, const PatternId&) = default;
};

// A span without its file, which is the tree's: the two offsets. It is what a node or a payload
// stores, and what a list of spans stores. Read it as a Span with SyntaxTree::span.
struct LocalSpan {
    std::uint32_t begin{};
    std::uint32_t end{};
};

struct SpanCodec {
    using Local = LocalSpan;
    using Value = Span;

    [[nodiscard]] static constexpr Local encode(const Span& span) noexcept {
        return Local{.begin = span.begin, .end = span.end};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Span{.file = file, .begin = local.begin, .end = local.end};
    }
};

// The kinds of list. Each is a tag that only names it and the codec of its elements, and each has
// a handle type and a pool of its own, whatever codec it shares.
//
// The segments of a path: spans of identifier tokens.
struct SegmentTag;
using SegmentKind = ListKind<SegmentTag, SpanCodec>;
using SegmentListId = ListId<SegmentKind>;
using SegmentList = LocalList<SpanCodec>;

// The arguments of a named type: types, which are IDs.
struct TypeArgTag;
using TypeIdCodec = IdCodec<TypeId>;
using TypeArgKind = ListKind<TypeArgTag, TypeIdCodec>;
using TypeListId = ListId<TypeArgKind>;

// IDENT { "." IDENT }: at least one segment, each the span of an identifier token.
struct Path {
    SegmentListId segments;
};

// ----- Expressions -----

enum class LiteralKind { integer, floating, string, boolean_true, boolean_false };

// A literal. Its text is the node's span in the source.
struct Literal {
    LiteralKind kind{LiteralKind::integer};
};

// A name or a dotted path read as far as it goes: a.b.c is one path, not a member of a member.
struct PathExpr {
    Path path;
};

// A skipped region of source.
struct ErrorExpr {};

// "self"
struct SelfExpr {};

// "." IDENT: a case whose enum the context names. A payload case is a Call of it.
struct ContextCase {
    LocalSpan name;
};

// "(" expr ")". The node stays in the tree: the span of a parenthesised expression includes its
// parentheses, and a formatter needs to know that they were written.
struct Paren {
    ExprId inner;
};

enum class UnaryOp { negate, logical_not };

// ( "-" | "!" ) expr
struct Unary {
    UnaryOp op{UnaryOp::negate};
    ExprId operand;
};

// The binary operators, tightest first. catch is a CatchExpr, not one of these.
enum class BinaryOp {
    multiply,
    divide,
    remainder,
    add,
    subtract,
    equal,
    not_equal,
    less,
    less_equal,
    greater,
    greater_equal,
    logical_and,
    logical_or,
};

struct Binary {
    BinaryOp op{BinaryOp::add};
    ExprId lhs;
    ExprId rhs;
};

// The arguments of a call: expressions, which are IDs. A kind of its own although another kind of
// list also holds ExprId: the tags differ, so the handles do (see tree_storage.hpp).
struct CallArgTag;
using ExprIdCodec = IdCodec<ExprId>;
using CallArgKind = ListKind<CallArgTag, ExprIdCodec>;
using CallArgListId = ListId<CallArgKind>;

// callee "(" [ expr { "," expr } [ "," ] ] ")". No arguments is an empty list.
struct Call {
    ExprId callee;
    CallArgListId args;
};

// The inside of "[" ... "]" after an expression: [ bound ] ".." [ bound ] | bound, where a bound is
// [ "^" ] expr. A subscript that is no range has its one bound as lower. A from-end flag is set
// only for a bound that is there.
struct Subscript {
    std::optional<ExprId> lower;
    std::optional<ExprId> upper;
    bool lower_from_end{};
    bool upper_from_end{};
    bool is_range{};
};

struct Index {
    ExprId base;
    Subscript subscript;
};

// base "." IDENT. A bare path is a PathExpr, so the base is something else: a call, a
// parenthesised expression, self, and so on.
struct Member {
    ExprId base;
    LocalSpan name;
};

// operand "?"
struct Propagate {
    ExprId operand;
};

// An element of an array literal: an expression, or a spread of one (".." expr).
struct ArrayElement {
    ExprId value;
    bool spread{};
};

// An element is stored as it is, which is what IdCodec does for any value that is its own stored
// form.
struct ArrayElementTag;
using ArrayElementCodec = IdCodec<ArrayElement>;
using ArrayElementKind = ListKind<ArrayElementTag, ArrayElementCodec>;
using ArrayElementListId = ListId<ArrayElementKind>;

// "[" [ element { "," element } [ "," ] ] "]". No elements is an empty list.
struct ArrayLiteral {
    ArrayElementListId elements;
};

// IDENT ":" expr
struct FieldInit {
    Span name;
    ExprId value;
};

// A field initializer without its file, which is the tree's.
struct LocalFieldInit {
    std::uint32_t name_begin{};
    std::uint32_t name_end{};
    ExprId value;
};

struct FieldInitCodec {
    using Local = LocalFieldInit;
    using Value = FieldInit;

    [[nodiscard]] static constexpr Local encode(const FieldInit& field) noexcept {
        return Local{
            .name_begin = field.name.begin, .name_end = field.name.end, .value = field.value};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.name = Span{.file = file, .begin = local.name_begin, .end = local.name_end},
                     .value = local.value};
    }
};

struct FieldInitTag;
using FieldInitKind = ListKind<FieldInitTag, FieldInitCodec>;
using FieldInitListId = ListId<FieldInitKind>;
using FieldInitList = LocalList<FieldInitCodec>;

// path "{" [ field_init { list_sep field_init } [ list_sep ] ] "}". No fields is an empty list.
struct StructLiteral {
    Path path;
    FieldInitListId fields;
};

// lhs "catch" [ "|" IDENT "|" ] handler. The handler is an expression, or a block: the block is a
// BlockExpr, so that the node stays as small as it was (a variant of an expression and a statement
// would make every expression node 4 bytes larger).
struct CatchExpr {
    ExprId lhs;
    std::optional<LocalSpan> capture;
    ExprId handler;
};

// A block where an expression is expected: the handler of a catch and the body of a match arm.
// Its span is the span of its block, which is a BlockStmt. Nothing else makes one.
struct BlockExpr {
    StmtId block;
};

// pattern "=>" ( expr | block ). The body of an arm that is a block is a BlockExpr.
struct Arm {
    PatternId pattern;
    ExprId body;
};

// The arms of a match, in order. A kind of list of its own, whose elements are stored as they are.
struct ArmTag;
using ArmCodec = IdCodec<Arm>;
using ArmKind = ListKind<ArmTag, ArmCodec>;
using ArmListId = ListId<ArmKind>;

// "match" expr "{" [ arm { list_sep arm } [ list_sep ] ] "}". No arms is an empty list.
struct Match {
    ExprId scrutinee;
    ArmListId arms;
};

// The error alternative keeps its place, and the alternatives that came after the first ones are
// appended: the recorded digests of the storage test include the index of an alternative.
using ExprData = std::variant<Literal, PathExpr, ErrorExpr, SelfExpr, ContextCase, Paren, Unary,
                              Binary, Call, Index, Member, Propagate, ArrayLiteral, StructLiteral,
                              CatchExpr, Match, BlockExpr>;

struct ExprNode {
    LocalSpan span;
    ExprData data;
};

// ----- Types -----

// path [ "<" type { "," type } ">" ]. No arguments is an empty list: an empty list in the source
// is a syntax error.
struct NamedType {
    Path path;
    TypeListId type_args;
};

// "[" type ";" expr "]"
struct ArrayType {
    TypeId element;
    ExprId length;
};

struct ErrorType {};

using TypeData = std::variant<NamedType, ArrayType, ErrorType>;

struct TypeNode {
    LocalSpan span;
    TypeData data;
};

// ----- Statements -----

// The statements of a block. A kind of list of its own, whose elements are IDs.
struct StmtListTag;
using StmtIdCodec = IdCodec<StmtId>;
using StmtListKind = ListKind<StmtListTag, StmtIdCodec>;
using StmtListId = ListId<StmtListKind>;

// A skipped region of source: the tokens of a statement that failed, from its first token to the
// last one that is not a line break. The parser makes one for each statement that holds an error
// (slice 3, step 10b).
struct ErrorStmt {};

enum class BindingKind : std::uint8_t { let, var };

// ( "let" | "var" ) IDENT [ ":" type ] "=" expr
struct Binding {
    BindingKind kind{BindingKind::let};
    LocalSpan name;
    std::optional<TypeId> type;
    ExprId init;
};

// The const of a block: "const" IDENT [ ":" type ] "=" expr. The same parts as a ConstDecl, with
// no pub, since a statement is never public.
struct ConstStmt {
    LocalSpan name;
    std::optional<TypeId> type;
    ExprId init;
};

// "_" "=" expr
struct Discard {
    ExprId expr;
};

enum class AssignOp : std::uint8_t { assign, add, subtract, multiply, divide, remainder };

// place assign_op expr. The place is a name, a member or an index: the parser checks it.
struct Assignment {
    ExprId place;
    AssignOp op{AssignOp::assign};
    ExprId value;
};

// "return" [ expr ]. No value is a bare return.
struct Return {
    std::optional<ExprId> value;
};

// "throw" expr
struct Throw {
    ExprId value;
};

// An expression that stands as a statement: a call, a call followed by "?" or "catch", or a match.
struct ExprStmt {
    ExprId expr;
};

// "{" statement { NL statement } "}". A block is a statement, so a function body or a test body is
// the ID of one of these.
struct BlockStmt {
    StmtListId statements;
};

// "comptime" "assert" "(" expr ")", as an item and as a statement. The span begins at comptime.
struct ComptimeAssert {
    ExprId condition;
};

// "if" expr block [ "else" ( if_stmt | block ) ]. Both blocks are the IDs of BlockStmts. The else
// is a block, or a nested If that stands for "else if": a chain of any length is a loop in the
// parser and opens no level of nesting (parser_depth.hpp).
struct If {
    ExprId condition;
    StmtId then_block;
    std::optional<StmtId> else_branch;
};

// "for" ( IDENT | "_" ) "in" expr ".." expr block. The binding is the span of its token, and
// wildcard says that the token is "_" and no name.
struct For {
    LocalSpan binding;
    bool wildcard{};
    ExprId from;
    ExprId to;
    StmtId body;
};

using StmtData = std::variant<ErrorStmt, Binding, ConstStmt, Discard, Assignment, Return, Throw,
                              ExprStmt, BlockStmt, ComptimeAssert, If, For>;

struct StmtNode {
    LocalSpan span;
    StmtData data;
};

// A malformed token of the lexer that stands for a pattern: one node of exactly that token. It has
// no diagnostic of its own, the NX0101 of the token is its diagnostic.
struct ErrorPattern {};

// "_"
struct WildcardPattern {};

// IDENT: a bare name binds. The name is the span of the node, and is kept as a field so that a
// reader of the tree finds names in the same place everywhere.
struct BindingPattern {
    LocalSpan name;
};

// The payload patterns of a case pattern. A kind of list of its own, whose elements are IDs.
struct PatternListTag;
using PatternIdCodec = IdCodec<PatternId>;
using PatternListKind = ListKind<PatternListTag, PatternIdCodec>;
using PatternListId = ListId<PatternListKind>;

// ( "." IDENT | IDENT "." path ) [ "(" [ pattern { "," pattern } [ "," ] ] ")" ]. The last segment
// of the path is the case: a leading dot has one segment, and Lookup.found has two. The parentheses
// are kept apart from the payload: `.ok()` has has_payload and an empty list, and `.none` has
// neither.
struct CasePattern {
    Path path;
    PatternListId payload;
    bool leading_dot{};
    bool has_payload{};
};

// The error alternative keeps its place, as for the expressions.
using PatternData = std::variant<ErrorPattern, WildcardPattern, BindingPattern, CasePattern>;

struct PatternNode {
    LocalSpan span;
    PatternData data;
};

// ----- Declarations -----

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

// One owning tree of one file revision.
class SyntaxTree {
public:
    // The pool of each kind of list, in the order of the sizes that a Mark holds. A new kind of
    // list is covered by mark(), rollback() and add_list() by being in this tuple, and by nothing
    // else: declare its tag, its kind and its handle alias, and add ListPool<TheKind> here (the
    // codec too when no existing one fits). The test SyntaxTreeLists.EveryPoolOfTheTreeRollsBack
    // walks this tuple and fails if a pool is not rolled back.
    using Pools =
        std::tuple<ListPool<SegmentKind>, ListPool<TypeArgKind>, ListPool<ImportItemKind>,
                   ListPool<CallArgKind>, ListPool<ArrayElementKind>, ListPool<FieldInitKind>,
                   ListPool<ParamKind>, ListPool<GenericParamKind>, ListPool<ConstraintKind>,
                   ListPool<StmtListKind>, ListPool<ArmKind>, ListPool<PatternListKind>,
                   ListPool<AttributeKind>, ListPool<AttrArgKind>, ListPool<StructMemberKind>,
                   ListPool<ImplMethodKind>, ListPool<EnumCaseKind>, ListPool<PayloadTypeKind>,
                   ListPool<SigListKind>>;

    // Where the size of the pool of a kind is in Mark::lists.
    template <typename Kind> [[nodiscard]] static consteval std::size_t pool_index() noexcept {
        constexpr std::size_t kAt = tree_storage::IndexIn<ListPool<Kind>, Pools>::find();
        static_assert(kAt < std::tuple_size_v<Pools>,
                      "a kind of list that the tree has no pool for");
        return kAt;
    }

    explicit SyntaxTree(FileId file) noexcept : file_{file} {}

    // The revision of the file that this tree was parsed from.
    [[nodiscard]] FileId file() const noexcept { return file_; }

    // The span of a node, or of a name in a payload, as a Span of this tree's file: the stored
    // offsets with the FileId (index and revision) that the tree was made for. The local span must
    // be one that this tree stores, as for an ID.
    [[nodiscard]] constexpr Span span(LocalSpan local) const noexcept {
        return SpanCodec::decode(local, file_);
    }

    // The top-level declarations, in source order. A declaration that holds a syntax error is an
    // error declaration at its place, and the parse goes on with the items after it.
    [[nodiscard]] std::span<const DeclId> items() const noexcept { return items_; }

    // True when id names a node of this tree. The accessors below require it: a hardened build
    // traps on an ID that is not in range.
    [[nodiscard]] bool contains(DeclId id) const noexcept { return id.index < decls_.size(); }

    [[nodiscard]] bool contains(FnId id) const noexcept { return id.index < fns_.size(); }

    [[nodiscard]] bool contains(StructId id) const noexcept { return id.index < structs_.size(); }

    [[nodiscard]] bool contains(EnumId id) const noexcept { return id.index < enums_.size(); }

    [[nodiscard]] bool contains(InterfaceId id) const noexcept {
        return id.index < interfaces_.size();
    }

    [[nodiscard]] bool contains(ImplId id) const noexcept { return id.index < impls_.size(); }

    [[nodiscard]] bool contains(MemberId id) const noexcept { return id.index < members_.size(); }

    [[nodiscard]] bool contains(SigId id) const noexcept { return id.index < sigs_.size(); }

    [[nodiscard]] bool contains(StmtId id) const noexcept { return id.index < stmts_.size(); }

    [[nodiscard]] bool contains(ExprId id) const noexcept { return id.index < exprs_.size(); }

    [[nodiscard]] bool contains(TypeId id) const noexcept { return id.index < types_.size(); }

    [[nodiscard]] bool contains(PatternId id) const noexcept { return id.index < patterns_.size(); }

    // True when the list lies inside the storage of this tree.
    template <typename Kind> [[nodiscard]] bool contains(ListId<Kind> id) const noexcept {
        return pool<Kind>().contains(id);
    }

    [[nodiscard]] const DeclNode& decl(DeclId id) const noexcept { return decls_[id.index]; }

    [[nodiscard]] const FnDecl& fn(FnId id) const noexcept { return fns_[id.index]; }

    [[nodiscard]] const StructDecl& struct_decl(StructId id) const noexcept {
        return structs_[id.index];
    }

    [[nodiscard]] const EnumDecl& enum_decl(EnumId id) const noexcept { return enums_[id.index]; }

    [[nodiscard]] const InterfaceDecl& interface_decl(InterfaceId id) const noexcept {
        return interfaces_[id.index];
    }

    [[nodiscard]] const ImplDecl& impl_decl(ImplId id) const noexcept { return impls_[id.index]; }

    [[nodiscard]] const MemberNode& member(MemberId id) const noexcept {
        return members_[id.index];
    }

    [[nodiscard]] const SigNode& sig(SigId id) const noexcept { return sigs_[id.index]; }

    [[nodiscard]] const StmtNode& stmt(StmtId id) const noexcept { return stmts_[id.index]; }

    [[nodiscard]] const ExprNode& expr(ExprId id) const noexcept { return exprs_[id.index]; }

    [[nodiscard]] const TypeNode& type(TypeId id) const noexcept { return types_[id.index]; }

    [[nodiscard]] const PatternNode& pattern(PatternId id) const noexcept {
        return patterns_[id.index];
    }

private:
    // The pool of the lists of one kind, const when the tree is. It comes before list() and
    // attributes_of(), whose deduced return types need this definition.
    template <typename Kind> [[nodiscard]] auto& pool(this auto&& self) noexcept {
        return std::get<ListPool<Kind>>(self.pools_);
    }

public:
    // The elements of a list, in source order. The handle must be one of this tree (contains).
    // The view is valid until the tree is changed: an add or a rollback may move or remove the
    // storage that it looks at. Segments and import items are rebuilt, with this tree's file, as
    // they are read.
    template <typename Kind> [[nodiscard]] auto list(ListId<Kind> id) const noexcept {
        return pool<Kind>().view(id, file_);
    }

    // The declaration of an item under its attributes: the inner declaration of an AttributedDecl,
    // and the declaration itself when it has no attribute, so that a consumer need not know that an
    // item with attributes is wrapped.
    [[nodiscard]] DeclId declaration_of(DeclId id) const noexcept {
        const auto* wrapper = std::get_if<AttributedDecl>(&decl(id).data);
        return wrapper != nullptr ? wrapper->inner : id;
    }

    // The attributes of an item, in order: the empty list for a declaration with none.
    [[nodiscard]] auto attributes_of(DeclId id) const noexcept {
        const auto* wrapper = std::get_if<AttributedDecl>(&decl(id).data);
        return list(wrapper != nullptr ? wrapper->attributes : AttributeListId{});
    }

    // The number of nodes of each category: the IDs of a category are 0 up to its count.
    [[nodiscard]] std::uint32_t decl_count() const noexcept {
        return tree_storage::count_of(std::span{decls_});
    }

    [[nodiscard]] std::uint32_t fn_count() const noexcept {
        return tree_storage::count_of(std::span{fns_});
    }

    [[nodiscard]] std::uint32_t struct_count() const noexcept {
        return tree_storage::count_of(std::span{structs_});
    }

    [[nodiscard]] std::uint32_t enum_count() const noexcept {
        return tree_storage::count_of(std::span{enums_});
    }

    [[nodiscard]] std::uint32_t interface_count() const noexcept {
        return tree_storage::count_of(std::span{interfaces_});
    }

    [[nodiscard]] std::uint32_t impl_count() const noexcept {
        return tree_storage::count_of(std::span{impls_});
    }

    [[nodiscard]] std::uint32_t member_count() const noexcept {
        return tree_storage::count_of(std::span{members_});
    }

    [[nodiscard]] std::uint32_t sig_count() const noexcept {
        return tree_storage::count_of(std::span{sigs_});
    }

    [[nodiscard]] std::uint32_t stmt_count() const noexcept {
        return tree_storage::count_of(std::span{stmts_});
    }

    [[nodiscard]] std::uint32_t expr_count() const noexcept {
        return tree_storage::count_of(std::span{exprs_});
    }

    [[nodiscard]] std::uint32_t type_count() const noexcept {
        return tree_storage::count_of(std::span{types_});
    }

    [[nodiscard]] std::uint32_t pattern_count() const noexcept {
        return tree_storage::count_of(std::span{patterns_});
    }

    // The number of nodes in all twelve arenas (a function is a node of the function arena, and a
    // struct, an enum, an interface and an impl are each a node of theirs).
    [[nodiscard]] std::uint64_t node_count() const noexcept {
        return std::uint64_t{decl_count()} + fn_count() + struct_count() + enum_count() +
               interface_count() + impl_count() + member_count() + sig_count() + stmt_count() +
               expr_count() + type_count() + pattern_count();
    }

    // The size of each arena and of the pool of each kind of list element at one moment. lists
    // holds one size for each pool of Pools, at pool_index<Kind>(). These count elements of lists,
    // and not nodes: node_count and rollback's result count nodes only.
    struct Mark {
        std::uint32_t decls{};
        std::uint32_t fns{};
        std::uint32_t structs{};
        std::uint32_t enums{};
        std::uint32_t interfaces{};
        std::uint32_t impls{};
        std::uint32_t members{};
        std::uint32_t sigs{};
        std::uint32_t stmts{};
        std::uint32_t exprs{};
        std::uint32_t types{};
        std::uint32_t patterns{};
        std::array<std::uint32_t, std::tuple_size_v<Pools>> lists{};

        friend bool operator==(const Mark&, const Mark&) = default;
    };

    [[nodiscard]] Mark mark() const noexcept {
        Mark now{.decls = decl_count(),
                 .fns = fn_count(),
                 .structs = struct_count(),
                 .enums = enum_count(),
                 .interfaces = interface_count(),
                 .impls = impl_count(),
                 .members = member_count(),
                 .sigs = sig_count(),
                 .stmts = stmt_count(),
                 .exprs = expr_count(),
                 .types = type_count(),
                 .patterns = pattern_count()};
        std::apply(
            [&now](const auto&... pools) noexcept {
                std::size_t at = 0;
                ((now.lists.at(at++) = pools.size()), ...);
            },
            pools_);
        return now;
    }

    // Removes every node and every list element added after the mark, which should come from this
    // tree with no rollback to an earlier mark since. Their IDs and handles are made again by later
    // adds, so none of a removed node or list may be kept. items() is not changed: the caller has
    // not added an item for the removed region. A mark that names more nodes or list elements than
    // an arena or a pool holds (a stale mark, or one from another tree) removes nothing from that
    // one: each field is clamped to its size. Returns how many nodes were removed, not counting
    // lists. Only the parser and the tests that plant a tree call this; a consumer reads the tree.
    std::uint64_t rollback(const Mark& to) {
        const std::uint64_t before = node_count();
        tree_storage::truncate(decls_, to.decls);
        tree_storage::truncate(fns_, to.fns);
        tree_storage::truncate(structs_, to.structs);
        tree_storage::truncate(enums_, to.enums);
        tree_storage::truncate(interfaces_, to.interfaces);
        tree_storage::truncate(impls_, to.impls);
        tree_storage::truncate(members_, to.members);
        tree_storage::truncate(sigs_, to.sigs);
        tree_storage::truncate(stmts_, to.stmts);
        tree_storage::truncate(exprs_, to.exprs);
        tree_storage::truncate(types_, to.types);
        tree_storage::truncate(patterns_, to.patterns);
        std::apply(
            [&to](auto&... pools) {
                std::size_t at = 0;
                (pools.truncate(to.lists.at(at++)), ...);
            },
            pools_);
        return before - node_count();
    }

    // Adds a node and returns its ID. Only the parser and the tests that plant a tree call this; a
    // consumer reads the tree. A tree holds fewer than 2^32 nodes
    // of a category: every node covers a token, and a file under 4 GiB has fewer tokens. Every
    // node is trivially copyable (it holds spans, IDs and handles, never a container), so there is
    // nothing to move.
    [[nodiscard]] DeclId add(DeclNode node) { return append<DeclId>(decls_, node); }

    [[nodiscard]] FnId add(FnDecl node) { return append<FnId>(fns_, node); }

    [[nodiscard]] StructId add(StructDecl node) { return append<StructId>(structs_, node); }

    [[nodiscard]] EnumId add(EnumDecl node) { return append<EnumId>(enums_, node); }

    [[nodiscard]] InterfaceId add(InterfaceDecl node) {
        return append<InterfaceId>(interfaces_, node);
    }

    [[nodiscard]] ImplId add(ImplDecl node) { return append<ImplId>(impls_, node); }

    [[nodiscard]] MemberId add(MemberNode node) { return append<MemberId>(members_, node); }

    [[nodiscard]] SigId add(SigNode node) { return append<SigId>(sigs_, node); }

    [[nodiscard]] StmtId add(StmtNode node) { return append<StmtId>(stmts_, node); }

    [[nodiscard]] ExprId add(ExprNode node) { return append<ExprId>(exprs_, node); }

    [[nodiscard]] TypeId add(TypeNode node) { return append<TypeId>(types_, node); }

    [[nodiscard]] PatternId add(PatternNode node) { return append<PatternId>(patterns_, node); }

    // Adds a list, a copy of the elements, to the end of the pool of its kind and returns its
    // handle. Create the elements' own nodes first, as for any node: a list is added after
    // everything that it names. A Span element is stored without its file, which the codec drops,
    // so the file of a Span that is added is NOT checked: it is taken to be this tree's, and a
    // Span of another file reads back as this tree's. The empty list takes no storage and is the
    // default handle. Only the parser and the tests that plant a tree call this; a consumer reads
    // the tree.
    template <typename Kind>
    [[nodiscard]] ListId<Kind> add_list(std::span<const typename Kind::Codec::Value> elements) {
        return pool<Kind>().append(elements);
    }

    // Adds id to the top-level declarations, after the ones before it. Only the parser and the
    // tests that plant a tree call this; a consumer reads the tree.
    void add_item(DeclId id) {
        tree_storage::make_room(items_, 1);
        items_.push_back(id);
    }

private:
    template <typename Id, typename Node>
    [[nodiscard]] static Id append(std::vector<Node>& nodes, Node node) {
        const Id id{.index = tree_storage::count_of(std::span<const Node>{nodes})};
        tree_storage::make_room(nodes, 1);
        nodes.push_back(node);
        return id;
    }

    FileId file_;
    std::vector<DeclId> items_;
    std::vector<DeclNode> decls_;
    std::vector<FnDecl> fns_;
    std::vector<StructDecl> structs_;
    std::vector<EnumDecl> enums_;
    std::vector<InterfaceDecl> interfaces_;
    std::vector<ImplDecl> impls_;
    std::vector<MemberNode> members_;
    std::vector<SigNode> sigs_;
    std::vector<StmtNode> stmts_;
    std::vector<ExprNode> exprs_;
    std::vector<TypeNode> types_;
    std::vector<PatternNode> patterns_;
    Pools pools_;
};

static_assert(std::ranges::random_access_range<SegmentList>);
static_assert(std::ranges::sized_range<SegmentList>);
static_assert(std::ranges::view<SegmentList>);
static_assert(std::ranges::borrowed_range<SegmentList>);
static_assert(std::ranges::random_access_range<ImportItemList>);
static_assert(std::ranges::sized_range<ImportItemList>);
static_assert(std::ranges::view<ImportItemList>);
static_assert(std::ranges::borrowed_range<ImportItemList>);
// The handles of the kinds of list are distinct types: one kind cannot stand for another, and a
// handle is a pair of counts, copied as such.
static_assert(!std::is_same_v<SegmentListId, TypeListId>);
static_assert(!std::is_same_v<SegmentListId, ImportItemListId>);
static_assert(!std::is_same_v<TypeListId, ImportItemListId>);
static_assert(!std::is_convertible_v<SegmentListId, TypeListId>);
static_assert(!std::is_convertible_v<TypeListId, ImportItemListId>);
static_assert(!std::is_convertible_v<ImportItemListId, SegmentListId>);
// Two kinds of list that hold one element type (ExprId) still have handles of their own.
static_assert(!std::is_same_v<CallArgListId, TypeListId>);
static_assert(!std::is_convertible_v<CallArgListId, ArrayElementListId>);
static_assert(!std::is_convertible_v<ArrayElementListId, FieldInitListId>);
static_assert(!std::is_constructible_v<TypeListId, SegmentListId>);
static_assert(std::is_trivially_copyable_v<SegmentListId> && sizeof(SegmentListId) == 8);
static_assert(SegmentListId{} == SegmentListId{.first = 0, .count = 0});
static_assert(std::is_trivially_copyable_v<LocalSpan>);
static_assert(std::is_trivially_copyable_v<LocalImportItem>);
static_assert(std::is_trivially_copyable_v<LocalFieldInit>);
static_assert(std::ranges::random_access_range<FieldInitList>);
static_assert(std::ranges::sized_range<FieldInitList>);
static_assert(std::ranges::view<FieldInitList>);
static_assert(std::ranges::borrowed_range<FieldInitList>);
static_assert(std::ranges::random_access_range<ParamList>);
static_assert(std::ranges::sized_range<ParamList>);
static_assert(std::ranges::view<ParamList>);
static_assert(std::ranges::borrowed_range<ParamList>);
// The new kinds of list hold four different element types, so their handles are four types.
static_assert(!std::is_same_v<ParamListId, GenericListId>);
static_assert(!std::is_same_v<ConstraintListId, StmtListId>);
static_assert(!std::is_convertible_v<ParamListId, StmtListId>);
static_assert(!std::is_convertible_v<ConstraintListId, GenericListId>);
// The lists of arms and of payload patterns are kinds of their own, and no existing handle fits.
static_assert(!std::is_same_v<ArmListId, StmtListId>);
static_assert(!std::is_same_v<PatternListId, StmtListId>);
static_assert(!std::is_convertible_v<ArmListId, PatternListId>);
static_assert(!std::is_convertible_v<PatternListId, CallArgListId>);
// The lists of the declarations are kinds of their own. The members of a struct and the methods of
// an impl both hold MemberId, and the payload types of a case and the arguments of a type both hold
// TypeId: the tags keep the handles apart.
static_assert(!std::is_same_v<StructMemberListId, ImplMethodListId>);
static_assert(!std::is_convertible_v<StructMemberListId, ImplMethodListId>);
static_assert(!std::is_same_v<PayloadTypeListId, TypeListId>);
static_assert(!std::is_convertible_v<PayloadTypeListId, TypeListId>);
static_assert(!std::is_convertible_v<AttributeListId, AttrArgListId>);
static_assert(!std::is_convertible_v<SigListId, StructMemberListId>);
static_assert(std::ranges::random_access_range<AttributeList>);
static_assert(std::ranges::sized_range<AttributeList>);
static_assert(std::ranges::view<AttributeList>);
static_assert(std::ranges::borrowed_range<AttributeList>);
static_assert(std::ranges::random_access_range<AttrArgList>);
static_assert(std::ranges::random_access_range<EnumCaseList>);
static_assert(std::is_trivially_copyable_v<LocalAttribute>);
static_assert(std::is_trivially_copyable_v<LocalAttrArg>);
static_assert(std::is_trivially_copyable_v<LocalEnumCase>);

// The nodes stay flat: copying or destroying an arena runs no code per node.
static_assert(std::is_trivially_copyable_v<DeclNode>);
static_assert(std::is_trivially_copyable_v<StmtNode>);
static_assert(std::is_trivially_copyable_v<ExprNode>);
static_assert(std::is_trivially_copyable_v<TypeNode>);
static_assert(std::is_trivially_copyable_v<PatternNode>);
static_assert(std::is_trivially_copyable_v<MemberNode>);
static_assert(std::is_trivially_copyable_v<SigNode>);
static_assert(std::is_trivially_copyable_v<FnDecl>);
static_assert(std::is_trivially_copyable_v<StructDecl>);
static_assert(std::is_trivially_copyable_v<EnumDecl>);
static_assert(std::is_trivially_copyable_v<InterfaceDecl>);
static_assert(std::is_trivially_copyable_v<ImplDecl>);

}  // namespace nex
