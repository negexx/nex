// The validators and the digests of a syntax tree (slice 3, step 4b). See syntax_check.hpp for the
// rules. The walks use an explicit stack: no function calls itself, so a 255-level nesting and a
// 10,000-item file are the same work per node.
#include "syntax_check.hpp"

#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex_test {

namespace {

using nex::DeclId;
using nex::ExprId;
using nex::PatternId;
using nex::StmtId;
using nex::SyntaxTree;
using nex::TypeId;

// A node of one of the five arenas, as the walks keep it.
using Work = std::variant<DeclId, TypeId, ExprId, StmtId, PatternId>;

constexpr std::string_view kInvalidUtf8 = "invalid UTF-8 byte sequence";
constexpr unsigned char kAsciiLimit = 0x80U;

// ----- The kind of each node, for messages -----

[[nodiscard]] constexpr std::string_view kind_of(const nex::ImportDecl&) noexcept {
    return "ImportDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::TypeAlias&) noexcept {
    return "TypeAlias";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorDecl&) noexcept {
    return "ErrorDecl";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::NamedType&) noexcept {
    return "NamedType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ArrayType&) noexcept {
    return "ArrayType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorType&) noexcept {
    return "ErrorType";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::Literal&) noexcept { return "Literal"; }

[[nodiscard]] constexpr std::string_view kind_of(const nex::PathExpr&) noexcept {
    return "PathExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorExpr&) noexcept {
    return "ErrorExpr";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorStmt&) noexcept {
    return "ErrorStmt";
}

[[nodiscard]] constexpr std::string_view kind_of(const nex::ErrorPattern&) noexcept {
    return "ErrorPattern";
}

template <typename Node> [[nodiscard]] std::string_view kind_of_node(const Node& node) {
    return std::visit([](const auto& data) { return kind_of(data); }, node.data);
}

// The word for each arena in the messages about a count.
[[nodiscard]] constexpr std::string_view noun_of(DeclId) noexcept { return "declaration"; }

[[nodiscard]] constexpr std::string_view noun_of(TypeId) noexcept { return "type"; }

[[nodiscard]] constexpr std::string_view noun_of(ExprId) noexcept { return "expression"; }

[[nodiscard]] constexpr std::string_view noun_of(StmtId) noexcept { return "statement"; }

[[nodiscard]] constexpr std::string_view noun_of(PatternId) noexcept { return "pattern"; }

// What a message is about: a node (its kind and its index in its arena) or a list element (only a
// label, since a list element is no node).
struct Subject {
    std::string_view kind;
    std::optional<std::uint32_t> index;
};

// "Kind #index", or the kind alone for a list element.
[[nodiscard]] std::string name_of(const Subject& subject) {
    if (subject.index) {
        return std::format("{} #{}", subject.kind, *subject.index);
    }
    return std::string{subject.kind};
}

// "Kind #index at offset N: problem", the form of every message about a node.
[[nodiscard]] std::string describe_at(const Subject& subject, std::uint64_t offset,
                                      std::string_view problem) {
    return std::format("{} at offset {}: {}", name_of(subject), offset, problem);
}

// A node's kind and span, read from the tree.
struct NodeInfo {
    Subject subject;
    nex::Span span;
};

// ----- Token boundaries -----

// The offsets that a span may use: every begin and end of a token, and the offset one byte into
// each >= (where the parser's split leaves an =).
struct Offsets {
    std::vector<std::uint32_t> boundaries;
    std::vector<std::uint32_t> splits;
};

void sort_unique(std::vector<std::uint32_t>& values) {
    std::ranges::sort(values);
    const auto duplicates = std::ranges::unique(values);
    values.erase(duplicates.begin(), values.end());
}

[[nodiscard]] Offsets offsets_of(std::span<const nex::Token> tokens) {
    Offsets offsets;
    for (const nex::Token& token : tokens) {
        offsets.boundaries.push_back(token.begin);
        offsets.boundaries.push_back(token.end);
        if (token.kind == nex::TokenKind::greater_equal) {
            offsets.splits.push_back(token.begin + 1U);
        }
    }
    sort_unique(offsets.boundaries);
    sort_unique(offsets.splits);
    return offsets;
}

[[nodiscard]] bool is_boundary(const Offsets& offsets, std::uint32_t offset) {
    return std::ranges::binary_search(offsets.boundaries, offset);
}

[[nodiscard]] bool is_split(const Offsets& offsets, std::uint32_t offset) {
    return std::ranges::binary_search(offsets.splits, offset);
}

// True when an offset lies strictly inside a malformed token. The lexer points a diagnostic at a
// backslash or a lead byte inside one.
[[nodiscard]] bool inside_error_token(std::span<const nex::Token> tokens, std::uint32_t offset) {
    const auto after =
        std::ranges::upper_bound(tokens, offset, std::ranges::less{}, &nex::Token::begin);
    if (after == tokens.begin()) {
        return false;
    }
    const nex::Token& token = *std::prev(after);
    return token.kind == nex::TokenKind::error && token.begin < offset && offset < token.end;
}

// ----- The validator -----

// The nodes of one arena that the walk has reached: one flag for each, and their number.
struct Reach {
    std::vector<bool> seen;
    std::size_t reached = 0;
};

// The children of one node, or the items of the file, in source order. A bounded group is a node:
// each child must lie inside its span. Every group requires siblings in order and disjoint.
struct Group {
    Subject owner;
    nex::Span span;
    bool bounded = false;
    std::optional<std::uint32_t> furthest_end;
};

// An end that is one byte into a >=: it is valid only where a type with type arguments ends too,
// which is known once the walk has seen every node.
struct Deferred {
    Subject subject;
    std::uint32_t offset = 0;
};

// The number of list elements of a kind in the tree: the size of its pool at the moment.
template <typename Kind> [[nodiscard]] std::vector<bool> unclaimed(const SyntaxTree& tree) {
    const std::size_t size = tree.mark().lists.at(SyntaxTree::pool_index<Kind>());
    return std::vector<bool>(size, false);
}

class SyntaxChecker {
public:
    SyntaxChecker(const SyntaxTree& tree, std::string_view text, std::span<const nex::Token> tokens)
        : tree_{tree}, text_size_{text.size()}, offsets_{offsets_of(tokens)},
          decls_{.seen = std::vector<bool>(tree.decl_count(), false)},
          stmts_{.seen = std::vector<bool>(tree.stmt_count(), false)},
          exprs_{.seen = std::vector<bool>(tree.expr_count(), false)},
          types_{.seen = std::vector<bool>(tree.type_count(), false)},
          patterns_{.seen = std::vector<bool>(tree.pattern_count(), false)},
          segments_used_{unclaimed<nex::SegmentKind>(tree)},
          type_args_used_{unclaimed<nex::TypeArgKind>(tree)},
          import_items_used_{unclaimed<nex::ImportItemKind>(tree)} {}

