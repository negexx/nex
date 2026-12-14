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

#include "support/source_map.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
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

// A handle to a list of one tree, read with SyntaxTree::list. One type for each kind of list, so
// that one cannot stand for another. A handle is where the list starts in the pool of its kind of
// element and how many elements it has. The empty list has no storage: it is the default handle.
// Like an ID, a handle means something only with its tree.
// A list of path segments: spans of identifier tokens.
struct SegmentListId {
    std::uint32_t first{};
    std::uint32_t count{};

    friend bool operator==(const SegmentListId&, const SegmentListId&) = default;
    friend std::strong_ordering operator<=>(const SegmentListId&, const SegmentListId&) = default;
};

// A list of types: the arguments of a named type.
struct TypeListId {
    std::uint32_t first{};
    std::uint32_t count{};

    friend bool operator==(const TypeListId&, const TypeListId&) = default;
    friend std::strong_ordering operator<=>(const TypeListId&, const TypeListId&) = default;
};

// A list of import items: the names of an import list.
struct ImportItemListId {
    std::uint32_t first{};
    std::uint32_t count{};

    friend bool operator==(const ImportItemListId&, const ImportItemListId&) = default;
    friend std::strong_ordering operator<=>(const ImportItemListId&,
                                            const ImportItemListId&) = default;
};

// Builds the value of one stored element, with the tree's file: the function object of the views
// that SyntaxTree::list gives for the lists that the tree stores in a compact local form.
template <typename Codec> class Decode {
public:
    explicit Decode(FileId file) noexcept : file_{file} {}

    [[nodiscard]] auto operator()(const Codec::Local& local) const noexcept {
        return Codec::decode(local, file_);
    }

private:
    FileId file_;
};

// A read-only view of a list that the tree stores in a compact local form and rebuilds as an
// element is read: a random-access, sized range of Codec::Value elements, which it gives by value
// and so cannot be written through. The codec turns a stored Codec::Local into a Codec::Value with
// the tree's file. Like a std::span, the view looks at the tree's storage, so an add to the tree
// or a rollback may invalidate it. Unlike a std::span, an iterator of it looks at the view object
// as well (that is how std::views::transform is made), so keep the view in a variable while one of
// its iterators is used: a range-for over the result of list(), or passing the result to an
// algorithm, is fine, and an iterator taken from a temporary view is not.
template <typename Codec>
using LocalList =
    std::ranges::transform_view<std::span<const typename Codec::Local>, Decode<Codec>>;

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

// The list of path segments, as list() gives it.
using SegmentList = LocalList<SpanCodec>;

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

// The list of import items, as list() gives it.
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
    [[nodiscard]] bool contains(SegmentListId id) const noexcept {
        return within(id, segment_pool_.size());
    }

    [[nodiscard]] bool contains(TypeListId id) const noexcept {
        return within(id, type_pool_.size());
    }

    [[nodiscard]] bool contains(ImportItemListId id) const noexcept {
        return within(id, import_pool_.size());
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
    [[nodiscard]] SegmentList list(SegmentListId id) const {
        return SegmentList{std::span<const LocalSpan>{segment_pool_}.subspan(id.first, id.count),
                           Decode<SpanCodec>{file_}};
    }

    [[nodiscard]] std::span<const TypeId> list(TypeListId id) const {
        return std::span<const TypeId>{type_pool_}.subspan(id.first, id.count);
    }

    [[nodiscard]] ImportItemList list(ImportItemListId id) const {
        return ImportItemList{
            std::span<const LocalImportItem>{import_pool_}.subspan(id.first, id.count),
            Decode<ImportItemCodec>{file_}};
    }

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
                    .segments = count_of(segment_pool_),
                    .type_args = count_of(type_pool_),
                    .import_items = count_of(import_pool_)};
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
        truncate(decls_, to.decls);
        truncate(stmts_, to.stmts);
        truncate(exprs_, to.exprs);
        truncate(types_, to.types);
        truncate(patterns_, to.patterns);
        truncate(segment_pool_, to.segments);
        truncate(type_pool_, to.type_args);
        truncate(import_pool_, to.import_items);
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
        return append_list<SegmentListId, SpanCodec>(segment_pool_, elements);
    }

    [[nodiscard]] TypeListId add_list(std::span<const TypeId> elements) {
        return append_list<TypeListId, IdentityCodec>(type_pool_, elements);
    }

    [[nodiscard]] ImportItemListId add_list(std::span<const ImportItem> elements) {
        return append_list<ImportItemListId, ImportItemCodec>(import_pool_, elements);
    }

    // Adds id to the top-level declarations, after the ones before it.
    void add_item(DeclId id) {
        make_room(items_, 1);
        items_.push_back(id);
    }

