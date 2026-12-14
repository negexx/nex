// The syntax tree: five arenas of nodes (declarations, statements, expressions, types, patterns),
// and the typed IDs between them.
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
// The tree knows its file, so a list of spans does not store it. Its pool holds the offsets of each
// span (8 bytes for a segment, where a Span has 16), and list() gives a read-only view that builds
// the Span, with the tree's file, when an element is read. Every span that is added to such a list
// must name the tree's file. A list of IDs is stored as it is, and list() returns a std::span.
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

#include "frontend/list_view.hpp"
#include "frontend/tree_storage.hpp"
#include "support/source_map.hpp"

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

// A span without its file, which is the tree's: the two offsets.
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

// The list of path segments, as list() gives it, and its handle: a list of path segments is a
// list of spans of identifier tokens.
using SegmentList = LocalList<SpanCodec>;
using SegmentListId = ListId<SpanCodec>;

// The list of the arguments of a named type: the types, which are IDs.
using TypeIdCodec = IdCodec<TypeId>;
using TypeListId = ListId<TypeIdCodec>;

// IDENT { "." IDENT }: at least one segment, each the span of an identifier token.
struct Path {
    SegmentListId segments;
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

// The list of import items, as list() gives it, and its handle.
using ImportItemList = LocalList<ImportItemCodec>;
using ImportItemListId = ListId<ImportItemCodec>;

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

    // True when the list lies inside the storage of this tree.
    template <typename Codec> [[nodiscard]] bool contains(ListId<Codec> id) const noexcept {
        return pool<Codec>().contains(id);
    }

    [[nodiscard]] const DeclNode& decl(DeclId id) const { return decls_[id.index]; }

    [[nodiscard]] const StmtNode& stmt(StmtId id) const { return stmts_[id.index]; }

    [[nodiscard]] const ExprNode& expr(ExprId id) const { return exprs_[id.index]; }

    [[nodiscard]] const TypeNode& type(TypeId id) const { return types_[id.index]; }

    [[nodiscard]] const PatternNode& pattern(PatternId id) const { return patterns_[id.index]; }

    // The elements of a list, in source order. The handle must be one of this tree (contains).
    // The view is valid until the tree is changed: an add or a rollback may move or remove the
    // storage that it looks at. Segments and import items are rebuilt, with this tree's file, as
    // they are read.
    template <typename Codec> [[nodiscard]] auto list(ListId<Codec> id) const {
        return pool<Codec>().view(id, file_);
    }

    // The number of nodes of each category: the IDs of a category are 0 up to its count.
    [[nodiscard]] std::uint32_t decl_count() const noexcept {
        return tree_storage::count_of(decls_);
    }

    [[nodiscard]] std::uint32_t stmt_count() const noexcept {
        return tree_storage::count_of(stmts_);
    }

    [[nodiscard]] std::uint32_t expr_count() const noexcept {
        return tree_storage::count_of(exprs_);
    }

    [[nodiscard]] std::uint32_t type_count() const noexcept {
        return tree_storage::count_of(types_);
    }

    [[nodiscard]] std::uint32_t pattern_count() const noexcept {
        return tree_storage::count_of(patterns_);
    }

    // The number of nodes in all five arenas.
    [[nodiscard]] std::uint64_t node_count() const noexcept {
        return std::uint64_t{decl_count()} + stmt_count() + expr_count() + type_count() +
               pattern_count();
    }

    // The size of each arena and of the pool of each kind of list element at one moment. The pool
    // fields count elements of lists, and not nodes: node_count and rollback's result count nodes
    // only.
    struct Mark {
        std::uint32_t decls{};
        std::uint32_t stmts{};
        std::uint32_t exprs{};
        std::uint32_t types{};
        std::uint32_t patterns{};
        std::uint32_t segments{};
        std::uint32_t type_args{};
        std::uint32_t import_items{};

        friend bool operator==(const Mark&, const Mark&) = default;
    };

    [[nodiscard]] Mark mark() const noexcept {
        return Mark{.decls = decl_count(),
                    .stmts = stmt_count(),
                    .exprs = expr_count(),
                    .types = type_count(),
                    .patterns = pattern_count(),
                    .segments = pool<SpanCodec>().size(),
                    .type_args = pool<TypeIdCodec>().size(),
                    .import_items = pool<ImportItemCodec>().size()};
    }