    [[nodiscard]] std::vector<std::string> run() {
        check_items();
        walk();
        check_deferred_ends();
        check_arenas();
        check_pools();
        return std::move(messages_);
    }

private:
    // ----- The walk over the reached nodes -----

    void check_items() {
        Group items{.owner = Subject{.kind = "file", .index = std::nullopt},
                    .span = nex::Span{},
                    .bounded = false,
                    .furthest_end = std::nullopt};
        for (const auto [position, item] : std::views::enumerate(tree_.items())) {
            if (!tree_.contains(item)) {
                messages_.push_back(std::format("item {} names no declaration node", position));
                continue;
            }
            node_child(items, item);
        }
    }

    void walk() {
        while (!stack_.empty()) {
            const Work work = stack_.back();
            stack_.pop_back();
            std::visit([this](const auto id) { this->examine(id); }, work);
        }
    }

    void examine(DeclId id) { examine_node(info(id), tree_.decl(id).data); }

    void examine(TypeId id) { examine_node(info(id), tree_.type(id).data); }

    void examine(ExprId id) { examine_node(info(id), tree_.expr(id).data); }

    void examine(StmtId id) { examine_node(info(id), tree_.stmt(id).data); }

    void examine(PatternId id) { examine_node(info(id), tree_.pattern(id).data); }

