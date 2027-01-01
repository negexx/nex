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

#include "frontend/detail/syntax_declarations.hpp"  // IWYU pragma: export
#include "frontend/detail/syntax_ids.hpp"           // IWYU pragma: export
#include "frontend/detail/syntax_nodes.hpp"         // IWYU pragma: export
#include "frontend/list_view.hpp"
#include "frontend/tree_storage.hpp"
#include "support/source_map.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>

namespace nex {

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
                   ListPool<SigListKind>, ListPool<EnumMethodKind>>;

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

// The word that a drop block begins with.
[[nodiscard]] inline Span drop_word(const SyntaxTree& tree, MemberId block) noexcept {
    Span word = tree.span(tree.member(block).span);
    word.end = word.begin + static_cast<std::uint32_t>(std::string_view{"drop"}.size());
    return word;
}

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
static_assert(!std::is_convertible_v<EnumMethodListId, StructMemberListId>);
static_assert(!std::is_convertible_v<EnumMethodListId, ImplMethodListId>);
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
