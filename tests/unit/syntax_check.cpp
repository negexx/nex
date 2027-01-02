// The validators and the digests of a syntax tree (slice 3, step 4b). See syntax_check.hpp for the
// rules. The walks use an explicit stack: no function calls itself, so a 255-level nesting and a
// 10,000-item file are the same work per node.
#include "syntax_check.hpp"

#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_kinds.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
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
using nex::MemberId;
using nex::PatternId;
using nex::SigId;
using nex::StmtId;
using nex::SyntaxTree;
using nex::TypeId;

// A node of one of the arenas that have spans, as the walks keep it.
using Work = std::variant<DeclId, TypeId, ExprId, StmtId, PatternId, MemberId, SigId>;

constexpr std::string_view kInvalidUtf8 = "invalid UTF-8 byte sequence";
constexpr unsigned char kAsciiLimit = 0x80U;

// The word for each arena in the messages about a count.
[[nodiscard]] constexpr std::string_view noun_of(DeclId /*decl_id*/) noexcept {
    return "declaration";
}

[[nodiscard]] constexpr std::string_view noun_of(nex::FnId /*fn_id*/) noexcept {
    return "function";
}

[[nodiscard]] constexpr std::string_view noun_of(nex::StructId /*struct_id*/) noexcept {
    return "struct";
}

[[nodiscard]] constexpr std::string_view noun_of(nex::EnumId /*enum_id*/) noexcept {
    return "enum";
}

[[nodiscard]] constexpr std::string_view noun_of(nex::InterfaceId /*interface_id*/) noexcept {
    return "interface";
}

[[nodiscard]] constexpr std::string_view noun_of(nex::ImplId /*impl_id*/) noexcept {
    return "impl";
}

[[nodiscard]] constexpr std::string_view noun_of(MemberId /*member_id*/) noexcept {
    return "member";
}

[[nodiscard]] constexpr std::string_view noun_of(SigId /*sig_id*/) noexcept {
    return "method signature";
}

[[nodiscard]] constexpr std::string_view noun_of(TypeId /*type_id*/) noexcept { return "type"; }

[[nodiscard]] constexpr std::string_view noun_of(ExprId /*expr_id*/) noexcept {
    return "expression";
}

[[nodiscard]] constexpr std::string_view noun_of(StmtId /*stmt_id*/) noexcept {
    return "statement";
}

[[nodiscard]] constexpr std::string_view noun_of(PatternId /*pattern_id*/) noexcept {
    return "pattern";
}

// What a message is about: a node (its kind and its index in its arena), or a name, a segment or a
// list element, which is no node and has only a label.
struct Subject {
    std::string_view kind;
    std::optional<std::uint32_t> index;
};

// "Kind #index", or the label alone for a span that is no node.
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

// ----- The token list -----

// The problems of one token, given whether it is the last one and where the token before it ends.
void check_token(std::vector<std::string>& problems, std::size_t index, const nex::Token& token,
                 bool last, std::uint32_t previous_end, std::size_t text_size) {
    const bool eof = token.kind == nex::TokenKind::eof;
    if (eof && !last) {
        problems.push_back(std::format("token #{} is eof, but not the last token", index));
    }
    if (last && !eof) {
        problems.emplace_back("the last token is not eof");
    }
    if (token.begin > token.end) {
        problems.push_back(std::format("token #{} begins after it ends", index));
    } else if (token.begin == token.end && !eof) {
        problems.push_back(std::format("token #{} is empty", index));
    }
    if (token.begin < previous_end) {
        problems.push_back(std::format("token #{} starts before the previous token ends at {}",
                                       index, previous_end));
    }
    if (token.end > text_size) {
        problems.push_back(
            std::format("token #{} ends past the end of the text ({} bytes)", index, text_size));
    }
    if (last && eof && (token.begin != text_size || token.end != text_size)) {
        problems.push_back(
            std::format("the eof token is not at the end of the text ({} bytes)", text_size));
    }
}

// The problems of the token list: in order, every token non-empty but the eof, and an eof last at
// the end of the text. Every offset check depends on it.
[[nodiscard]] std::vector<std::string> token_problems(std::span<const nex::Token> tokens,
                                                      std::size_t text_size) {
    std::vector<std::string> problems;
    if (tokens.empty()) {
        problems.emplace_back("the token list is empty; it must end with eof");
        return problems;
    }
    std::uint32_t previous_end = 0;
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        check_token(problems, index, tokens[index], index + 1 == tokens.size(), previous_end,
                    text_size);
        previous_end = tokens[index].end;
    }
    return problems;
}

// ----- Token offsets -----

// The offsets that the parts of a tree may use, from the token list. A node begins at the begin of
// a token that is not a line break or the end of the file, and ends at the end of such a token.
// The boundaries are every begin and end of a token, line breaks included: a diagnostic may point
// at one. The splits are one byte into each >=, where the parser's split leaves its =.
struct Offsets {
    std::vector<std::uint32_t> node_begins;
    std::vector<std::uint32_t> node_ends;
    std::vector<std::uint32_t> boundaries;
    std::vector<std::uint32_t> splits;
};

void sort_unique(std::vector<std::uint32_t>& values) {
    std::ranges::sort(values);
    const auto duplicates = std::ranges::unique(values);
    values.erase(duplicates.begin(), values.end());
}

[[nodiscard]] constexpr bool is_break_or_end(nex::TokenKind kind) noexcept {
    return kind == nex::TokenKind::nl || kind == nex::TokenKind::eof;
}

[[nodiscard]] Offsets offsets_of(std::span<const nex::Token> tokens) {
    Offsets offsets;
    for (const nex::Token& token : tokens) {
        offsets.boundaries.push_back(token.begin);
        offsets.boundaries.push_back(token.end);
        if (!is_break_or_end(token.kind)) {
            offsets.node_begins.push_back(token.begin);
            offsets.node_ends.push_back(token.end);
        }
        if (token.kind == nex::TokenKind::greater_equal) {
            offsets.splits.push_back(token.begin + 1U);
        }
    }
    sort_unique(offsets.boundaries);
    sort_unique(offsets.node_begins);
    sort_unique(offsets.node_ends);
    sort_unique(offsets.splits);
    return offsets;
}

[[nodiscard]] bool has_offset(std::span<const std::uint32_t> sorted, std::uint32_t offset) {
    return std::ranges::binary_search(sorted, offset);
}

// The token that an offset lies strictly inside, if one does.
[[nodiscard]] std::optional<nex::Token> token_containing(std::span<const nex::Token> tokens,
                                                         std::uint32_t offset) {
    const auto after =
        std::ranges::upper_bound(tokens, offset, std::ranges::less{}, &nex::Token::begin);
    if (after == tokens.begin()) {
        return std::nullopt;
    }
    const nex::Token token = *std::prev(after);
    if (token.begin < offset && offset < token.end) {
        return token;
    }
    return std::nullopt;
}

// True when the span is exactly one token of the kind.
[[nodiscard]] bool is_one_token(std::span<const nex::Token> tokens, nex::Span span,
                                nex::TokenKind kind) {
    const auto found =
        std::ranges::lower_bound(tokens, span.begin, std::ranges::less{}, &nex::Token::begin);
    return found != tokens.end() && found->begin == span.begin && found->end == span.end &&
           found->kind == kind;
}