    // Checks the span of a reached node, then its children. Each child is a node (pushed to be
    // examined in turn) or a span (checked here).
    template <typename Data> void examine_node(const NodeInfo& node, const Data& data) {
        check_span(node.subject, node.span, node.subject.kind.starts_with("Error"));
        Group group{.owner = node.subject,
                    .span = node.span,
                    .bounded = true,
                    .furthest_end = std::nullopt};
        std::visit([this, &group](const auto& alternative) { this->children(alternative, group); },
                   data);
    }

    // ----- The children of each kind of node, in source order -----

    void children(const nex::ImportDecl& import, Group& group) {
        segments(import.path, group);
        std::visit([this, &group](const auto& tail) { tail_children(tail, group); }, import.tail);
    }

    void tail_children(const nex::ImportPlain&, Group&) {}

    void tail_children(const nex::ImportAlias& alias, Group& group) {
        span_child(group, Subject{.kind = "alias", .index = std::nullopt}, alias.name);
    }

    void tail_children(const nex::ImportList& list, Group& group) {
        if (!claim(import_items_used_, list.items, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::ImportItem item : tree_.list(list.items)) {
            span_child(group, Subject{.kind = "import item", .index = std::nullopt}, item.name);
            if (item.alias) {
                span_child(group, Subject{.kind = "import item alias", .index = std::nullopt},
                           *item.alias);
            }
        }
    }

    void children(const nex::TypeAlias& alias, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, alias.name);
        node_child(group, alias.type);
    }

    void children([[maybe_unused]] const nex::ErrorDecl& error, [[maybe_unused]] Group& group) {}

    void children(const nex::NamedType& named, Group& group) {
        segments(named.path, group);
        if (!claim(type_args_used_, named.type_args, group.owner, group.span.begin)) {
            return;
        }
        if (named.type_args.count > 0) {
            typed_ends_.push_back(group.span.end);
        }
        for (const TypeId argument : tree_.list(named.type_args)) {
            node_child(group, argument);
        }
    }

    void children(const nex::ArrayType& array, Group& group) {
        node_child(group, array.element);
        node_child(group, array.length);
    }

    void children([[maybe_unused]] const nex::ErrorType& error, [[maybe_unused]] Group& group) {}

    void children([[maybe_unused]] const nex::Literal& literal, [[maybe_unused]] Group& group) {}

    void children(const nex::PathExpr& path, Group& group) { segments(path.path, group); }

    void children([[maybe_unused]] const nex::ErrorExpr& error, [[maybe_unused]] Group& group) {}

    void children([[maybe_unused]] const nex::ErrorStmt& error, [[maybe_unused]] Group& group) {}

    void children([[maybe_unused]] const nex::ErrorPattern& error, [[maybe_unused]] Group& group) {}