private:
    template <typename Node>
    [[nodiscard]] static std::uint32_t count_of(const std::vector<Node>& nodes) noexcept {
        return static_cast<std::uint32_t>(nodes.size());
    }

    template <typename Node> static void truncate(std::vector<Node>& nodes, std::uint32_t size) {
        const std::size_t keep = std::min<std::size_t>(size, nodes.size());
        nodes.erase(std::next(nodes.begin(), static_cast<std::ptrdiff_t>(keep)), nodes.end());
    }

    // Makes room in a vector for that many more elements, doubling a full vector. The growth of
    // std::vector differs between standard libraries (1.5 in MSVC's, 2 in libstdc++), and the
    // growth of every arena and pool of a tree is what its allocations are. Doubling gives every
    // build the same number: 1 + log2(n) for a vector that ends with n elements.
    template <typename Element>
    static void make_room(std::vector<Element>& elements, std::size_t extra) {
        const std::size_t needed = elements.size() + extra;
        if (needed > elements.capacity()) {
            elements.reserve(std::max(needed, 2 * elements.capacity()));
        }
    }

    template <typename Id, typename Node>
    [[nodiscard]] static Id append(std::vector<Node>& nodes, Node node) {
        const Id id{.index = count_of(nodes)};
        make_room(nodes, 1);
        nodes.push_back(node);
        return id;
    }

    // Stores IDs as they are.
    struct IdentityCodec {
        using Local = TypeId;
        using Value = TypeId;

        [[nodiscard]] static constexpr Local encode(const Value& id) noexcept { return id; }
    };

    template <typename Handle>
    [[nodiscard]] static bool within(const Handle& handle, std::size_t pool_size) noexcept {
        return std::uint64_t{handle.first} + handle.count <= pool_size;
    }

    template <typename Handle, typename Codec>
    [[nodiscard]] static Handle append_list(std::vector<typename Codec::Local>& pool,
                                            std::span<const typename Codec::Value> elements) {
        if (elements.empty()) {
            return Handle{};
        }
        const Handle handle{.first = count_of(pool),
                            .count = static_cast<std::uint32_t>(elements.size())};
        make_room(pool, elements.size());
        for (const typename Codec::Value& element : elements) {
            pool.push_back(Codec::encode(element));
        }
        return handle;
    }

    FileId file_;
    std::vector<DeclId> items_;
    std::vector<DeclNode> decls_;
    std::vector<StmtNode> stmts_;
    std::vector<ExprNode> exprs_;
    std::vector<TypeNode> types_;
    std::vector<PatternNode> patterns_;
    std::vector<LocalSpan> segment_pool_;
    std::vector<TypeId> type_pool_;
    std::vector<LocalImportItem> import_pool_;
};

static_assert(std::ranges::random_access_range<SegmentList>);
static_assert(std::ranges::sized_range<SegmentList>);
static_assert(std::ranges::view<SegmentList>);
static_assert(std::ranges::random_access_range<ImportItemList>);
static_assert(std::ranges::sized_range<ImportItemList>);
static_assert(std::ranges::view<ImportItemList>);
static_assert(std::is_trivially_copyable_v<LocalSpan>);
static_assert(std::is_trivially_copyable_v<LocalImportItem>);

// The nodes stay flat: copying or destroying an arena runs no code per node.
static_assert(std::is_trivially_copyable_v<DeclNode>);
static_assert(std::is_trivially_copyable_v<StmtNode>);
static_assert(std::is_trivially_copyable_v<ExprNode>);
static_assert(std::is_trivially_copyable_v<TypeNode>);
static_assert(std::is_trivially_copyable_v<PatternNode>);

}  // namespace nex