// True when the span is exactly one identifier token, or one malformed token, which stands for a
// name (the lexer reported it, and the parser made no diagnostic of its own).
[[nodiscard]] bool is_one_identifier(std::span<const nex::Token> tokens, nex::Span span) {
    return is_one_token(tokens, span, nex::TokenKind::ident) ||
           is_one_token(tokens, span, nex::TokenKind::error);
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

// An offset one byte into a >=. It is valid only where a type with type arguments ends at the same
// offset, which is known once the walk has seen every node. begin says which edge it is.
struct Deferred {
    Subject subject;
    std::uint32_t offset = 0;
    bool begin = false;
};

// A coverage vector for the pool of a kind: one flag for each element, all unset. Its size is the
// number of elements of the pool, which mark() reports.
template <typename Kind> [[nodiscard]] std::vector<bool> unclaimed(const SyntaxTree& tree) {
    const std::size_t size = tree.mark().lists.at(SyntaxTree::pool_index<Kind>());
    return std::vector<bool>(size, false);
}

class SyntaxChecker {
public:
    SyntaxChecker(const SyntaxTree& syntax, std::string_view text,
                  std::span<const nex::Token> tokens, nex::FileId source_file)
        : tree_{syntax}, source_file_{source_file}, text_size_{text.size()}, tokens_{tokens},
          offsets_{offsets_of(tokens)},
          decls_{.seen = std::vector<bool>(syntax.decl_count(), false)},
          fns_{.seen = std::vector<bool>(syntax.fn_count(), false)},
          structs_{.seen = std::vector<bool>(syntax.struct_count(), false)},
          enums_{.seen = std::vector<bool>(syntax.enum_count(), false)},
          interfaces_{.seen = std::vector<bool>(syntax.interface_count(), false)},
          impls_{.seen = std::vector<bool>(syntax.impl_count(), false)},
          members_{.seen = std::vector<bool>(syntax.member_count(), false)},
          sigs_{.seen = std::vector<bool>(syntax.sig_count(), false)},
          stmts_{.seen = std::vector<bool>(syntax.stmt_count(), false)},
          exprs_{.seen = std::vector<bool>(syntax.expr_count(), false)},
          types_{.seen = std::vector<bool>(syntax.type_count(), false)},
          patterns_{.seen = std::vector<bool>(syntax.pattern_count(), false)},
          segments_used_{unclaimed<nex::SegmentKind>(syntax)},
          type_args_used_{unclaimed<nex::TypeArgKind>(syntax)},
          import_items_used_{unclaimed<nex::ImportItemKind>(syntax)},
          call_args_used_{unclaimed<nex::CallArgKind>(syntax)},
          array_elements_used_{unclaimed<nex::ArrayElementKind>(syntax)},
          field_inits_used_{unclaimed<nex::FieldInitKind>(syntax)},
          params_used_{unclaimed<nex::ParamKind>(syntax)},
          generic_params_used_{unclaimed<nex::GenericParamKind>(syntax)},
          constraints_used_{unclaimed<nex::ConstraintKind>(syntax)},
          stmt_lists_used_{unclaimed<nex::StmtListKind>(syntax)},
          arms_used_{unclaimed<nex::ArmKind>(syntax)},
          pattern_lists_used_{unclaimed<nex::PatternListKind>(syntax)},
          attributes_used_{unclaimed<nex::AttributeKind>(syntax)},
          attr_args_used_{unclaimed<nex::AttrArgKind>(syntax)},
          struct_members_used_{unclaimed<nex::StructMemberKind>(syntax)},
          impl_methods_used_{unclaimed<nex::ImplMethodKind>(syntax)},
          enum_cases_used_{unclaimed<nex::EnumCaseKind>(syntax)},
          enum_methods_used_{unclaimed<nex::EnumMethodKind>(syntax)},
          payload_types_used_{unclaimed<nex::PayloadTypeKind>(syntax)},
          sig_lists_used_{unclaimed<nex::SigListKind>(syntax)} {}

    [[nodiscard]] std::vector<std::string> run() {
        check_file();
        check_items();
        walk();
        check_error_nodes();
        check_deferred();
        check_arenas();
        check_pools();
        return std::move(messages_);
    }

private:
    [[nodiscard]] const SyntaxTree& tree() const noexcept { return tree_.get(); }

    // ----- The walk over the reached nodes -----

    // The tree holds no file but its own: every span of a node is built with it, so the one way a
    // span can name another file is a tree made for another file than the source's.
    void check_file() {
        if (tree().file() != source_file_) {
            messages_.push_back(
                std::format("the tree's file {}:{} is another file than the source's {}:{}",
                            tree().file().index, tree().file().revision, source_file_.index,
                            source_file_.revision));
        }
    }

    void check_items() {
        Group items{.owner = Subject{.kind = "file", .index = std::nullopt},
                    .span = nex::Span{},
                    .bounded = false,
                    .furthest_end = std::nullopt};
        const std::span<const DeclId> list = tree().items();
        for (std::size_t position = 0; position < list.size(); ++position) {
            const DeclId item = list[position];
            if (!tree().contains(item)) {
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

    void examine(DeclId id) { examine_node(info(id), tree().decl(id).data); }

    void examine(TypeId id) { examine_node(info(id), tree().type(id).data); }

    void examine(ExprId id) { examine_node(info(id), tree().expr(id).data); }

    void examine(StmtId id) { examine_node(info(id), tree().stmt(id).data); }

    void examine(PatternId id) { examine_node(info(id), tree().pattern(id).data); }

    // A member has its attributes apart from its data: they come first, as they do in the source,
    // and the span begins at the first one.
    void examine(MemberId id) {
        const NodeInfo node = info(id);
        const nex::MemberNode& member = tree().member(id);
        check_span(node.subject, node.span, false);
        Group group{.owner = node.subject,
                    .span = node.span,
                    .bounded = true,
                    .furthest_end = std::nullopt};
        attributes(member.attributes, group);
        std::visit([this, &group](const auto& alternative) { this->children(alternative, group); },
                   member.data);
    }

    // A method signature is no variant: its children are those of its signature.
    void examine(SigId id) {
        const NodeInfo node = info(id);
        check_span(node.subject, node.span, false);
        Group group{.owner = node.subject,
                    .span = node.span,
                    .bounded = true,
                    .furthest_end = std::nullopt};
        signature_children(tree().sig(id).data.signature, group);
    }

    // Checks the span of a reached node, then its children. Each child is a node (queued to be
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

    // ----- The children of each kind of node, in source order: one overload per alternative -----

    void children(const nex::ImportDecl& import, Group& group) {
        segments(import.path, group);
        std::visit([this, &group](const auto& tail) { this->tail_children(tail, group); },
                   import.tail);
    }

    static void tail_children(const nex::ImportPlain& /*import_plain*/, Group& /*group*/) {}

    void tail_children(const nex::ImportAlias& alias, Group& group) {
        span_child(group, Subject{.kind = "alias", .index = std::nullopt}, alias.name);
    }

    void tail_children(const nex::ImportList& list, Group& group) {
        if (list.items.count == 0) {
            report(group.owner, group.span.begin, "has no import item");
            return;
        }
        if (!claim(import_items_used_, list.items, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::ImportItem item : tree().list(list.items)) {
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

    static void children(const nex::ErrorDecl& /*error_decl*/, Group& /*group*/) {}

    void children(const nex::ConstDecl& constant, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, constant.name);
        if (constant.type.has_value()) {
            node_child(group, *constant.type);
        }
        node_child(group, constant.init);
    }

    // A declaration whose payload is in an arena of its own names that node. The node is reached
    // here, through its declaration (or through its member), and only once: the arena check counts
    // it. False when the ID names no node or the node was reached before.
    template <typename Id> [[nodiscard]] bool enter_payload(Reach& arena, Id id, Group& group) {
        if (!tree().contains(id)) {
            report(group.owner, group.span.begin,
                   std::format("names no {} node #{}", noun_of(id), id.index));
            return false;
        }
        if (arena.seen[id.index]) {
            report(group.owner, group.span.begin, "is reachable twice");
            return false;
        }
        arena.seen[id.index] = true;
        ++arena.reached;
        return true;
    }

    void children(nex::FnId id, Group& group) {
        if (enter_payload(fns_, id, group)) {
            children(tree().fn(id), group);
        }
    }

    // A function: its signature in source order (the name, the generics, the parameters, the
    // result, the from name and the throws type), then the body.
    void children(const nex::FnDecl& fn, Group& group) {
        signature_children(fn.signature, group);
        std::visit([this, &group](const auto id) { this->node_child(group, id); }, fn.body);
    }

    void signature_children(const nex::FnSignature& signature, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, signature.name);
        generic_params(signature.generics, group);
        parameters(signature.params, group);
        if (signature.result.has_value()) {
            node_child(group, *signature.result);
        }
        if (signature.from.has_value()) {
            const Subject from{.kind = "from name", .index = std::nullopt};
            if (signature.from->self || signature.from->static_data) {
                token_child(group, from, signature.from->name);
            } else {
                span_child(group, from, signature.from->name);
            }
        }
        if (signature.throws.has_value()) {
            node_child(group, *signature.throws);
        }
    }

    // The name of a test is its string token, which is not an identifier.
    void children(const nex::TestDecl& test, Group& group) {
        token_child(group, Subject{.kind = "test name", .index = std::nullopt}, test.name);
        node_child(group, test.body);
    }

    void children(const nex::ComptimeAssert& assert_node, Group& group) {
        node_child(group, assert_node.condition);
    }

    // ----- Structs, enums, interfaces, impls and attributes -----

    // The attributes, in order and then the declaration: the span of the wrapper begins at the
    // first attribute and ends where the declaration does, and a declaration with attributes is
    // not wrapped twice.
    void children(const nex::AttributedDecl& wrapper, Group& group) {
        if (wrapper.attributes.count == 0) {
            report(group.owner, group.span.begin, "has no attribute");
        }
        attributes(wrapper.attributes, group);
        if (!tree().contains(wrapper.inner)) {
            node_child(group, wrapper.inner);
            return;
        }
        const nex::DeclNode& inner = tree().decl(wrapper.inner);
        if (std::holds_alternative<nex::AttributedDecl>(inner.data)) {
            report(group.owner, group.span.begin, "holds another attributed declaration");
        }
        if (inner.span.end != group.span.end) {
            report(group.owner, group.span.end, "does not end where its declaration ends");
        }
        node_child(group, wrapper.inner);
    }

    // The attributes of a list: each is one span of whole tokens, and its name and its arguments
    // lie inside it, in order. The first one begins where the owner does.
    void attributes(nex::AttributeListId handle, Group& group) {
        if (!claim(attributes_used_, handle, group.owner, group.span.begin)) {
            return;
        }
        bool first = true;
        for (const nex::Attribute attribute : tree().list(handle)) {
            const Subject subject{.kind = "attribute", .index = std::nullopt};
            if (first && attribute.span.begin != group.span.begin) {
                report(group.owner, group.span.begin, "does not begin at its first attribute");
            }
            first = false;
            token_child(group, subject, attribute.span);
            Group inside{.owner = subject,
                         .span = attribute.span,
                         .bounded = true,
                         .furthest_end = std::nullopt};
            span_child(inside, Subject{.kind = "attribute name", .index = std::nullopt},
                       attribute.name);
            attribute_arguments(attribute, inside);
        }
    }

    void attribute_arguments(const nex::Attribute& attribute, Group& inside) {
        if (!attribute.has_parens && attribute.args.count != 0) {
            report(inside.owner, inside.span.begin, "has arguments and no parentheses");
        }
        if (!claim(attr_args_used_, attribute.args, inside.owner, inside.span.begin)) {
            return;
        }
        for (const nex::AttrArg arg : tree().list(attribute.args)) {
            if (arg.form == nex::AttrArgForm::path) {
                segments(arg.path, inside);
                continue;
            }
            if (arg.path.segments.count != 0) {
                report(inside.owner, arg.span.begin, "has a path in an argument that is no path");
            }
            token_child(inside, Subject{.kind = "attribute argument", .index = std::nullopt},
                        arg.span);
        }
    }

    void children(nex::StructId id, Group& group) {
        if (enter_payload(structs_, id, group)) {
            children(tree().struct_decl(id), group);
        }
    }

    void children(const nex::StructDecl& declaration, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, declaration.name);
        generic_params(declaration.generics, group);
        paths(declaration.conformances, group);
        member_list(struct_members_used_, declaration.members, group, false);
    }

    void children(nex::EnumId id, Group& group) {
        if (enter_payload(enums_, id, group)) {
            children(tree().enum_decl(id), group);
        }
    }

    // The name, the generics, the conformances, the cases (each its name and then its payload
    // types) and the methods.
    void children(const nex::EnumDecl& declaration, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, declaration.name);
        generic_params(declaration.generics, group);
        paths(declaration.conformances, group);
        if (!claim(enum_cases_used_, declaration.cases, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::EnumCase enum_case : tree().list(declaration.cases)) {
            span_child(group, Subject{.kind = "case name", .index = std::nullopt}, enum_case.name);
            if (!claim(payload_types_used_, enum_case.payload, group.owner, group.span.begin)) {
                continue;
            }
            if (enum_case.from && tree().list(enum_case.payload).size() != 1) {
                report(group.owner, enum_case.name.begin, "is marked `from` and has no one type");
            }
            for (const TypeId payload : tree().list(enum_case.payload)) {
                node_child(group, payload);
            }
        }
        member_list(enum_methods_used_, declaration.methods, group, false);
    }

    void children(nex::InterfaceId id, Group& group) {
        if (enter_payload(interfaces_, id, group)) {
            children(tree().interface_decl(id), group);
        }
    }

    void children(const nex::InterfaceDecl& declaration, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, declaration.name);
        if (!claim(sig_lists_used_, declaration.sigs, group.owner, group.span.begin)) {
            return;
        }
        for (const SigId sig : tree().list(declaration.sigs)) {
            node_child(group, sig);
        }
    }

    void children(nex::ImplId id, Group& group) {
        if (enter_payload(impls_, id, group)) {
            children(tree().impl_decl(id), group);
        }
    }

    void children(const nex::ImplDecl& declaration, Group& group) {
        segments(declaration.path, group);
        node_child(group, declaration.type);
        member_list(impl_methods_used_, declaration.methods, group, true);
    }

    // The members of a struct (fields and methods) or the methods of an impl (methods only, with
    // no attribute: the grammar gives an attribute to a struct member and to an item).
    template <typename Kind>
    void member_list(std::vector<bool>& used, nex::ListId<Kind> handle, Group& group,
                     bool methods_only) {
        if (!claim(used, handle, group.owner, group.span.begin)) {
            return;
        }
        for (const MemberId member : tree().list(handle)) {
            if (!methods_only && tree().contains(member)) {
                const nex::MemberNode& node = tree().member(member);
                if (std::holds_alternative<nex::DropBlock>(node.data) &&
                    node.attributes.count != 0) {
                    report(group.owner, node.span.begin, "holds a drop block with an attribute");
                }
            }
            if (methods_only && tree().contains(member)) {
                const nex::MemberNode& node = tree().member(member);
                if (!std::holds_alternative<nex::MethodDecl>(node.data)) {
                    report(group.owner, node.span.begin, "holds a member that is not a method");
                }
                if (node.attributes.count != 0) {
                    report(group.owner, node.span.begin, "holds a method with an attribute");
                }
            }
            node_child(group, member);
        }
    }

    void children(const nex::Field& field, Group& group) {
        span_child(group, Subject{.kind = "field name", .index = std::nullopt}, field.name);
        node_child(group, field.type);
        if (field.default_value.has_value()) {
            node_child(group, *field.default_value);
        }
    }

    // The function of a method is reached through its member, and only once.
    void children(const nex::MethodDecl& method, Group& group) { children(method.fn, group); }

    void children(const nex::DropBlock& block, Group& group) {
        expect_block(group, block.body);
        node_child(group, block.body);
    }

    // The generic parameters of a list, each with its name and then its constraint paths.
    void generic_params(nex::GenericListId handle, Group& group) {
        if (!claim(generic_params_used_, handle, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::GenericParam param : tree().list(handle)) {
            span_child(group, Subject{.kind = "generic parameter name", .index = std::nullopt},
                       param.name);
            paths(param.constraints, group);
        }
    }

    // The paths of a list: the constraints of a parameter or the conformances of a type.
    void paths(nex::ConstraintListId handle, Group& group) {
        if (!claim(constraints_used_, handle, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::Path& path : tree().list(handle)) {
            segments(path, group);
        }
    }

    // The parameters of a list, each with its name and then its type.
    void parameters(nex::ParamListId handle, Group& group) {
        if (!claim(params_used_, handle, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::Param param : tree().list(handle)) {
            span_child(group, Subject{.kind = "parameter name", .index = std::nullopt}, param.name);
            node_child(group, param.type);
        }
    }

    void children(const nex::NamedType& named, Group& group) {
        segments(named.path, group);
        if (!claim(type_args_used_, named.type_args, group.owner, group.span.begin)) {
            return;
        }
        if (named.type_args.count > 0) {
            typed_ends_.push_back(group.span.end);
        }
        for (const TypeId argument : tree().list(named.type_args)) {
            node_child(group, argument);
        }
    }

    void children(const nex::ArrayType& array, Group& group) {
        node_child(group, array.element);
        node_child(group, array.length);
    }

    static void children(const nex::ErrorType& /*error_type*/, Group& /*group*/) {}

    static void children(const nex::Literal& /*literal*/, Group& /*group*/) {}

    void children(const nex::PathExpr& path, Group& group) { segments(path.path, group); }

    static void children(const nex::ErrorExpr& /*error_expr*/, Group& /*group*/) {}

    static void children(const nex::SelfExpr& /*self_expr*/, Group& /*group*/) {}

    void children(const nex::ContextCase& context_case, Group& group) {
        span_child(group, Subject{.kind = "case name", .index = std::nullopt}, context_case.name);
    }

    void children(const nex::Paren& paren, Group& group) { node_child(group, paren.inner); }

    void children(const nex::Unary& unary, Group& group) { node_child(group, unary.operand); }

    void children(const nex::Binary& binary, Group& group) {
        node_child(group, binary.lhs);
        node_child(group, binary.rhs);
    }

    void children(const nex::Call& call, Group& group) {
        node_child(group, call.callee);
        if (!claim(call_args_used_, call.args, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::CallArg argument : tree().list(call.args)) {
            node_child(group, argument.value());
        }
    }

    // The bounds come in source order, the lower one first. A from-end flag with no bound, and a
    // subscript with no bound and no range, are not what the parser makes.
    void children(const nex::Index& index, Group& group) {
        node_child(group, index.base);
        const nex::Subscript& subscript = index.subscript;
        if ((subscript.lower_from_end && !subscript.lower.has_value()) ||
            (subscript.upper_from_end && !subscript.upper.has_value())) {
            report(group.owner, group.span.begin,
                   "has a from-end flag for a bound that is not there");
        }
        if (!subscript.is_range && !subscript.lower.has_value()) {
            report(group.owner, group.span.begin, "is neither a range nor a bound");
        }
        if (!subscript.is_range && subscript.upper.has_value()) {
            report(group.owner, group.span.begin, "has an upper bound and is no range");
        }
        if (subscript.lower.has_value()) {
            node_child(group, *subscript.lower);
        }
        if (subscript.upper.has_value()) {
            node_child(group, *subscript.upper);
        }
    }

    void children(const nex::Member& member, Group& group) {
        node_child(group, member.base);
        span_child(group, Subject{.kind = "member name", .index = std::nullopt}, member.name);
    }

    void children(const nex::Propagate& propagate, Group& group) {
        node_child(group, propagate.operand);
    }

    void children(const nex::ArrayLiteral& array, Group& group) {
        if (!claim(array_elements_used_, array.elements, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::ArrayElement element : tree().list(array.elements)) {
            node_child(group, element.value);
        }
    }

    void children(const nex::StructLiteral& literal, Group& group) {
        segments(literal.path, group);
        if (!claim(field_inits_used_, literal.fields, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::FieldInit field_init : tree().list(literal.fields)) {
            span_child(group, Subject{.kind = "field name", .index = std::nullopt},
                       field_init.name);
            node_child(group, field_init.value);
        }
    }

    void children(const nex::CatchExpr& catch_expr, Group& group) {
        node_child(group, catch_expr.lhs);
        if (catch_expr.capture.has_value()) {
            span_child(group, Subject{.kind = "catch capture", .index = std::nullopt},
                       *catch_expr.capture);
        }
        node_child(group, catch_expr.handler);
        block_positions_.insert(catch_expr.handler.index);
    }

    // The arms in order, each its pattern and then its body.
    void children(const nex::Match& match, Group& group) {
        node_child(group, match.scrutinee);
        if (!claim(arms_used_, match.arms, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::Arm arm : tree().list(match.arms)) {
            node_child(group, arm.pattern);
            node_child(group, arm.body);
            block_positions_.insert(arm.body.index);
        }
    }

    // The block of a BlockExpr is a BlockStmt, as is every block of a statement. A BlockExpr is
    // the handler of a catch or the body of an arm, and nowhere else: the parent has been walked
    // before its child, so it has recorded the position.
    void children(const nex::BlockExpr& block_expr, Group& group) {
        if (!group.owner.index.has_value() || !block_positions_.contains(*group.owner.index)) {
            report(group.owner, group.span.begin,
                   "is neither the handler of a catch nor the body of an arm");
        }
        expect_block(group, block_expr.block);
        node_child(group, block_expr.block);
    }

    static void children(const nex::ErrorStmt& /*error_stmt*/, Group& /*group*/) {}

    void children(const nex::Binding& binding, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, binding.name);
        if (binding.type.has_value()) {
            node_child(group, *binding.type);
        }
        node_child(group, binding.init);
    }

    void children(const nex::ConstStmt& constant, Group& group) {
        span_child(group, Subject{.kind = "name", .index = std::nullopt}, constant.name);
        if (constant.type.has_value()) {
            node_child(group, *constant.type);
        }
        node_child(group, constant.init);
    }

    void children(const nex::Discard& discard, Group& group) { node_child(group, discard.expr); }

    void children(const nex::Assignment& assignment, Group& group) {
        node_child(group, assignment.place);
        node_child(group, assignment.value);
    }

    void children(const nex::Return& ret, Group& group) {
        if (ret.value.has_value()) {
            node_child(group, *ret.value);
        }
    }

    void children(const nex::Throw& thrown, Group& group) { node_child(group, thrown.value); }

    void children(const nex::ExprStmt& statement, Group& group) {
        node_child(group, statement.expr);
    }

    void children(const nex::BlockStmt& block, Group& group) {
        if (!claim(stmt_lists_used_, block.statements, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::StmtId statement : tree().list(block.statements)) {
            node_child(group, statement);
        }
    }

    // The condition, the then block and the else: a block, or a nested if.
    void children(const nex::If& if_stmt, Group& group) {
        node_child(group, if_stmt.condition);
        expect_block(group, if_stmt.then_block);
        node_child(group, if_stmt.then_block);
        if (!if_stmt.else_branch.has_value()) {
            return;
        }
        if (tree().contains(*if_stmt.else_branch) &&
            !std::holds_alternative<nex::BlockStmt>(tree().stmt(*if_stmt.else_branch).data) &&
            !std::holds_alternative<nex::If>(tree().stmt(*if_stmt.else_branch).data)) {
            report(group.owner, group.span.begin, "its else is neither a block nor an if");
        }
        node_child(group, *if_stmt.else_branch);
    }

    // The binding is one identifier, or the one token "_"; then the two bounds and the block body.
    void children(const nex::For& for_stmt, Group& group) {
        const Subject binding{.kind = "for binding", .index = std::nullopt};
        if (for_stmt.wildcard) {
            token_child(group, binding, for_stmt.binding);
        } else {
            span_child(group, binding, for_stmt.binding);
        }
        node_child(group, for_stmt.from);
        node_child(group, for_stmt.to);
        expect_block(group, for_stmt.body);
        node_child(group, for_stmt.body);
    }

    static void children(const nex::ErrorPattern& /*error_pattern*/, Group& /*group*/) {}

    static void children(const nex::WildcardPattern& /*wildcard_pattern*/, Group& /*group*/) {}

    void children(const nex::BindingPattern& binding, Group& group) {
        span_child(group, Subject{.kind = "pattern name", .index = std::nullopt}, binding.name);
    }

    // The segments of the path (a leading dot has exactly one), then the payload patterns. A list
    // with no parentheses is empty.
    void children(const nex::CasePattern& pattern, Group& group) {
        segments(pattern.path, group);
        if (pattern.leading_dot && pattern.path.segments.count != 1) {
            report(group.owner, group.span.begin, "has a leading dot and not exactly one segment");
        }
        if (!pattern.has_payload && pattern.payload.count != 0) {
            report(group.owner, group.span.begin, "has payload patterns and no parentheses");
        }
        if (!claim(pattern_lists_used_, pattern.payload, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::PatternId payload : tree().list(pattern.payload)) {
            node_child(group, payload);
        }
    }

    // The segments of a path: each the span of one identifier, in order. A path has at least one.
    void segments(const nex::Path& path, Group& group) {
        if (path.segments.count == 0) {
            report(group.owner, group.span.begin, "has no path segment");
            return;
        }
        if (!claim(segments_used_, path.segments, group.owner, group.span.begin)) {
            return;
        }
        for (const nex::Span segment : tree().list(path.segments)) {
            span_child(group, Subject{.kind = "path segment", .index = std::nullopt}, segment);
        }
    }

    // ----- Children -----

    // A child that is a name or a segment: a span, which is one identifier token, and placed.
    void span_child(Group& group, const Subject& subject, nex::Span span) {
        check_span(subject, span, false);
        if (!is_one_identifier(tokens_, span)) {
            report(subject, span.begin, "is not exactly one identifier token");
        }
        place(group, subject, span);
    }

    // The same for a name that a node holds, which the tree gives its file.
    void span_child(Group& group, const Subject& subject, nex::LocalSpan span) {
        span_child(group, subject, tree().span(span));
    }

    // A child that is a span of one or more whole tokens (a string, or the keyword self), placed.
    void token_child(Group& group, const Subject& subject, nex::Span span) {
        check_span(subject, span, false);
        place(group, subject, span);
    }

    void token_child(Group& group, const Subject& subject, nex::LocalSpan span) {
        token_child(group, subject, tree().span(span));
    }

    // A block that a statement or an expression names must be a BlockStmt. A block that names no
    // node is reported by node_child.
    void expect_block(const Group& group, nex::StmtId id) {
        if (tree().contains(id) && !std::holds_alternative<nex::BlockStmt>(tree().stmt(id).data)) {
            report(group.owner, group.span.begin, "names a statement that is not a block");
        }
    }

    // A child that is a node: it must exist, it is placed, and then it is reached once.
    template <typename Id> void node_child(Group& group, Id id) {
        if (!tree().contains(id)) {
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
        if (!tree().contains(handle)) {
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

    // The checks of one span: its order, and its ends on the token edges of the text. An error node
    // covers at least one byte, its skipped range. Its file is the tree's (check_file).
    void check_span(const Subject& subject, nex::Span span, bool error_node) {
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
        if (has_offset(offsets_.node_begins, offset)) {
            return;
        }
        if (has_offset(offsets_.splits, offset)) {
            if (error_node) {
                deferred_.push_back(Deferred{.subject = subject, .offset = offset, .begin = true});
            } else {
                report(subject, offset,
                       "its begin is one byte into a >=, and only an error node may begin there");
            }
            return;
        }
        if (token_containing(tokens_, offset)) {
            report(subject, offset, "its begin is inside a token");
        } else {
            report(subject, offset, "its begin is not the begin of a token");
        }
    }

    void check_end(const Subject& subject, std::uint32_t offset) {
        if (offset > text_size_) {
            report(subject, offset,
                   std::format("its end is past the end of the file ({} bytes)", text_size_));
            return;
        }
        if (has_offset(offsets_.node_ends, offset)) {
            return;
        }
        if (has_offset(offsets_.splits, offset)) {
            deferred_.push_back(Deferred{.subject = subject, .offset = offset, .begin = false});
            return;
        }
        if (token_containing(tokens_, offset)) {
            report(subject, offset, "its end is inside a token");
        } else {
            report(subject, offset, "its end is not the end of a token");
        }
    }

    // An offset one byte into a >= is valid where a type with type arguments ends at that offset:
    // the closing > of its list.
    void check_deferred() {
        sort_unique(typed_ends_);
        for (const Deferred& deferred : deferred_) {
            if (std::ranges::binary_search(typed_ends_, deferred.offset)) {
                continue;
            }
            report(deferred.subject, deferred.offset,
                   deferred.begin
                       ? "its begin is one byte into a >=, and no type with type arguments ends "
                         "there"
                       : "its end is one byte into a >=, and no type with type arguments ends "
                         "there");
        }
    }

    // ----- The error nodes -----

    // An ErrorExpr, an ErrorType and an ErrorPattern stand for one malformed token of the lexer:
    // the span is exactly that token. An ErrorDecl and an ErrorStmt stand for a region of skipped
    // tokens and hold no child; their span is checked with every span (it covers at least one byte,
    // and it begins and ends at the edges of tokens that are no line break).
    void check_error_nodes() {
        for (std::uint32_t index = 0; index < tree().expr_count(); ++index) {
            const ExprId id{.index = index};
            if (std::holds_alternative<nex::ErrorExpr>(tree().expr(id).data)) {
                check_malformed_token(info(id));
            }
        }
        for (std::uint32_t index = 0; index < tree().type_count(); ++index) {
            const TypeId id{.index = index};
            if (std::holds_alternative<nex::ErrorType>(tree().type(id).data)) {
                check_malformed_token(info(id));
            }
        }
        for (std::uint32_t index = 0; index < tree().pattern_count(); ++index) {
            const PatternId id{.index = index};
            if (std::holds_alternative<nex::ErrorPattern>(tree().pattern(id).data)) {
                check_malformed_token(info(id));
            }
        }
    }

    void check_malformed_token(const NodeInfo& node) {
        if (!is_one_token(tokens_, node.span, nex::TokenKind::error)) {
            report(node.subject, node.span.begin, "is not exactly one malformed token");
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

    // Every function of the function arena is reached once, through its declaration. A function has
    // no span of its own, so an unreached one is named by its index alone.
    void check_fn_arena() {
        for (std::size_t index = 0; index < fns_.seen.size(); ++index) {
            if (!fns_.seen[index]) {
                messages_.push_back(std::format("FnDecl #{} is not reachable from items()", index));
            }
        }
        if (fns_.reached != fns_.seen.size()) {
            messages_.push_back(
                std::format("{} count mismatch: {} in the tree, {} reached from items()",
                            noun_of(nex::FnId{}), fns_.seen.size(), fns_.reached));
        }
    }

    // Every payload of an arena with no span is reached once, through its declaration or member.
    void check_unspanned_arena(const Reach& arena, std::string_view kind) {
        for (std::size_t index = 0; index < arena.seen.size(); ++index) {
            if (!arena.seen[index]) {
                messages_.push_back(
                    std::format("{} #{} is not reachable from items()", kind, index));
            }
        }
        if (arena.reached != arena.seen.size()) {
            messages_.push_back(
                std::format("{} count mismatch: {} in the tree, {} reached from items()", kind,
                            arena.seen.size(), arena.reached));
        }
    }

    void check_arenas() {
        check_arena<DeclId>(decls_);
        check_fn_arena();
        check_unspanned_arena(structs_, "StructDecl");
        check_unspanned_arena(enums_, "EnumDecl");
        check_unspanned_arena(interfaces_, "InterfaceDecl");
        check_unspanned_arena(impls_, "ImplDecl");
        check_arena<MemberId>(members_);
        check_arena<SigId>(sigs_);
        check_arena<TypeId>(types_);
        check_arena<ExprId>(exprs_);
        check_arena<StmtId>(stmts_);
        check_arena<PatternId>(patterns_);
    }

    // Every element of a pool is named by a node: the coverage of the reached handles is total.
    // The pools are the ones the tree has (its Pools tuple), and a new pool needs a check.
    void check_pools() {
        static_assert(std::tuple_size_v<SyntaxTree::Pools> == 20,
                      "a pool of the tree has no coverage check in syntax_check.cpp");
        report_orphans<nex::SegmentKind>(segments_used_, "path segment");
        report_orphans<nex::TypeArgKind>(type_args_used_, "type argument");
        report_orphans<nex::ImportItemKind>(import_items_used_, "import item");
        report_orphans<nex::CallArgKind>(call_args_used_, "call argument");
        report_orphans<nex::ArrayElementKind>(array_elements_used_, "array element");
        report_orphans<nex::FieldInitKind>(field_inits_used_, "field initializer");
        report_orphans<nex::ParamKind>(params_used_, "parameter");
        report_orphans<nex::GenericParamKind>(generic_params_used_, "generic parameter");
        report_orphans<nex::ConstraintKind>(constraints_used_, "constraint");
        report_orphans<nex::StmtListKind>(stmt_lists_used_, "statement");
        report_orphans<nex::ArmKind>(arms_used_, "match arm");
        report_orphans<nex::PatternListKind>(pattern_lists_used_, "payload pattern");
        report_orphans<nex::AttributeKind>(attributes_used_, "attribute");
        report_orphans<nex::AttrArgKind>(attr_args_used_, "attribute argument");
        report_orphans<nex::StructMemberKind>(struct_members_used_, "struct member");
        report_orphans<nex::ImplMethodKind>(impl_methods_used_, "impl method");
        report_orphans<nex::EnumCaseKind>(enum_cases_used_, "enum case");
        report_orphans<nex::EnumMethodKind>(enum_methods_used_, "enum method");
        report_orphans<nex::PayloadTypeKind>(payload_types_used_, "payload type");
        report_orphans<nex::SigListKind>(sig_lists_used_, "method signature in a list");
    }

    // A vector<bool> has no contiguous storage, so std::span cannot view it: the flags stay a
    // vector.
    template <typename Kind>
    void report_orphans(const std::vector<bool>& used, std::string_view label) {
        for (std::size_t at = 0; at < used.size(); ++at) {
            if (used[at]) {
                continue;
            }
            const nex::ListId<Kind> handle{.first = static_cast<std::uint32_t>(at), .count = 1};
            const std::uint32_t offset = offset_of(*tree().list(handle).begin());
            report(Subject{.kind = label, .index = std::nullopt}, offset, "is named by no node");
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
        return tree().contains(id) ? tree().type(id).span.begin : 0U;
    }

    [[nodiscard]] std::uint32_t offset_of(nex::ExprId id) const {
        return tree().contains(id) ? tree().expr(id).span.begin : 0U;
    }

    [[nodiscard]] std::uint32_t offset_of(const nex::CallArg& argument) const {
        return offset_of(argument.value());
    }

    [[nodiscard]] std::uint32_t offset_of(const nex::ArrayElement& element) const {
        return offset_of(element.value);
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::FieldInit& field_init) noexcept {
        return field_init.name.begin;
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::Param& param) noexcept {
        return param.name.begin;
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::GenericParam& param) noexcept {
        return param.name.begin;
    }

    // The first segment of a path, or 0 for a path that names no list of this tree.
    [[nodiscard]] std::uint32_t offset_of(const nex::Path& path) const {
        if (!tree().contains(path.segments)) {
            return 0U;
        }
        const nex::SegmentList segments = tree().list(path.segments);
        return segments.empty() ? 0U : segments.front().begin;
    }

    [[nodiscard]] std::uint32_t offset_of(nex::StmtId id) const {
        return tree().contains(id) ? tree().stmt(id).span.begin : 0U;
    }

    [[nodiscard]] std::uint32_t offset_of(PatternId id) const {
        return tree().contains(id) ? tree().pattern(id).span.begin : 0U;
    }

    [[nodiscard]] std::uint32_t offset_of(const nex::Arm& arm) const {
        return offset_of(arm.pattern);
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::Attribute& attribute) noexcept {
        return attribute.span.begin;
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::AttrArg& arg) noexcept {
        return arg.span.begin;
    }

    [[nodiscard]] static std::uint32_t offset_of(const nex::EnumCase& enum_case) noexcept {
        return enum_case.name.begin;
    }

    [[nodiscard]] std::uint32_t offset_of(MemberId id) const {
        return tree().contains(id) ? tree().member(id).span.begin : 0U;
    }

    [[nodiscard]] std::uint32_t offset_of(SigId id) const {
        return tree().contains(id) ? tree().sig(id).span.begin : 0U;
    }

    [[nodiscard]] NodeInfo info(DeclId id) const { return info_of(tree().decl(id), id.index); }

    [[nodiscard]] NodeInfo info(TypeId id) const { return info_of(tree().type(id), id.index); }

    [[nodiscard]] NodeInfo info(ExprId id) const { return info_of(tree().expr(id), id.index); }

    [[nodiscard]] NodeInfo info(StmtId id) const { return info_of(tree().stmt(id), id.index); }

    [[nodiscard]] NodeInfo info(PatternId id) const {
        return info_of(tree().pattern(id), id.index);
    }

    [[nodiscard]] NodeInfo info(MemberId id) const { return info_of(tree().member(id), id.index); }

    [[nodiscard]] NodeInfo info(SigId id) const {
        return NodeInfo{.subject = Subject{.kind = "MethodSig", .index = id.index},
                        .span = tree().span(tree().sig(id).span)};
    }

    template <typename Node>
    [[nodiscard]] NodeInfo info_of(const Node& node, std::uint32_t index) const {
        return NodeInfo{.subject = Subject{.kind = kind_of_node(node), .index = index},
                        .span = tree().span(node.span)};
    }

    [[nodiscard]] Reach& reach(DeclId /*decl_id*/) noexcept { return decls_; }

    [[nodiscard]] Reach& reach(TypeId /*type_id*/) noexcept { return types_; }

    [[nodiscard]] Reach& reach(ExprId /*expr_id*/) noexcept { return exprs_; }

    [[nodiscard]] Reach& reach(StmtId /*stmt_id*/) noexcept { return stmts_; }

    [[nodiscard]] Reach& reach(PatternId /*pattern_id*/) noexcept { return patterns_; }

    [[nodiscard]] Reach& reach(MemberId /*member_id*/) noexcept { return members_; }

    [[nodiscard]] Reach& reach(SigId /*sig_id*/) noexcept { return sigs_; }

    void report(const Subject& subject, std::uint64_t offset, std::string_view problem) {
        messages_.push_back(describe_at(subject, offset, problem));
    }

    std::reference_wrapper<const SyntaxTree> tree_;
    nex::FileId source_file_;
    std::size_t text_size_;
    std::span<const nex::Token> tokens_;
    Offsets offsets_;
    Reach decls_;
    Reach fns_;
    Reach structs_;
    Reach enums_;
    Reach interfaces_;
    Reach impls_;
    Reach members_;
    Reach sigs_;
    Reach stmts_;
    Reach exprs_;
    Reach types_;
    Reach patterns_;
    std::vector<bool> segments_used_;
    std::vector<bool> type_args_used_;
    std::vector<bool> import_items_used_;
    std::vector<bool> call_args_used_;
    std::vector<bool> array_elements_used_;
    std::vector<bool> field_inits_used_;
    std::vector<bool> params_used_;
    std::vector<bool> generic_params_used_;
    std::vector<bool> constraints_used_;
    std::vector<bool> stmt_lists_used_;
    std::vector<bool> arms_used_;
    std::vector<bool> pattern_lists_used_;
    std::vector<bool> attributes_used_;
    std::vector<bool> attr_args_used_;
    std::vector<bool> struct_members_used_;
    std::vector<bool> impl_methods_used_;
    std::vector<bool> enum_cases_used_;
    std::vector<bool> enum_methods_used_;
    std::vector<bool> payload_types_used_;
    std::vector<bool> sig_lists_used_;
    // The expressions that are a catch handler or an arm body, the only places of a BlockExpr.
    std::set<std::uint32_t> block_positions_;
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
    void check_span(std::string_view code, nex::Span span, bool utf8) {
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

    // The lexer's ill-formed UTF-8 diagnostic: one byte, which is not ASCII, wherever it lies. The
    // byte is read only for a span of one byte, which lies in the text since its end does.
    void check_utf8(std::string_view code, nex::Span span) {
        const bool one_byte = span.begin < span.end && span.end - span.begin == 1U;
        if (!one_byte || static_cast<unsigned char>(text_[span.begin]) < kAsciiLimit) {
            report(code, span.begin, "the invalid UTF-8 diagnostic must cover one non-ASCII byte");
        }
    }

    // An edge of a span: on a token boundary, one byte into a split >=, or inside a malformed
    // token.
    void check_edge(std::string_view code, std::uint32_t offset, std::string_view verb) {
        if (has_offset(offsets_.boundaries, offset) || has_offset(offsets_.splits, offset) ||
            inside_error_token(offset)) {
            return;
        }
        report(code, offset, std::format("{} inside a token", verb));
    }

    [[nodiscard]] bool inside_error_token(std::uint32_t offset) const {
        const std::optional<nex::Token> token = token_containing(tokens_, offset);
        return token && token->kind == nex::TokenKind::error;
    }

    void report(std::string_view code, std::uint64_t offset, std::string_view problem) {
        messages_.push_back(std::format("{} at offset {}: {}", code, offset, problem));
    }

    std::string_view text_;
    std::span<const nex::Token> tokens_;
    Offsets offsets_;
    std::vector<std::string> messages_;
};

// ----- The digest -----

// FNV-1a over 64-bit numbers (a byte at a time) and over text. The bytes are the ones that the
// storage checkpoint recorded (alloc_count_test pins the values): they must not change.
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

    void span(nex::LocalSpan value) noexcept {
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

// The first fields of every node: its category, its index in its arena, its alternative and span.
void digest_header(Digest& hash, std::string_view category, std::uint32_t index,
                   std::size_t alternative, nex::LocalSpan span) {
    hash.text(category);
    hash.number(index);
    hash.number(alternative);
    hash.span(span);
}

// A path: how many segments, then each.
void digest_path(Digest& hash, const SyntaxTree& tree, const nex::Path& path) {
    const auto segments = tree.list(path.segments);
    hash.number(segments.size());
    for (const nex::Span segment : segments) {
        hash.span(segment);
    }
}

// The fields of each alternative. A new alternative without an overload does not compile.
void digest_tail(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ImportPlain& /*import_plain*/) {}

void digest_tail(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::ImportAlias& alias) {
    hash.span(alias.name);
}

void digest_tail(Digest& hash, const SyntaxTree& tree, const nex::ImportList& list) {
    const auto items = tree.list(list.items);
    hash.number(items.size());
    for (const nex::ImportItem item : items) {
        hash.span(item.name);
        hash.number(item.alias.has_value() ? 1U : 0U);
        if (item.alias.has_value()) {
            hash.span(*item.alias);
        }
    }
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::ImportDecl& import,
                 std::vector<Work>& /*stack*/) {
    hash.number(import.pub ? 1U : 0U);
    digest_path(hash, tree, import.path);
    hash.number(import.tail.index());
    std::visit([&hash, &tree](const auto& tail) { digest_tail(hash, tree, tail); }, import.tail);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::TypeAlias& alias,
                 std::vector<Work>& stack) {
    hash.number(alias.pub ? 1U : 0U);
    hash.span(alias.name);
    stack.emplace_back(alias.type);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ErrorDecl& /*error_decl*/, std::vector<Work>& /*stack*/) {}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::ConstDecl& constant,
                 std::vector<Work>& stack) {
    hash.number(constant.pub ? 1U : 0U);
    hash.span(constant.name);
    hash.number(constant.type.has_value() ? 1U : 0U);
    // The type comes off the stack first, then the initializer.
    stack.emplace_back(constant.init);
    if (constant.type.has_value()) {
        stack.emplace_back(*constant.type);
    }
}

// The generic parameters of a list: the count, then each name and its constraint paths.
void digest_generics(Digest& hash, const SyntaxTree& tree, nex::GenericListId handle) {
    const nex::GenericParamList generics = tree.list(handle);
    hash.number(generics.size());
    for (const nex::GenericParam param : generics) {
        hash.span(param.name);
        const std::span<const nex::Path> constraints = tree.list(param.constraints);
        hash.number(constraints.size());
        for (const nex::Path& constraint : constraints) {
            digest_path(hash, tree, constraint);
        }
    }
}

// The fields of a signature in order: the name, the generics, the parameters, and whether there is
// a result, a from clause and a throws type.
void digest_signature(Digest& hash, const SyntaxTree& tree, const nex::FnSignature& signature) {
    hash.span(signature.name);
    digest_generics(hash, tree, signature.generics);
    const nex::ParamList params = tree.list(signature.params);
    hash.number(params.size());
    for (const nex::Param param : params) {
        hash.number(static_cast<std::uint64_t>(param.mode));
        hash.span(param.name);
    }
    hash.number(signature.result.has_value() ? 1U : 0U);
    hash.number(signature.from.has_value() ? 1U : 0U);
    if (signature.from.has_value()) {
        hash.span(signature.from->name);
        hash.number(signature.from->self ? 1U : 0U);
        hash.number(signature.from->static_data ? 1U : 0U);
    }
    hash.number(signature.throws.has_value() ? 1U : 0U);
}

// The children of a signature, to the stack in reverse source order: the parameter types, the
// result and the throws type, so the first parameter comes off first.
void push_signature_children(const SyntaxTree& tree, const nex::FnSignature& signature,
                             std::vector<Work>& stack) {
    if (signature.throws.has_value()) {
        stack.emplace_back(*signature.throws);
    }
    if (signature.result.has_value()) {
        stack.emplace_back(*signature.result);
    }
    for (const nex::Param param : std::views::reverse(tree.list(signature.params))) {
        stack.emplace_back(param.type);
    }
}

// The fields of a function, then its children in source order: the parameter types, the result, the
// throws type and the body. The stack takes the children in reverse.
void digest_data(Digest& hash, const SyntaxTree& tree, const nex::FnDecl& fn,
                 std::vector<Work>& stack) {
    hash.number(fn.pub ? 1U : 0U);
    digest_signature(hash, tree, fn.signature);
    hash.number(fn.body.index());
    std::visit([&stack](const auto id) { stack.emplace_back(id); }, fn.body);
    push_signature_children(tree, fn.signature, stack);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::TestDecl& test,
                 std::vector<Work>& stack) {
    hash.span(test.name);
    stack.emplace_back(test.body);
}

// The same node as an item and as a statement.
void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ComptimeAssert& assert_node, std::vector<Work>& stack) {
    stack.emplace_back(assert_node.condition);
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::NamedType& named,
                 std::vector<Work>& stack) {
    digest_path(hash, tree, named.path);
    const std::span<const TypeId> arguments = tree.list(named.type_args);
    hash.number(arguments.size());
    for (const TypeId argument : std::views::reverse(arguments)) {
        stack.emplace_back(argument);
    }
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/, const nex::ArrayType& array,
                 std::vector<Work>& stack) {
    // The element comes off the stack first.
    stack.emplace_back(array.length);
    stack.emplace_back(array.element);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ErrorType& /*error_type*/, std::vector<Work>& /*stack*/) {}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Literal& literal,
                 std::vector<Work>& /*stack*/) {
    hash.number(static_cast<std::uint64_t>(literal.kind));
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::PathExpr& path,
                 std::vector<Work>& /*stack*/) {
    digest_path(hash, tree, path.path);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ErrorExpr& /*error_expr*/, std::vector<Work>& /*stack*/) {}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::SelfExpr& /*self_expr*/, std::vector<Work>& /*stack*/) {}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/,
                 const nex::ContextCase& context_case, std::vector<Work>& /*stack*/) {
    hash.span(context_case.name);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/, const nex::Paren& paren,
                 std::vector<Work>& stack) {
    stack.emplace_back(paren.inner);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Unary& unary,
                 std::vector<Work>& stack) {
    hash.number(static_cast<std::uint64_t>(unary.op));
    stack.emplace_back(unary.operand);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Binary& binary,
                 std::vector<Work>& stack) {
    hash.number(static_cast<std::uint64_t>(binary.op));
    // The left operand comes off the stack first.
    stack.emplace_back(binary.rhs);
    stack.emplace_back(binary.lhs);
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::Call& call,
                 std::vector<Work>& stack) {
    const std::span<const nex::CallArg> arguments = tree.list(call.args);
    // The marks are hashed only for a call that has one, so any other call digests as it did before
    // there were marks. The bit above the count says that they follow.
    const bool marked = std::ranges::any_of(
        arguments, [](nex::CallArg argument) { return argument.marker() != nex::ArgMarker::none; });
    hash.number(arguments.size() | (marked ? std::uint64_t{1} << 32U : 0U));
    if (marked) {
        for (const nex::CallArg argument : arguments) {
            hash.number(static_cast<std::uint64_t>(argument.marker()));
        }
    }
    for (const nex::CallArg argument : std::views::reverse(arguments)) {
        stack.emplace_back(argument.value());
    }
    stack.emplace_back(call.callee);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Index& index,
                 std::vector<Work>& stack) {
    const nex::Subscript& subscript = index.subscript;
    hash.number(subscript.lower.has_value() ? 1U : 0U);
    hash.number(subscript.upper.has_value() ? 1U : 0U);
    hash.number(subscript.lower_from_end ? 1U : 0U);
    hash.number(subscript.upper_from_end ? 1U : 0U);
    hash.number(subscript.is_range ? 1U : 0U);
    // The base comes off the stack first, then the lower bound, then the upper one.
    if (subscript.upper.has_value()) {
        stack.emplace_back(*subscript.upper);
    }
    if (subscript.lower.has_value()) {
        stack.emplace_back(*subscript.lower);
    }
    stack.emplace_back(index.base);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Member& member,
                 std::vector<Work>& stack) {
    hash.span(member.name);
    stack.emplace_back(member.base);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::Propagate& propagate, std::vector<Work>& stack) {
    stack.emplace_back(propagate.operand);
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::ArrayLiteral& array,
                 std::vector<Work>& stack) {
    const std::span<const nex::ArrayElement> elements = tree.list(array.elements);
    hash.number(elements.size());
    for (const nex::ArrayElement element : std::views::reverse(elements)) {
        hash.number(element.spread ? 1U : 0U);
        stack.emplace_back(element.value);
    }
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::StructLiteral& literal,
                 std::vector<Work>& stack) {
    digest_path(hash, tree, literal.path);
    const nex::FieldInitList fields = tree.list(literal.fields);
    hash.number(fields.size());
    for (const nex::FieldInit field_init : fields) {
        hash.span(field_init.name);
    }
    for (const nex::FieldInit field_init : std::views::reverse(fields)) {
        stack.emplace_back(field_init.value);
    }
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::CatchExpr& catch_expr,
                 std::vector<Work>& stack) {
    hash.number(catch_expr.capture.has_value() ? 1U : 0U);
    if (catch_expr.capture.has_value()) {
        hash.span(*catch_expr.capture);
    }
    // The left operand comes off the stack first.
    stack.emplace_back(catch_expr.handler);
    stack.emplace_back(catch_expr.lhs);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Binding& binding,
                 std::vector<Work>& stack) {
    hash.number(static_cast<std::uint64_t>(binding.kind));
    hash.span(binding.name);
    hash.number(binding.type.has_value() ? 1U : 0U);
    // The type comes off the stack first, then the initializer.
    stack.emplace_back(binding.init);
    if (binding.type.has_value()) {
        stack.emplace_back(*binding.type);
    }
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::ConstStmt& constant,
                 std::vector<Work>& stack) {
    hash.span(constant.name);
    hash.number(constant.type.has_value() ? 1U : 0U);
    stack.emplace_back(constant.init);
    if (constant.type.has_value()) {
        stack.emplace_back(*constant.type);
    }
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/, const nex::Discard& discard,
                 std::vector<Work>& stack) {
    stack.emplace_back(discard.expr);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Assignment& assignment,
                 std::vector<Work>& stack) {
    hash.number(static_cast<std::uint64_t>(assignment.op));
    // The place comes off the stack first, then the value.
    stack.emplace_back(assignment.value);
    stack.emplace_back(assignment.place);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Return& ret,
                 std::vector<Work>& stack) {
    hash.number(ret.value.has_value() ? 1U : 0U);
    if (ret.value.has_value()) {
        stack.emplace_back(*ret.value);
    }
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/, const nex::Throw& thrown,
                 std::vector<Work>& stack) {
    stack.emplace_back(thrown.value);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ExprStmt& statement, std::vector<Work>& stack) {
    stack.emplace_back(statement.expr);
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::BlockStmt& block,
                 std::vector<Work>& stack) {
    const std::span<const nex::StmtId> statements = tree.list(block.statements);
    hash.number(statements.size());
    for (const nex::StmtId statement : std::views::reverse(statements)) {
        stack.emplace_back(statement);
    }
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ErrorStmt& /*error_stmt*/, std::vector<Work>& /*stack*/) {}

// The scrutinee, then each arm's pattern and body, in source order: the stack takes them reversed.
void digest_data(Digest& hash, const SyntaxTree& tree, const nex::Match& match,
                 std::vector<Work>& stack) {
    const std::span<const nex::Arm> arms = tree.list(match.arms);
    // The bits above the count say `take` and `edit`, so a match with neither digests as it did
    // before there were modes.
    const std::uint64_t take = match.mode == nex::AccessMode::take ? 1U : 0U;
    const std::uint64_t edit = match.mode == nex::AccessMode::edit ? 2U : 0U;
    hash.number(arms.size() | ((take | edit) << 32U));
    for (const nex::Arm arm : std::views::reverse(arms)) {
        stack.emplace_back(arm.body);
        stack.emplace_back(arm.pattern);
    }
    stack.emplace_back(match.scrutinee);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::BlockExpr& block_expr, std::vector<Work>& stack) {
    stack.emplace_back(block_expr.block);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::If& if_stmt,
                 std::vector<Work>& stack) {
    hash.number(if_stmt.else_branch.has_value() ? 1U : 0U);
    // The condition comes off the stack first, then the block, then the else.
    if (if_stmt.else_branch.has_value()) {
        stack.emplace_back(*if_stmt.else_branch);
    }
    stack.emplace_back(if_stmt.then_block);
    stack.emplace_back(if_stmt.condition);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::For& for_stmt,
                 std::vector<Work>& stack) {
    hash.number(for_stmt.wildcard ? 1U : 0U);
    hash.span(for_stmt.binding);
    stack.emplace_back(for_stmt.body);
    stack.emplace_back(for_stmt.to);
    stack.emplace_back(for_stmt.from);
}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::ErrorPattern& /*error_pattern*/, std::vector<Work>& /*stack*/) {}

void digest_data(Digest& /*digest*/, const SyntaxTree& /*syntax_tree*/,
                 const nex::WildcardPattern& /*wildcard_pattern*/, std::vector<Work>& /*stack*/) {}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/,
                 const nex::BindingPattern& binding, std::vector<Work>& /*stack*/) {
    hash.span(binding.name);
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::CasePattern& pattern,
                 std::vector<Work>& stack) {
    hash.number(pattern.leading_dot ? 1U : 0U);
    digest_path(hash, tree, pattern.path);
    hash.number(pattern.has_payload ? 1U : 0U);
    const std::span<const PatternId> payload = tree.list(pattern.payload);
    hash.number(payload.size());
    for (const PatternId element : std::views::reverse(payload)) {
        stack.emplace_back(element);
    }
}

// A function declaration is digested by the fields of its FnDecl, as before it had its own arena:
// the FnId is not hashed, so the digest depends on the content and not on where the node sits.
void digest_data(Digest& hash, const SyntaxTree& tree, nex::FnId id, std::vector<Work>& stack) {
    digest_data(hash, tree, tree.fn(id), stack);
}

// ----- Structs, enums, interfaces, impls and attributes -----

// The attributes of a list: how many, then each one's span, name, parentheses and arguments.
void digest_attributes(Digest& hash, const SyntaxTree& tree, nex::AttributeListId handle) {
    const nex::AttributeList attributes = tree.list(handle);
    hash.number(attributes.size());
    for (const nex::Attribute attribute : attributes) {
        hash.span(attribute.span);
        hash.span(attribute.name);
        hash.number(attribute.has_parens ? 1U : 0U);
        const nex::AttrArgList args = tree.list(attribute.args);
        hash.number(args.size());
        for (const nex::AttrArg arg : args) {
            hash.number(static_cast<std::uint64_t>(arg.form));
            hash.span(arg.span);
            digest_path(hash, tree, arg.path);
        }
    }
}

// The count of the conformances, then each path: with one or none, the numbers that the digest of
// an optional path gave.
void digest_conformances(Digest& hash, const SyntaxTree& tree, nex::ConstraintListId handle) {
    const std::span<const nex::Path> conformances = tree.list(handle);
    hash.number(conformances.size());
    for (const nex::Path& conformance : conformances) {
        digest_path(hash, tree, conformance);
    }
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::AttributedDecl& wrapper,
                 std::vector<Work>& stack) {
    digest_attributes(hash, tree, wrapper.attributes);
    stack.emplace_back(wrapper.inner);
}

// A struct is digested by its fields, as a function is by its FnDecl: its StructId is not hashed.
void digest_data(Digest& hash, const SyntaxTree& tree, nex::StructId id, std::vector<Work>& stack) {
    const nex::StructDecl& declaration = tree.struct_decl(id);
    hash.number(declaration.pub ? 1U : 0U);
    hash.span(declaration.name);
    digest_generics(hash, tree, declaration.generics);
    digest_conformances(hash, tree, declaration.conformances);
    const std::span<const MemberId> members = tree.list(declaration.members);
    hash.number(members.size());
    for (const MemberId member : std::views::reverse(members)) {
        stack.emplace_back(member);
    }
}

void digest_data(Digest& hash, const SyntaxTree& tree, nex::EnumId id, std::vector<Work>& stack) {
    const nex::EnumDecl& declaration = tree.enum_decl(id);
    hash.number(declaration.pub ? 1U : 0U);
    hash.span(declaration.name);
    digest_generics(hash, tree, declaration.generics);
    digest_conformances(hash, tree, declaration.conformances);
    const nex::EnumCaseList cases = tree.list(declaration.cases);
    hash.number(cases.size());
    std::vector<TypeId> payloads;
    for (const nex::EnumCase enum_case : cases) {
        hash.span(enum_case.name);
        const std::span<const TypeId> types = tree.list(enum_case.payload);
        hash.number(types.size());
        // Hashed only where it is written, so that an enum without `from` keeps its digest.
        if (enum_case.from) {
            hash.number(1U);
        }
        payloads.insert(payloads.end(), types.begin(), types.end());
    }
    // The methods are hashed where there are some, so that an enum without them keeps its digest.
    const std::span<const MemberId> methods = tree.list(declaration.methods);
    if (!methods.empty()) {
        hash.number(methods.size());
    }
    for (const MemberId method : std::views::reverse(methods)) {
        stack.emplace_back(method);
    }
    for (const TypeId payload : std::views::reverse(payloads)) {
        stack.emplace_back(payload);
    }
}

void digest_data(Digest& hash, const SyntaxTree& tree, nex::InterfaceId id,
                 std::vector<Work>& stack) {
    const nex::InterfaceDecl& declaration = tree.interface_decl(id);
    hash.number(declaration.pub ? 1U : 0U);
    hash.span(declaration.name);
    const std::span<const SigId> sigs = tree.list(declaration.sigs);
    hash.number(sigs.size());
    for (const SigId sig : std::views::reverse(sigs)) {
        stack.emplace_back(sig);
    }
}

void digest_data(Digest& hash, const SyntaxTree& tree, nex::ImplId id, std::vector<Work>& stack) {
    const nex::ImplDecl& declaration = tree.impl_decl(id);
    digest_path(hash, tree, declaration.path);
    const std::span<const MemberId> methods = tree.list(declaration.methods);
    hash.number(methods.size());
    for (const MemberId method : std::views::reverse(methods)) {
        stack.emplace_back(method);
    }
    stack.emplace_back(declaration.type);
}

void digest_data(Digest& hash, const SyntaxTree& /*syntax_tree*/, const nex::Field& field,
                 std::vector<Work>& stack) {
    hash.number(field.pub ? 1U : 0U);
    hash.span(field.name);
    hash.number(field.default_value.has_value() ? 1U : 0U);
    // The type comes off the stack first, then the default.
    if (field.default_value.has_value()) {
        stack.emplace_back(*field.default_value);
    }
    stack.emplace_back(field.type);
}

void digest_data(Digest& hash, const SyntaxTree& tree, const nex::MethodDecl& method,
                 std::vector<Work>& stack) {
    hash.number(static_cast<std::uint64_t>(method.receiver));
    digest_data(hash, tree, tree.fn(method.fn), stack);
}

void digest_data(Digest& /*hash*/, const SyntaxTree& /*syntax_tree*/, const nex::DropBlock& block,
                 std::vector<Work>& stack) {
    stack.emplace_back(block.body);
}

// The node of each arena: its header, then the fields of its alternative.
void digest_node(Digest& hash, const SyntaxTree& tree, DeclId id, std::vector<Work>& stack) {
    const nex::DeclNode& node = tree.decl(id);
    digest_header(hash, "decl", id.index, node.data.index(), node.span);
    std::visit([&hash, &tree, &stack](const auto& data) { digest_data(hash, tree, data, stack); },
               node.data);
}

void digest_node(Digest& hash, const SyntaxTree& tree, TypeId id, std::vector<Work>& stack) {
    const nex::TypeNode& node = tree.type(id);
    digest_header(hash, "type", id.index, node.data.index(), node.span);
    std::visit([&hash, &tree, &stack](const auto& data) { digest_data(hash, tree, data, stack); },
               node.data);
}

void digest_node(Digest& hash, const SyntaxTree& tree, ExprId id, std::vector<Work>& stack) {
    const nex::ExprNode& node = tree.expr(id);
    digest_header(hash, "expr", id.index, node.data.index(), node.span);
    std::visit([&hash, &tree, &stack](const auto& data) { digest_data(hash, tree, data, stack); },
               node.data);
}

void digest_node(Digest& hash, const SyntaxTree& tree, StmtId id, std::vector<Work>& stack) {
    const nex::StmtNode& node = tree.stmt(id);
    digest_header(hash, "stmt", id.index, node.data.index(), node.span);
    std::visit([&hash, &tree, &stack](const auto& data) { digest_data(hash, tree, data, stack); },
               node.data);
}

void digest_node(Digest& hash, const SyntaxTree& tree, MemberId id, std::vector<Work>& stack) {
    const nex::MemberNode& node = tree.member(id);
    digest_header(hash, "member", id.index, node.data.index(), node.span);
    digest_attributes(hash, tree, node.attributes);
    std::visit([&hash, &tree, &stack](const auto& data) { digest_data(hash, tree, data, stack); },
               node.data);
}

void digest_node(Digest& hash, const SyntaxTree& tree, SigId id, std::vector<Work>& stack) {
    const nex::SigNode& node = tree.sig(id);
    digest_header(hash, "sig", id.index, 0, node.span);
    hash.number(static_cast<std::uint64_t>(node.data.receiver));
    digest_signature(hash, tree, node.data.signature);
    push_signature_children(tree, node.data.signature, stack);
}

void digest_node(Digest& hash, const SyntaxTree& tree, PatternId id, std::vector<Work>& stack) {
    const nex::PatternNode& node = tree.pattern(id);
    digest_header(hash, "pattern", id.index, node.data.index(), node.span);
    std::visit([&hash, &tree, &stack](const auto& data) { digest_data(hash, tree, data, stack); },
               node.data);
}

}  // namespace

std::vector<std::string> validate_syntax(const SyntaxTree& tree, std::string_view text,
                                         std::span<const nex::Token> tokens,
                                         nex::FileId source_file) {
    std::vector<std::string> problems = token_problems(tokens, text.size());
    if (!problems.empty()) {
        return problems;
    }
    SyntaxChecker checker{tree, text, tokens, source_file};
    return checker.run();
}

std::vector<std::string> validate_diagnostics(std::string_view text,
                                              std::span<const nex::Token> tokens,
                                              std::span<const nex::Diagnostic> diagnostics) {
    DiagnosticChecker checker{text, tokens};
    checker.check_all(diagnostics);
    return checker.take();
}

namespace {

// The error nodes of a tree that stand for skipped tokens (ErrorDecl and ErrorStmt), as spans, in
// source order. The arenas hold exactly the nodes that items() reaches.
[[nodiscard]] std::vector<nex::Span> skipped_regions(const SyntaxTree& tree) {
    std::vector<nex::Span> regions;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        const nex::DeclNode& node = tree.decl(DeclId{.index = index});
        if (std::holds_alternative<nex::ErrorDecl>(node.data)) {
            regions.push_back(tree.span(node.span));
        }
    }
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        const nex::StmtNode& node = tree.stmt(StmtId{.index = index});
        if (std::holds_alternative<nex::ErrorStmt>(node.data)) {
            regions.push_back(tree.span(node.span));
        }
    }
    std::ranges::sort(regions, {}, &nex::Span::begin);
    return regions;
}

[[nodiscard]] bool is_syntax_code(nex::DiagnosticCode code) noexcept {
    return code.number() >= 102U && code.number() <= 104U;
}

// The begin of the first token at or after offset that is not a line break: how far past the end of
// an error node a diagnostic of its region may lie (the line break that ended the statement, or the
// token that ended the body).
[[nodiscard]] std::uint32_t next_token_begin(std::span<const nex::Token> tokens,
                                             std::uint32_t offset) {
    auto found = std::ranges::lower_bound(tokens, offset, std::ranges::less{}, &nex::Token::begin);
    while (found != tokens.end() && found->kind == nex::TokenKind::nl) {
        ++found;
    }
    return found == tokens.end() ? offset : found->begin;
}

// The tokens that the error nodes stand for: the tokens that overlap each region, the one that
// holds its begin (a split >= begins before it) and every token that begins before its end. The eof
// is no token of a region. The nodes must not overlap, their tokens add up to what the parse says
// it skipped, and there are no more of them than regions entered.
void check_regions(std::span<const nex::Span> regions, std::span<const nex::Token> tokens,
                   const nex::ParseStats& stats, std::vector<std::string>& problems) {
    std::uint64_t covered = 0;
    for (std::size_t index = 0; index < regions.size(); ++index) {
        const nex::Span region = regions[index];
        if (index > 0 && regions[index - 1].end > region.begin) {
            problems.push_back(
                std::format("error node at offset {} overlaps the one before it", region.begin));
        }
        auto token =
            std::ranges::upper_bound(tokens, region.begin, std::ranges::less{}, &nex::Token::begin);
        if (token != tokens.begin() && std::prev(token)->end > region.begin) {
            --token;
        }
        for (; token != tokens.end() && token->begin < region.end; ++token) {
            covered += token->kind == nex::TokenKind::eof ? 0U : 1U;
        }
    }
    if (covered != stats.tokens_skipped) {
        problems.push_back(
            std::format("the error nodes cover {} tokens, and the parse says it skipped {}",
                        covered, stats.tokens_skipped));
    }
    if (regions.size() > stats.error_regions) {
        problems.push_back(std::format("{} error nodes, and the parse entered {} regions",
                                       regions.size(), stats.error_regions));
    }
}

// One syntax diagnostic: not at a malformed token, and in an error node (or at the start of the
// token after it).
void check_syntax_diagnostic(const nex::Span& span, std::span<const nex::Span> regions,
                             std::span<const nex::Token> tokens,
                             std::vector<std::string>& problems) {
    const std::optional<nex::Token> at = token_containing(tokens, span.begin);
    const auto exact =
        std::ranges::lower_bound(tokens, span.begin, std::ranges::less{}, &nex::Token::begin);
    if (!at && exact != tokens.end() && exact->begin == span.begin &&
        exact->kind == nex::TokenKind::error) {
        problems.push_back(
            std::format("the syntax diagnostic at offset {} is at a malformed token", span.begin));
    }
    // The error node that begins last at or before the offset: the regions are disjoint, so no
    // other can hold it.
    const auto holder =
        std::ranges::upper_bound(regions, span.begin, std::ranges::less{}, &nex::Span::begin);
    const bool inside =
        holder != regions.begin() && span.begin <= next_token_begin(tokens, std::prev(holder)->end);
    if (!inside) {
        problems.push_back(
            std::format("the syntax diagnostic at offset {} is in no error node", span.begin));
    }
}

// Whether a malformed token of the lexer lies in the span: its NX0101 is the diagnostic of the
// node.
[[nodiscard]] bool holds_malformed_token(const nex::Span& region,
                                         std::span<const nex::Token> tokens) {
    auto token =
        std::ranges::upper_bound(tokens, region.begin, std::ranges::less{}, &nex::Token::begin);
    if (token != tokens.begin() && std::prev(token)->end > region.begin) {
        --token;
    }
    for (; token != tokens.end() && token->begin < region.end; ++token) {
        if (token->kind == nex::TokenKind::error) {
            return true;
        }
    }
    return false;
}

// The error node that a syntax diagnostic at offset belongs to: the one that holds the offset, and
// the one before it, at whose end the diagnostic may be (a body that is not closed is reported at
// the token that ends it, which is also the first token of the next region). The earlier one takes
// the diagnostic if it has none yet. The flags are a vector<bool>, which has no contiguous storage,
// so std::span cannot view them.
[[nodiscard]] std::optional<std::size_t> region_of(std::span<const nex::Span> regions,
                                                   std::span<const nex::Token> tokens,
                                                   std::uint32_t offset,
                                                   const std::vector<bool>& has_diagnostic) {
    const auto holder =
        std::ranges::upper_bound(regions, offset, std::ranges::less{}, &nex::Span::begin);
    if (holder == regions.begin()) {
        return std::nullopt;
    }
    const auto last = static_cast<std::size_t>(std::prev(holder) - regions.begin());
    const bool inside = offset < regions[last].end;
    std::optional<std::size_t> before;
    if (!inside) {
        before = last;
    } else if (last > 0) {
        before = last - 1;
    }
    const bool at_end_of_before =
        before.has_value() && offset <= next_token_begin(tokens, regions[*before].end);
    const bool before_is_open = at_end_of_before && !has_diagnostic.at(*before) &&
                                !(inside && holds_malformed_token(regions[*before], tokens));
    if (before_is_open) {
        return before;
    }
    if (inside) {
        return last;
    }
    return at_end_of_before ? before : std::nullopt;
}

// The inverse of the rule that a diagnostic lies in an error node: every error node (ErrorDecl,
// ErrorStmt) has a reason to be there. It holds a syntax diagnostic (its own, in it or at the token
// after it), or a malformed token, or it is one of the silent regions that the parser counts: the
// rest of a mistake that a region before it has reported. A silent region follows a region that
// has a diagnostic or a malformed token, so there are no more of them than of those.
void check_silent_regions(std::span<const nex::Span> regions, std::span<const nex::Token> tokens,
                          std::span<const nex::Diagnostic> diagnostics,
                          const nex::ParseStats& stats, std::vector<std::string>& problems) {
    std::vector<bool> has_diagnostic(regions.size(), false);
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
        if (span == nullptr || !is_syntax_code(diagnostic.code)) {
            continue;
        }
        const std::optional<std::size_t> owner =
            region_of(regions, tokens, span->begin, has_diagnostic);
        if (owner) {
            has_diagnostic.at(*owner) = true;
        }
    }
    std::uint64_t explained = 0;
    std::uint64_t unexplained = 0;
    for (std::size_t index = 0; index < regions.size(); ++index) {
        if (has_diagnostic.at(index) || holds_malformed_token(regions[index], tokens)) {
            ++explained;
        } else {
            ++unexplained;
        }
    }
    if (unexplained > stats.silent_regions) {
        problems.push_back(std::format("{} error nodes have no diagnostic and no malformed token, "
                                       "and the parse counts {} silent regions",
                                       unexplained, stats.silent_regions));
    }
    if (stats.silent_regions > explained) {
        problems.push_back(std::format(
            "{} silent regions, and {} error nodes with a diagnostic or a malformed token",
            stats.silent_regions, explained));
    }
}

// Whether the tree holds an error node of any kind.
[[nodiscard]] bool has_error_node(const SyntaxTree& tree) {
    const auto any_error = [](std::uint32_t count, const auto& is_error) {
        for (std::uint32_t index = 0; index < count; ++index) {
            if (is_error(index)) {
                return true;
            }
        }
        return false;
    };
    return any_error(tree.decl_count(),
                     [&tree](std::uint32_t index) {
                         return std::holds_alternative<nex::ErrorDecl>(
                             tree.decl(DeclId{.index = index}).data);
                     }) ||
           any_error(tree.stmt_count(),
                     [&tree](std::uint32_t index) {
                         return std::holds_alternative<nex::ErrorStmt>(
                             tree.stmt(StmtId{.index = index}).data);
                     }) ||
           any_error(tree.expr_count(),
                     [&tree](std::uint32_t index) {
                         return std::holds_alternative<nex::ErrorExpr>(
                             tree.expr(ExprId{.index = index}).data);
                     }) ||
           any_error(tree.type_count(),
                     [&tree](std::uint32_t index) {
                         return std::holds_alternative<nex::ErrorType>(
                             tree.type(TypeId{.index = index}).data);
                     }) ||
           any_error(tree.pattern_count(), [&tree](std::uint32_t index) {
               return std::holds_alternative<nex::ErrorPattern>(
                   tree.pattern(PatternId{.index = index}).data);
           });
}

}  // namespace

std::vector<std::string> validate_recovery(const SyntaxTree& tree,
                                           std::span<const nex::Token> tokens,
                                           std::span<const nex::Diagnostic> diagnostics,
                                           const nex::ParseStats& stats) {
    std::vector<std::string> problems;
    const std::vector<nex::Span> regions = skipped_regions(tree);
    check_regions(regions, tokens, stats, problems);
    check_silent_regions(regions, tokens, diagnostics, stats, problems);
    if (diagnostics.empty() && has_error_node(tree)) {
        problems.emplace_back("the tree has an error node and the parse has no diagnostic");
    }
    std::uint64_t syntax_diagnostics = 0;
    std::uint32_t previous = 0;
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
        if (span == nullptr) {
            continue;
        }
        if (span->begin < previous) {
            problems.push_back(
                std::format("the diagnostic at offset {} is not in ascending order", span->begin));
        }
        previous = span->begin;
        if (is_syntax_code(diagnostic.code)) {
            ++syntax_diagnostics;
            check_syntax_diagnostic(*span, regions, tokens, problems);
        }
    }
    if (syntax_diagnostics > stats.error_regions) {
        problems.push_back(std::format("{} syntax diagnostics, and the parse entered {} regions",
                                       syntax_diagnostics, stats.error_regions));
    }
    return problems;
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
    for (const DeclId item : std::views::reverse(tree.items())) {
        stack.emplace_back(item);
    }
    while (!stack.empty()) {
        const Work work = stack.back();
        stack.pop_back();
        std::visit([&hash, &tree, &stack](const auto id) { digest_node(hash, tree, id, stack); },
                   work);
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