    // The segments of a path: each a span of an identifier, in order.
    void segments(const nex::Path& path, Group& group) {
        if (!claim(segments_used_, path.segments, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::Span segment : tree_.list(path.segments)) {
            span_child(group, Subject{.kind = "path segment", .index = std::nullopt}, segment);
        }
    }

    // ----- Children -----

    // A child that is a span (a name, a segment): its span is checked, and it is placed.
    void span_child(Group& group, const Subject& subject, nex::Span span) {
        check_span(subject, span, false);
        place(group, subject, span);
    }

    // A child that is a node: it must exist, and it is placed, and then it is reached once.
    template <typename Id> void node_child(Group& group, Id id) {
        if (!tree_.contains(id)) {
            report(group.owner, group.span.begin,
                   std::format("names no {} node #{}", noun_of(id), id.index));
            return;
        }
        const NodeInfo child = info(id);
        place(group, child.subject, child.span);
        enqueue(id);
    }

    // The containment and the order of a child within its group.
    void place(Group& group, const Subject& subject, nex::Span span) {
        if (group.bounded && (span.begin < group.span.begin || span.end > group.span.end)) {
            report(subject, span.begin,
                   std::format("lies outside its parent {}, which spans {}..{}",
                               name_of(group.owner), group.span.begin, group.span.end));
        }
        if (group.furthest_end && span.begin < *group.furthest_end) {
            report(
                subject, span.begin,
                std::format("starts before the previous sibling ends at {}", *group.furthest_end));
        }
        group.furthest_end = std::max(group.furthest_end.value_or(span.end), span.end);
    }

    // Marks a node as reached and queues it, or reports that it was reached before.
    template <typename Id> void enqueue(Id id) {
        Reach& arena = reach(id);
        if (arena.seen[id.index]) {
            const NodeInfo node = info(id);
            report(node.subject, node.span.begin, "is reachable twice");
            return;
        }
        arena.seen[id.index] = true;
        ++arena.reached;
        stack_.emplace_back(id);
    }

    // Claims the elements of a list for its owner. The list must lie in its pool, and no element
    // may be claimed twice. False when the handle lies beyond its pool.
    template <typename Kind>
    bool claim(std::vector<bool>& used, nex::ListId<Kind> handle, const Subject& owner,
               std::uint32_t offset) {
        if (!tree_.contains(handle)) {
            report(owner, offset, "names a list beyond the storage of its kind");
            return false;
        }
        for (std::uint32_t at = handle.first; at < handle.first + handle.count; ++at) {
            if (used[at]) {
                report(owner, offset, "shares a list element with another node");
            }
            used[at] = true;
        }
        return true;
    }

    // ----- Spans -----

    // The checks of one span: its file, its order, its ends in the text and on token boundaries.
    // An error node covers at least one byte, its skipped range.
    void check_span(const Subject& subject, nex::Span span, bool error_node) {
        if (span.file != tree_.file()) {
            report(subject, span.begin, "its file is another file");
        }
        if (span.begin > span.end) {
            report(subject, span.begin, "its begin is after its end");
        }
        check_begin(subject, span.begin, error_node);
        check_end(subject, span.end);
        if (error_node && span.begin == span.end) {
            report(subject, span.begin, "covers no bytes");
        }
    }

    void check_begin(const Subject& subject, std::uint32_t offset, bool error_node) {
        if (offset > text_size_) {
            report(subject, offset,
                   std::format("its begin is past the end of the file ({} bytes)", text_size_));
            return;
        }
        if (is_boundary(offsets_, offset)) {
            return;
        }
        if (is_split(offsets_, offset)) {
            if (!error_node) {
                report(subject, offset,
                       "its begin is one byte into a >=, and only an error node may begin there");
            }
            return;
        }
        report(subject, offset, "its begin is inside a token");
    }

    void check_end(const Subject& subject, std::uint32_t offset) {
        if (offset > text_size_) {
            report(subject, offset,
                   std::format("its end is past the end of the file ({} bytes)", text_size_));
            return;
        }
        if (is_boundary(offsets_, offset)) {
            return;
        }
        if (is_split(offsets_, offset)) {
            deferred_.push_back(Deferred{.subject = subject, .offset = offset});
            return;
        }
        report(subject, offset, "its end is inside a token");
    }

    // A split end is valid where a type with type arguments ends: the closing > of its list.
    void check_deferred_ends() {
        sort_unique(typed_ends_);
        for (const Deferred& deferred : deferred_) {
            if (!std::ranges::binary_search(typed_ends_, deferred.offset)) {
                report(deferred.subject, deferred.offset,
                       "its end is one byte into a >=, and no type with type arguments ends there");
            }
        }
    }

    // ----- The arenas and the pools -----

    // Every node of an arena is reached once, and the count of the arena is that number.
    template <typename Id> void check_arena(const Reach& arena) {
        for (std::size_t index = 0; index < arena.seen.size(); ++index) {
            if (!arena.seen[index]) {
                const NodeInfo node = info(Id{.index = static_cast<std::uint32_t>(index)});
                report(node.subject, node.span.begin, "is not reachable from items()");
            }
        }
        if (arena.reached != arena.seen.size()) {
            messages_.push_back(
                std::format("{} count mismatch: {} in the tree, {} reached from items()",
                            noun_of(Id{}), arena.seen.size(), arena.reached));
        }
    }

    void check_arenas() {
        check_arena<DeclId>(decls_);
        check_arena<TypeId>(types_);
        check_arena<ExprId>(exprs_);
        check_arena<StmtId>(stmts_);
        check_arena<PatternId>(patterns_);
    }

    // Every element of a pool is named by a node: the coverage of the reached handles is total.
    // The three pools are the ones the tree has (its Pools tuple), and a new pool needs a check.
    void check_pools() {
        static_assert(std::tuple_size_v<SyntaxTree::Pools> == 3,
                      "a pool of the tree has no coverage check in syntax_check.cpp");
        report_orphans<nex::SegmentKind>(segments_used_, "path segment");
        report_orphans<nex::TypeArgKind>(type_args_used_, "type argument");
        report_orphans<nex::ImportItemKind>(import_items_used_, "import item");
    }

    template <typename Kind>
    void report_orphans(const std::vector<bool>& used, std::string_view label) {
        for (std::size_t at = 0; at < used.size(); ++at) {
            if (used[at]) {
                continue;
            }
            const nex::ListId<Kind> handle{.first = static_cast<std::uint32_t>(at), .count = 1};
            const auto element = *tree_.list(handle).begin();
            report(Subject{.kind = label, .index = std::nullopt}, offset_of(element),
                   "is named by no node");
        }
    }

    // ----- Helpers -----

    [[nodiscard]] static std::uint32_t offset_of(const nex::Span& span) noexcept {
        return span.begin;
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::ImportItem& item) noexcept {
        return item.name.begin;
    }

    [[nodiscard]] std::uint32_t offset_of(TypeId id) const {
        return tree_.contains(id) ? tree_.type(id).span.begin : 0U;
    }

    [[nodiscard]] NodeInfo info(DeclId id) const { return info_of(tree_.decl(id), id.index); }

    [[nodiscard]] NodeInfo info(TypeId id) const { return info_of(tree_.type(id), id.index); }

    [[nodiscard]] NodeInfo info(ExprId id) const { return info_of(tree_.expr(id), id.index); }

    [[nodiscard]] NodeInfo info(StmtId id) const { return info_of(tree_.stmt(id), id.index); }

    [[nodiscard]] NodeInfo info(PatternId id) const { return info_of(tree_.pattern(id), id.index); }

    template <typename Node>
    [[nodiscard]] static NodeInfo info_of(const Node& node, std::uint32_t index) {
        return NodeInfo{.subject = Subject{.kind = kind_of_node(node), .index = index},
                        .span = node.span};
    }

    [[nodiscard]] Reach& reach(DeclId) noexcept { return decls_; }

    [[nodiscard]] Reach& reach(TypeId) noexcept { return types_; }

    [[nodiscard]] Reach& reach(ExprId) noexcept { return exprs_; }

    [[nodiscard]] Reach& reach(StmtId) noexcept { return stmts_; }

    [[nodiscard]] Reach& reach(PatternId) noexcept { return patterns_; }

    void report(const Subject& subject, std::uint64_t offset, std::string_view problem) {
        messages_.push_back(describe_at(subject, offset, problem));
    }

    const SyntaxTree& tree_;
    std::size_t text_size_;
    Offsets offsets_;
    Reach decls_;
    Reach stmts_;
    Reach exprs_;
    Reach types_;
    Reach patterns_;
    std::vector<bool> segments_used_;
    std::vector<bool> type_args_used_;
    std::vector<bool> import_items_used_;
    std::vector<Deferred> deferred_;
    std::vector<std::uint32_t> typed_ends_;
    std::vector<Work> stack_;
    std::vector<std::string> messages_;
};

// ----- The diagnostics -----

class DiagnosticChecker {
public:
    DiagnosticChecker(std::string_view text, std::span<const nex::Token> tokens)
        : text_{text}, tokens_{tokens}, offsets_{offsets_of(tokens)} {}

