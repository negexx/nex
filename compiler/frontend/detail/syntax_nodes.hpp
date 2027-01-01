// The nodes of the syntax tree that are not declarations: paths, expressions, types, statements and
// patterns, with the list kinds they use. Part of syntax.hpp, which documents them: include that.
#pragma once

#include "frontend/detail/syntax_ids.hpp"
#include "frontend/tree_storage.hpp"

#include <cstdint>
#include <optional>
#include <variant>

namespace nex {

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

// The word written before a call argument.
enum class ArgMarker : std::uint8_t { none, edit, take };

// [ "edit" | "take" ] expr. marker() says which contextual word was written (ADR 0054, ADR 0058);
// the span of the expression excludes it. The marker is the top two bits of the stored ID, so that
// it costs no byte in a tree: an argument's ID is below 2^30, as is a struct field's, which the
// analysis also packs. Only a source of 1 GiB or more can pass that, and the parser reports it
// where holds() says no.
class CallArg {
public:
    constexpr CallArg() noexcept = default;

    explicit constexpr CallArg(ExprId value, ArgMarker marker = ArgMarker::none) noexcept
        : bits_{value.index | (static_cast<std::uint32_t>(marker) << kShift)} {}

    [[nodiscard]] static constexpr bool holds(ExprId value) noexcept {
        return value.index <= kValue;
    }

    [[nodiscard]] constexpr ExprId value() const noexcept { return {.index = bits_ & kValue}; }

    [[nodiscard]] constexpr ArgMarker marker() const noexcept {
        return static_cast<ArgMarker>(bits_ >> kShift);
    }

private:
    static constexpr std::uint32_t kShift{30};
    static constexpr std::uint32_t kValue{(std::uint32_t{1} << kShift) - 1U};

    std::uint32_t bits_{};
};

static_assert(sizeof(CallArg) == sizeof(ExprId));

struct CallArgTag;
using CallArgCodec = IdCodec<CallArg>;
using CallArgKind = ListKind<CallArgTag, CallArgCodec>;
using CallArgListId = ListId<CallArgKind>;

// callee "(" [ arg { "," arg } [ "," ] ] ")". No arguments is an empty list.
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
    LocalSpan name;
    ExprId value;
};

struct FieldInitCodec {
    using Local = LocalFieldInit;
    using Value = FieldInit;

    [[nodiscard]] static constexpr Local encode(const FieldInit& field) noexcept {
        return Local{.name = SpanCodec::encode(field.name), .value = field.value};
    }

    [[nodiscard]] static constexpr Value decode(const Local& local, FileId file) noexcept {
        return Value{.name = SpanCodec::decode(local.name, file), .value = local.value};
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

// The access mode of a parameter, and of a match that writes one. A parameter that writes none is
// read, and the tree keeps that apart from a written read.
enum class AccessMode : std::uint8_t { implicit_read, read, edit, take };

// "match" [ "edit" | "take" ] expr "{" [ arm { list_sep arm } [ list_sep ] ] "}". No arms is an
// empty list. mode is edit or take where the contextual word was written (ADR 0056).
struct Match {
    ExprId scrutinee;
    ArmListId arms;
    std::optional<AccessMode> mode = std::nullopt;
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

}  // namespace nex
