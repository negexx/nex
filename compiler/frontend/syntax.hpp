// The syntax tree: five arenas of nodes (declarations, statements, expressions, types, patterns),
// and the typed IDs between them.
//
// A node is a source range and a std::variant of one small struct for each production or group
// of productions, with an Error alternative that stands for a skipped region. Children are IDs,
// never pointers or references, so a vector that grows invalidates nothing that a node holds.
// A tree is destroyed and copied by flat vector operations, so no input makes either recurse.
//
// IDs are local to their tree. An ID is a plain index and means something only with the tree
// that made it: it is never shared between two trees, and an in-range ID used with the wrong tree
// cannot be detected. Whatever keeps an ID past the life of its tree, or passes it across a tree,
// cache or revision, pairs it with the tree's file(), which names the revision the tree was parsed
// from, and SourceMap then calls an old revision stale.
//
// Creation order is post-order: a node is added after all of its children. Inside one arena that
// makes a child's ID lower than its parent's. Across arenas there is no such order, because each
// category numbers its own nodes (a declaration's type has an index in the type arena). items()
// lists the top-level declarations in source order. Children are listed in source order inside a
// node. Names are the Span of the identifier token. Only the parser adds nodes to a tree in the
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

#include "support/source_map.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

// A typed index into one arena of one tree. The five types are distinct and do not convert.
struct DeclId {
    std::uint32_t index{};

    friend bool operator==(const DeclId&, const DeclId&) = default;
    friend std::strong_ordering operator<=>(const DeclId&, const DeclId&) = default;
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

// IDENT { "." IDENT }: at least one segment, each the span of an identifier token.
struct Path {
    std::vector<Span> segments;
};

// ----- Expressions. This step has only what an array length needs. -----

enum class LiteralKind { integer, floating, string, boolean_true, boolean_false };

// A literal. Its text is the node's span in the source.
struct Literal {
    LiteralKind kind{LiteralKind::integer};
};

struct PathExpr {
    Path path;
};

// A skipped region of source.
struct ErrorExpr {};

using ExprData = std::variant<Literal, PathExpr, ErrorExpr>;

struct ExprNode {
    Span span;
    ExprData data;
};

// ----- Types -----

// path [ "<" type { "," type } ">" ]. No arguments is an empty list: an empty list in the source
// is a syntax error.
struct NamedType {
    Path path;
    std::vector<TypeId> type_args;
};

// "[" type ";" expr "]"
struct ArrayType {
    TypeId element;
    ExprId length;
};

struct ErrorType {};

using TypeData = std::variant<NamedType, ArrayType, ErrorType>;

struct TypeNode {
    Span span;
    TypeData data;
};

// ----- Statements and patterns: none yet -----

struct ErrorStmt {};

using StmtData = std::variant<ErrorStmt>;

struct StmtNode {
    Span span;
    StmtData data;
};

struct ErrorPattern {};

using PatternData = std::variant<ErrorPattern>;

struct PatternNode {
    Span span;
    PatternData data;
};

// ----- Declarations -----

// import_decl without an alias or a list: the whole module.
struct ImportPlain {};

// "as" IDENT
struct ImportAlias {
    Span name;
};

// IDENT [ "as" IDENT ]
struct ImportItem {
    Span name;
    std::optional<Span> alias;
};

// "." "{" import_item { "," import_item } [ "," ] "}": at least one item, a trailing comma not
// kept.
struct ImportList {
    std::vector<ImportItem> items;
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
    Span name;
    TypeId type;
};

// A skipped region of source: its span is the region, from its first token to the end of its last.
struct ErrorDecl {};

using DeclData = std::variant<ImportDecl, TypeAlias, ErrorDecl>;

struct DeclNode {
    Span span;
    DeclData data;
};

// One owning tree of one file revision.
class SyntaxTree {
public:
    explicit SyntaxTree(FileId file) noexcept : file_{file} {}

    // The revision of the file that this tree was parsed from.
    [[nodiscard]] FileId file() const noexcept { return file_; }

    // The top-level declarations, in source order. After the first syntax error the last one is an
    // error declaration.
    [[nodiscard]] std::span<const DeclId> items() const noexcept { return items_; }

    // True when id names a node of this tree. The accessors below require it: a hardened build
    // traps on an ID that is not in range.
    [[nodiscard]] bool contains(DeclId id) const noexcept { return id.index < decls_.size(); }

    [[nodiscard]] bool contains(StmtId id) const noexcept { return id.index < stmts_.size(); }

    [[nodiscard]] bool contains(ExprId id) const noexcept { return id.index < exprs_.size(); }

    [[nodiscard]] bool contains(TypeId id) const noexcept { return id.index < types_.size(); }