    void check_all(std::span<const nex::Diagnostic> diagnostics) {
        for (const nex::Diagnostic& diagnostic : diagnostics) {
            const std::string code = diagnostic.code.text();
            const bool utf8 = diagnostic.message == kInvalidUtf8;
            if (const auto* span = std::get_if<nex::Span>(&diagnostic.primary)) {
                check_span(code, *span, utf8);
            }
            for (const nex::RelatedLocation& related : diagnostic.related) {
                check_span(code, related.span, false);
            }
        }
    }

    [[nodiscard]] std::vector<std::string> take() { return std::move(messages_); }

private:
    void check_span(const std::string& code, nex::Span span, bool utf8) {
        if (span.begin > span.end) {
            report(code, span.begin, "begins after it ends");
        }
        if (span.end > text_.size()) {
            report(code, span.end,
                   std::format("ends past the end of the text ({} bytes)", text_.size()));
            return;
        }
        if (utf8) {
            check_utf8(code, span);
            return;
        }
        check_edge(code, span.begin, "begins");
        check_edge(code, span.end, "ends");
    }

    // The lexer's ill-formed UTF-8 diagnostic: one byte, which is not ASCII, wherever it lies.
    // The byte is read only for a span of one byte: that span lies in the text, since its end does.
    void check_utf8(const std::string& code, nex::Span span) {
        const bool one_byte = span.begin < span.end && span.end - span.begin == 1U;
        if (!one_byte || static_cast<unsigned char>(text_[span.begin]) < kAsciiLimit) {
            report(code, span.begin, "the invalid UTF-8 diagnostic must cover one non-ASCII byte");
        }
    }