    // Removes every node and every list element added after the mark, which should come from this
    // tree with no rollback to an earlier mark since. Their IDs and handles are made again by later
    // adds, so none of a removed node or list may be kept. items() is not changed: the caller has
    // not added an item for the removed region. A mark that names more nodes or list elements than
    // an arena or a pool holds (a stale mark, or one from another tree) removes nothing from that
    // one: each field is clamped to its size. Returns how many nodes were removed, not counting
    // lists.
    std::uint64_t rollback(const Mark& to) {
        const std::uint64_t before = node_count();
        tree_storage::truncate(decls_, to.decls);
        tree_storage::truncate(stmts_, to.stmts);
        tree_storage::truncate(exprs_, to.exprs);
        tree_storage::truncate(types_, to.types);
        tree_storage::truncate(patterns_, to.patterns);
        pool<SpanCodec>().truncate(to.segments);
        pool<TypeIdCodec>().truncate(to.type_args);
        pool<ImportItemCodec>().truncate(to.import_items);
        return before - node_count();
    }

    // Adds a node and returns its ID. The parser's functions. A tree holds fewer than 2^32 nodes
    // of a category: every node covers a token, and a file under 4 GiB has fewer tokens. Every
    // node is trivially copyable (it holds spans, IDs and handles, never a container), so there is
    // nothing to move.
    [[nodiscard]] DeclId add(DeclNode node) { return append<DeclId>(decls_, node); }

    [[nodiscard]] StmtId add(StmtNode node) { return append<StmtId>(stmts_, node); }

    [[nodiscard]] ExprId add(ExprNode node) { return append<ExprId>(exprs_, node); }

    [[nodiscard]] TypeId add(TypeNode node) { return append<TypeId>(types_, node); }

    [[nodiscard]] PatternId add(PatternNode node) { return append<PatternId>(patterns_, node); }

    // Adds a list, a copy of the elements, to the end of the pool of its kind and returns its
    // handle. Create the elements' own nodes first, as for any node: a list is added after
    // everything that it names. Every span must name this tree's file. The empty list takes no
    // storage and is the default handle. The parser's functions.
    [[nodiscard]] SegmentListId add_list(std::span<const Span> elements) {
        return pool<SpanCodec>().append(elements);
    }

    [[nodiscard]] TypeListId add_list(std::span<const TypeId> elements) {
        return pool<TypeIdCodec>().append(elements);
    }

    [[nodiscard]] ImportItemListId add_list(std::span<const ImportItem> elements) {
        return pool<ImportItemCodec>().append(elements);
    }

    // Adds id to the top-level declarations, after the ones before it.
    void add_item(DeclId id) {
        tree_storage::make_room(items_, 1);
        items_.push_back(id);
    }

private:
    template <typename Id, typename Node>
    [[nodiscard]] static Id append(std::vector<Node>& nodes, Node node) {
        const Id id{.index = tree_storage::count_of(nodes)};
        tree_storage::make_room(nodes, 1);
        nodes.push_back(node);
        return id;
    }

    // The pool of the lists of one kind, found by its codec.
    template <typename Codec> [[nodiscard]] ListPool<Codec>& pool() noexcept {
        return std::get<ListPool<Codec>>(pools_);
    }

    template <typename Codec> [[nodiscard]] const ListPool<Codec>& pool() const noexcept {
        return std::get<ListPool<Codec>>(pools_);
    }

    FileId file_;
    std::vector<DeclId> items_;
    std::vector<DeclNode> decls_;
    std::vector<StmtNode> stmts_;
    std::vector<ExprNode> exprs_;
    std::vector<TypeNode> types_;
    std::vector<PatternNode> patterns_;
    // One pool for each kind of list, each with its own codec. A new kind of list is a codec, an
    // alias of ListId<Codec>, an entry here, a field of Mark with its two lines in mark() and
    // rollback(), and an add_list overload for its element type.
    std::tuple<ListPool<SpanCodec>, ListPool<TypeIdCodec>, ListPool<ImportItemCodec>> pools_;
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
static_assert(!std::is_constructible_v<TypeListId, SegmentListId>);
static_assert(std::is_trivially_copyable_v<SegmentListId> && sizeof(SegmentListId) == 8);
static_assert(SegmentListId{} == SegmentListId{.first = 0, .count = 0});
static_assert(std::is_trivially_copyable_v<LocalSpan>);
static_assert(std::is_trivially_copyable_v<LocalImportItem>);

// The nodes stay flat: copying or destroying an arena runs no code per node.
static_assert(std::is_trivially_copyable_v<DeclNode>);
static_assert(std::is_trivially_copyable_v<StmtNode>);
static_assert(std::is_trivially_copyable_v<ExprNode>);
static_assert(std::is_trivially_copyable_v<TypeNode>);
static_assert(std::is_trivially_copyable_v<PatternNode>);

}  // namespace nex