    [[nodiscard]] bool contains(PatternId id) const noexcept { return id.index < patterns_.size(); }

    [[nodiscard]] const DeclNode& decl(DeclId id) const { return decls_[id.index]; }

    [[nodiscard]] const StmtNode& stmt(StmtId id) const { return stmts_[id.index]; }

    [[nodiscard]] const ExprNode& expr(ExprId id) const { return exprs_[id.index]; }

    [[nodiscard]] const TypeNode& type(TypeId id) const { return types_[id.index]; }

    [[nodiscard]] const PatternNode& pattern(PatternId id) const { return patterns_[id.index]; }

    // The number of nodes of each category: the IDs of a category are 0 up to its count.
    [[nodiscard]] std::uint32_t decl_count() const noexcept { return count_of(decls_); }

    [[nodiscard]] std::uint32_t stmt_count() const noexcept { return count_of(stmts_); }

    [[nodiscard]] std::uint32_t expr_count() const noexcept { return count_of(exprs_); }

    [[nodiscard]] std::uint32_t type_count() const noexcept { return count_of(types_); }

    [[nodiscard]] std::uint32_t pattern_count() const noexcept { return count_of(patterns_); }

    // The number of nodes in all five arenas.
    [[nodiscard]] std::uint64_t node_count() const noexcept {
        return std::uint64_t{decl_count()} + stmt_count() + expr_count() + type_count() +
               pattern_count();
    }

    // The size of each arena at one moment.
    struct Mark {
        std::uint32_t decls{};
        std::uint32_t stmts{};
        std::uint32_t exprs{};
        std::uint32_t types{};
        std::uint32_t patterns{};
    };

    [[nodiscard]] Mark mark() const noexcept {
        return Mark{.decls = decl_count(),
                    .stmts = stmt_count(),
                    .exprs = expr_count(),
                    .types = type_count(),
                    .patterns = pattern_count()};
    }

    // Removes every node added after the mark, which should come from this tree with no rollback to
    // an earlier mark since. Their IDs are made again by later adds, so no ID of a removed node may
    // be kept. items() is not changed: the caller has not added an item for the removed region.
    // A mark that names more nodes than an arena holds (a stale mark, or one from another tree)
    // removes nothing from that arena: each field is clamped to the arena's size. Returns how many
    // nodes were removed.
    std::uint64_t rollback(const Mark& to) {
        const std::uint64_t before = node_count();
        truncate(decls_, to.decls);
        truncate(stmts_, to.stmts);
        truncate(exprs_, to.exprs);
        truncate(types_, to.types);
        truncate(patterns_, to.patterns);
        return before - node_count();
    }

    // Adds a node and returns its ID. The parser's functions. A tree holds fewer than 2^32 nodes
    // of a category: every node covers a token, and a file under 4 GiB has fewer tokens.
    [[nodiscard]] DeclId add(DeclNode node) { return append<DeclId>(decls_, std::move(node)); }

    // A statement and a pattern node are trivially copyable until steps 6 and 7 give them real
    // alternatives, so there is nothing to move yet. When they have some, clang-tidy asks for
    // std::move here.
    [[nodiscard]] StmtId add(StmtNode node) { return append<StmtId>(stmts_, node); }

    [[nodiscard]] ExprId add(ExprNode node) { return append<ExprId>(exprs_, std::move(node)); }

    [[nodiscard]] TypeId add(TypeNode node) { return append<TypeId>(types_, std::move(node)); }

    [[nodiscard]] PatternId add(PatternNode node) { return append<PatternId>(patterns_, node); }

    // Adds id to the top-level declarations, after the ones before it.
    void add_item(DeclId id) { items_.push_back(id); }

private:
    template <typename Node>
    [[nodiscard]] static std::uint32_t count_of(const std::vector<Node>& nodes) noexcept {
        return static_cast<std::uint32_t>(nodes.size());
    }

    template <typename Node> static void truncate(std::vector<Node>& nodes, std::uint32_t size) {
        const std::size_t keep = std::min<std::size_t>(size, nodes.size());
        nodes.erase(std::next(nodes.begin(), static_cast<std::ptrdiff_t>(keep)), nodes.end());
    }

    template <typename Id, typename Node>
    [[nodiscard]] static Id append(std::vector<Node>& nodes, Node node) {
        const Id id{.index = count_of(nodes)};
        nodes.push_back(std::move(node));
        return id;
    }

    FileId file_;
    std::vector<DeclId> items_;
    std::vector<DeclNode> decls_;
    std::vector<StmtNode> stmts_;
    std::vector<ExprNode> exprs_;
    std::vector<TypeNode> types_;
    std::vector<PatternNode> patterns_;
};

}  // namespace nex