    // An edge of a span: on a token boundary, one byte into a split >=, or inside a malformed
    // token.
    void check_edge(const std::string& code, std::uint32_t offset, std::string_view verb) {
        if (is_boundary(offsets_, offset) || is_split(offsets_, offset) ||
            inside_error_token(tokens_, offset)) {
            return;
        }
        report(code, offset, std::format("{} inside a token", verb));
    }

    void report(const std::string& code, std::uint64_t offset, std::string_view problem) {
        messages_.push_back(std::format("{} at offset {}: {}", code, offset, problem));
    }

    std::string_view text_;
    std::span<const nex::Token> tokens_;
    Offsets offsets_;
    std::vector<std::string> messages_;
};

// ----- The digest -----

// FNV-1a over 64-bit numbers (a byte at a time) and over text. It is the digest that the storage
// checkpoint recorded (alloc_count_test pins its values): the bytes must not change.
class Digest {
public:
    void number(std::uint64_t value) noexcept {
        for (unsigned shift = 0; shift < 64; shift += 8) {
            byte(static_cast<unsigned char>((value >> shift) & 0xFFU));
        }
    }

    void text(std::string_view value) noexcept {
        number(value.size());
        for (const char character : value) {
            byte(static_cast<unsigned char>(character));
        }
    }

    void span(nex::Span value) noexcept {
        number(value.begin);
        number(value.end);
    }

    [[nodiscard]] std::uint64_t value() const noexcept { return state_; }

private:
    static constexpr std::uint64_t kPrime = 1099511628211ULL;

    void byte(unsigned char value) noexcept {
        state_ ^= value;
        state_ *= kPrime;
    }

    std::uint64_t state_ = 14695981039346656037ULL;
};

// A path: how many segments, then each.
void digest_path(Digest& hash, const SyntaxTree& tree, const nex::Path& path) {
    const auto segments = tree.list(path.segments);
    hash.number(segments.size());
    for (const nex::Span segment : segments) {
        hash.span(segment);
    }
}

void digest_node(Digest& hash, const SyntaxTree& tree, DeclId id, std::vector<Work>& stack) {
    const nex::DeclNode& node = tree.decl(id);
    hash.text("decl");
    hash.number(id.index);
    hash.number(node.data.index());
    hash.span(node.span);
    if (const auto* import = std::get_if<nex::ImportDecl>(&node.data)) {
        hash.number(import->pub ? 1U : 0U);
        digest_path(hash, tree, import->path);
        hash.number(import->tail.index());
        if (const auto* alias = std::get_if<nex::ImportAlias>(&import->tail)) {
            hash.span(alias->name);
        } else if (const auto* list = std::get_if<nex::ImportList>(&import->tail)) {
            const auto items = tree.list(list->items);
            hash.number(items.size());
            for (const nex::ImportItem item : items) {
                hash.span(item.name);
                hash.number(item.alias.has_value() ? 1U : 0U);
                if (item.alias.has_value()) {
                    hash.span(*item.alias);
                }
            }
        }
    } else if (const auto* alias = std::get_if<nex::TypeAlias>(&node.data)) {
        hash.number(alias->pub ? 1U : 0U);
        hash.span(alias->name);
        stack.emplace_back(alias->type);
    }
}

void digest_node(Digest& hash, const SyntaxTree& tree, TypeId id, std::vector<Work>& stack) {
    const nex::TypeNode& node = tree.type(id);
    hash.text("type");
    hash.number(id.index);
    hash.number(node.data.index());
    hash.span(node.span);
    if (const auto* named = std::get_if<nex::NamedType>(&node.data)) {
        digest_path(hash, tree, named->path);
        const std::span<const TypeId> arguments = tree.list(named->type_args);
        hash.number(arguments.size());
        for (const TypeId argument : std::views::reverse(arguments)) {
            stack.emplace_back(argument);
        }
    } else if (const auto* array = std::get_if<nex::ArrayType>(&node.data)) {
        // The element comes off the stack first.
        stack.emplace_back(array->length);
        stack.emplace_back(array->element);
    }
}

void digest_node(Digest& hash, const SyntaxTree& tree, ExprId id,
                 [[maybe_unused]] std::vector<Work>& stack) {
    const nex::ExprNode& node = tree.expr(id);
    hash.text("expr");
    hash.number(id.index);
    hash.number(node.data.index());
    hash.span(node.span);
    if (const auto* literal = std::get_if<nex::Literal>(&node.data)) {
        hash.number(static_cast<std::uint64_t>(literal->kind));
    } else if (const auto* path = std::get_if<nex::PathExpr>(&node.data)) {
        digest_path(hash, tree, path->path);
    }
}

void digest_node(Digest& hash, const SyntaxTree& tree, StmtId id,
                 [[maybe_unused]] std::vector<Work>& stack) {
    const nex::StmtNode& node = tree.stmt(id);
    hash.text("stmt");
    hash.number(id.index);
    hash.number(node.data.index());
    hash.span(node.span);
}

void digest_node(Digest& hash, const SyntaxTree& tree, PatternId id,
                 [[maybe_unused]] std::vector<Work>& stack) {
    const nex::PatternNode& node = tree.pattern(id);
    hash.text("pattern");
    hash.number(id.index);
    hash.number(node.data.index());
    hash.span(node.span);
}

}  // namespace

std::vector<std::string> validate_syntax(const SyntaxTree& tree, std::string_view text,
                                         std::span<const nex::Token> tokens) {
    SyntaxChecker checker{tree, text, tokens};
    return checker.run();
}

std::vector<std::string> validate_diagnostics(std::string_view text,
                                              std::span<const nex::Token> tokens,
                                              std::span<const nex::Diagnostic> diagnostics) {
    DiagnosticChecker checker{text, tokens};
    checker.check_all(diagnostics);
    return checker.take();
}

std::uint64_t digest(const SyntaxTree& tree) {
    Digest hash;
    hash.number(tree.decl_count());
    hash.number(tree.stmt_count());
    hash.number(tree.expr_count());
    hash.number(tree.type_count());
    hash.number(tree.pattern_count());
    hash.number(tree.items().size());
    std::vector<Work> stack;
    const std::span<const DeclId> items = tree.items();
    for (const DeclId item : std::views::reverse(items)) {
        stack.emplace_back(item);
    }
    while (!stack.empty()) {
        const Work work = stack.back();
        stack.pop_back();
        std::visit([&](const auto id) { digest_node(hash, tree, id, stack); }, work);
    }
    return hash.value();
}

std::uint64_t diagnostics_digest(std::span<const nex::Diagnostic> diagnostics) {
    Digest hash;
    hash.number(diagnostics.size());
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        hash.number(diagnostic.code.number());
        hash.number(static_cast<std::uint64_t>(diagnostic.severity));
        hash.text(diagnostic.message);
        if (const auto* span = std::get_if<nex::Span>(&diagnostic.primary)) {
            hash.span(*span);
        } else {
            hash.number(~std::uint64_t{});
        }
        hash.number(diagnostic.related.size());
        hash.number(diagnostic.help.has_value() ? 1U : 0U);
    }
    return hash.value();
}

}  // namespace nex_test
