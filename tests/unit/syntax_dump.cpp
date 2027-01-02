// The canonical dump of a syntax tree (slice 3, step 4b). See syntax_dump.hpp. The printer keeps an
// explicit stack of the nodes still to print: no function calls itself.
#include "syntax_dump.hpp"

#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_kinds.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <optional>
#include <ostream>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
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
using nex::Span;
using nex::StmtId;
using nex::SyntaxTree;
using nex::TypeId;

// A node to print: one of the arenas that have spans.
using Work = std::variant<DeclId, TypeId, ExprId, StmtId, PatternId, MemberId, SigId>;

// A node still to print, and how deep it is.
struct Frame {
    Work work;
    std::size_t depth = 0;
};

// The line of one node, its span, and its children in source order.
struct Entry {
    std::string line;
    Span span;
    std::vector<Work> children;
};

[[nodiscard]] constexpr std::string_view literal_name(nex::LiteralKind kind) noexcept {
    switch (kind) {
        case nex::LiteralKind::integer:
            return "integer";
        case nex::LiteralKind::floating:
            return "floating";
        case nex::LiteralKind::string:
            return "string";
        case nex::LiteralKind::boolean_true:
            return "boolean_true";
        case nex::LiteralKind::boolean_false:
            return "boolean_false";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view unary_text(nex::UnaryOp op) noexcept {
    switch (op) {
        case nex::UnaryOp::negate:
            return "-";
        case nex::UnaryOp::logical_not:
            return "!";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view binary_text(nex::BinaryOp op) noexcept {
    switch (op) {
        case nex::BinaryOp::multiply:
            return "*";
        case nex::BinaryOp::divide:
            return "/";
        case nex::BinaryOp::remainder:
            return "%";
        case nex::BinaryOp::add:
            return "+";
        case nex::BinaryOp::subtract:
            return "-";
        case nex::BinaryOp::equal:
            return "==";
        case nex::BinaryOp::not_equal:
            return "!=";
        case nex::BinaryOp::less:
            return "<";
        case nex::BinaryOp::less_equal:
            return "<=";
        case nex::BinaryOp::greater:
            return ">";
        case nex::BinaryOp::greater_equal:
            return ">=";
        case nex::BinaryOp::logical_and:
            return "&&";
        case nex::BinaryOp::logical_or:
            return "||";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view assign_text(nex::AssignOp op) noexcept {
    switch (op) {
        case nex::AssignOp::assign:
            return "=";
        case nex::AssignOp::add:
            return "+=";
        case nex::AssignOp::subtract:
            return "-=";
        case nex::AssignOp::multiply:
            return "*=";
        case nex::AssignOp::divide:
            return "/=";
        case nex::AssignOp::remainder:
            return "%=";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view receiver_text(nex::Receiver receiver) noexcept {
    switch (receiver) {
        case nex::Receiver::none:
            return "none";
        case nex::Receiver::read:
            return "read";
        case nex::Receiver::edit:
            return "edit";
        case nex::Receiver::take:
            return "take";
        case nex::Receiver::static_fn:
            return "static";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view form_text(nex::AttrArgForm form) noexcept {
    switch (form) {
        case nex::AttrArgForm::path:
            return "path";
        case nex::AttrArgForm::integer:
            return "int";
        case nex::AttrArgForm::string:
            return "string";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view mode_text(nex::AccessMode mode) noexcept {
    switch (mode) {
        case nex::AccessMode::implicit_read:
            return "implicit";
        case nex::AccessMode::read:
            return "read";
        case nex::AccessMode::edit:
            return "edit";
        case nex::AccessMode::take:
            return "take";
    }
    std::unreachable();
}

// The text of a span, or nothing when the span does not lie in the text (a planted tree).
[[nodiscard]] std::string_view spelling(std::string_view text, Span span) noexcept {
    if (span.begin > span.end || span.end > text.size()) {
        return {};
    }
    return text.substr(span.begin, span.end - span.begin);
}

// The printer. It writes the header (when asked), then the items, and then each node with its
// children, from an explicit stack that holds the nodes still to print in reverse source order.
class Printer {
public:
    Printer(const SyntaxTree& syntax, std::string_view text, DumpOptions options)
        : tree_{syntax}, text_{text}, options_{options} {}

    [[nodiscard]] std::string run() {
        if (options_.header) {
            out_ = std::format(
                "tree file={}:{} items={} decls={} stmts={} exprs={} types={} patterns={}\n",
                tree().file().index, tree().file().revision, tree().items().size(),
                tree().decl_count(), tree().stmt_count(), tree().expr_count(), tree().type_count(),
                tree().pattern_count());
        }
        for (const DeclId item : std::views::reverse(tree().items())) {
            stack_.push_back(Frame{.work = Work{item}, .depth = 0});
        }
        while (!stack_.empty()) {
            const Frame frame = stack_.back();
            stack_.pop_back();
            std::visit([this, &frame](const auto id) { this->print(id, frame.depth); }, frame.work);
        }
        return std::move(out_);
    }

private:
    [[nodiscard]] const SyntaxTree& tree() const noexcept { return tree_.get(); }

    // Whether a field with this label is printed.
    [[nodiscard]] bool shown(std::string_view label) const noexcept {
        return label != options_.omit;
    }

    // ----- The nodes -----

    void print(DeclId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing declaration #{}>", id.index));
            return;
        }
        emit(depth, entry_of("decl", id.index, tree().decl(id)));
    }

    void print(TypeId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing type #{}>", id.index));
            return;
        }
        emit(depth, entry_of("type", id.index, tree().type(id)));
    }

    void print(ExprId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing expr #{}>", id.index));
            return;
        }
        emit(depth, entry_of("expr", id.index, tree().expr(id)));
    }

    void print(StmtId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing stmt #{}>", id.index));
            return;
        }
        emit(depth, entry_of("stmt", id.index, tree().stmt(id)));
    }

    // A member prints its attributes on its line, when it has any, as an attributed declaration
    // does.
    void print(MemberId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing member #{}>", id.index));
            return;
        }
        const nex::MemberNode& node = tree().member(id);
        Entry entry = entry_of("member", id.index, node);
        if (node.attributes.count != 0) {
            field(entry, "attributes", attributes_of(node.attributes));
        }
        emit(depth, entry);
    }

    void print(SigId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing signature #{}>", id.index));
            return;
        }
        const nex::SigNode& node = tree().sig(id);
        const Span span = tree().span(node.span);
        Entry entry{
            .line = head_of("sig", id.index, span, "MethodSig"), .span = span, .children = {}};
        field(entry, "receiver", receiver_text(node.data.receiver));
        describe_signature(node.data.signature, entry);
        emit(depth, entry);
    }

    void print(PatternId id, std::size_t depth) {
        if (!tree().contains(id)) {
            emit_text(depth, std::format("<missing pattern #{}>", id.index));
            return;
        }
        emit(depth, entry_of("pattern", id.index, tree().pattern(id)));
    }

    // The line of a node: category, kind, and (with offsets) index and span; then its fields and
    // its children.
    template <typename Node>
    [[nodiscard]] Entry entry_of(std::string_view category, std::uint32_t index,
                                 const Node& node) const {
        const Span span = tree().span(node.span);
        Entry entry{.line = {}, .span = span, .children = {}};
        std::visit(
            [this, &entry, span, category, index](const auto& data) {
                entry.line = head_of(category, index, span, kind_of(data));
                this->describe(data, entry);
            },
            node.data);
        return entry;
    }

    [[nodiscard]] std::string head_of(std::string_view category, std::uint32_t index, Span span,
                                      std::string_view kind) const {
        if (!options_.offsets) {
            return std::format("{} {}", category, kind);
        }
        return std::format("{} #{} {} {}..{}", category, index, kind, span.begin, span.end);
    }

    // Writes a node's line at its depth, and queues its children one level down, so that the first
    // child is the next node printed.
    void emit(std::size_t depth, const Entry& entry) {
        emit_text(depth, entry.line);
        for (const Work child : std::views::reverse(entry.children)) {
            stack_.push_back(Frame{.work = child, .depth = depth + 1});
        }
    }

    void emit_text(std::size_t depth, std::string_view line) {
        out_.append(depth * 2U, ' ');
        out_ += line;
        out_ += '\n';
    }

    // Queues an expression as a child of an entry, unless its label is left out.
    void child(Entry& entry, std::string_view label, ExprId id) const {
        if (shown(label)) {
            entry.children.emplace_back(id);
        }
    }

    // The shape of a subscript: L and U stand for the bounds, ^ for from-end, .. for a range.
    [[nodiscard]] static std::string subscript_text(const nex::Subscript& subscript) {
        std::string text;
        if (subscript.lower.has_value()) {
            text += subscript.lower_from_end ? "^L" : "L";
        }
        if (subscript.is_range) {
            text += "..";
        }
        if (subscript.upper.has_value()) {
            text += subscript.upper_from_end ? "^U" : "U";
        }
        return text;
    }

    // Adds " label=value" to the line of an entry, unless the label is left out.
    void field(Entry& entry, std::string_view label, std::string_view value) const {
        if (shown(label)) {
            entry.line += std::format(" {}={}", label, value);
        }
    }

    // ----- The fields of each kind: one overload per alternative -----

    void describe(const nex::ImportDecl& import, Entry& entry) const {
        field(entry, "pub", import.pub ? "true" : "false");
        field(entry, "path", names_of(import.path));
        field(entry, "tail",
              std::visit([this](const auto& tail) { return this->tail_text(tail); }, import.tail));
    }

    // The text of each tail alternative. The plain one reads no state, so it is static.
    [[nodiscard]] static std::string tail_text(const nex::ImportPlain& /*import_plain*/) {
        return "plain";
    }

    [[nodiscard]] std::string tail_text(const nex::ImportAlias& alias) const {
        return "as " + name_at(alias.name);
    }

    [[nodiscard]] std::string tail_text(const nex::ImportList& list) const {
        return "list" + items_of(list.items);
    }

    void describe(const nex::TypeAlias& alias, Entry& entry) const {
        field(entry, "pub", alias.pub ? "true" : "false");
        field(entry, "name", name_at(alias.name));
        if (shown("type")) {
            entry.children.emplace_back(alias.type);
        }
    }

    static void describe(const nex::ErrorDecl& /*error_decl*/, Entry& /*entry*/) {}

    void describe(const nex::ConstDecl& constant, Entry& entry) const {
        field(entry, "pub", constant.pub ? "true" : "false");
        field(entry, "name", name_at(constant.name));
        if (constant.type.has_value() && shown("type")) {
            entry.children.emplace_back(*constant.type);
        }
        child(entry, "init", constant.init);
    }

    // A function declaration is the node of the function arena that its FnId names: its line and
    // its children are those of the FnDecl.
    void describe(nex::FnId id, Entry& entry) const {
        if (!tree().contains(id)) {
            entry.line += std::format(" <missing function #{}>", id.index);
            return;
        }
        describe(tree().fn(id), entry);
    }

    // A function: its signature, then its body. The result, the throws type and the body have
    // labels of their own.
    void describe(const nex::FnDecl& fn, Entry& entry) const {
        field(entry, "pub", fn.pub ? "true" : "false");
        describe_signature(fn.signature, entry);
        field(entry, "body", fn.body.index() == 0 ? "block" : "expression");
        if (shown("body")) {
            std::visit([&entry](const auto id) { entry.children.emplace_back(id); }, fn.body);
        }
    }

    // The name, the generics and parameters as text, then the children in source order: the
    // parameter types and the result and throws types. The parameter types go with the parameter
    // list, under its label, as the arguments of a call go with its argument list, so that adding
    // or reordering a parameter changes one label. The signature of a function, a method and a
    // method signature is printed alike.
    void describe_signature(const nex::FnSignature& signature, Entry& entry) const {
        field(entry, "name", name_at(signature.name));
        field(entry, "generics", generics_of(signature.generics));
        field(entry, "params", params_of(signature.params));
        if (tree().contains(signature.params) && shown("params")) {
            for (const nex::Param param : tree().list(signature.params)) {
                entry.children.emplace_back(param.type);
            }
        }
        if (signature.result.has_value() && shown("result")) {
            entry.children.emplace_back(*signature.result);
        }
        if (signature.from.has_value()) {
            field(entry, "from",
                  signature.from->self ? std::string{"self"} : name_at(signature.from->name));
        }
        if (signature.throws.has_value() && shown("throws")) {
            entry.children.emplace_back(*signature.throws);
        }
    }

    void describe(const nex::TestDecl& test, Entry& entry) const {
        field(entry, "name", name_at(test.name));
        if (shown("body")) {
            entry.children.emplace_back(test.body);
        }
    }

    // The attributes, then the declaration that they belong to.
    void describe(const nex::AttributedDecl& wrapper, Entry& entry) const {
        field(entry, "attributes", attributes_of(wrapper.attributes));
        if (shown("item")) {
            entry.children.emplace_back(wrapper.inner);
        }
    }

    // A struct, an enum, an interface and an impl are the nodes of their own arenas that the
    // declaration's ID names: their line and their children are those of the payload.
    void describe(nex::StructId id, Entry& entry) const {
        if (!tree().contains(id)) {
            entry.line += std::format(" <missing struct #{}>", id.index);
            return;
        }
        const nex::StructDecl& declaration = tree().struct_decl(id);
        field(entry, "pub", declaration.pub ? "true" : "false");
        field(entry, "name", name_at(declaration.name));
        field(entry, "generics", generics_of(declaration.generics));
        field(entry, "conformance", conformances_of(declaration.conformances));
        members_of(declaration.members, "members", entry);
    }

    void describe(nex::EnumId id, Entry& entry) const {
        if (!tree().contains(id)) {
            entry.line += std::format(" <missing enum #{}>", id.index);
            return;
        }
        const nex::EnumDecl& declaration = tree().enum_decl(id);
        field(entry, "pub", declaration.pub ? "true" : "false");
        field(entry, "name", name_at(declaration.name));
        field(entry, "generics", generics_of(declaration.generics));
        field(entry, "conformance", conformances_of(declaration.conformances));
        cases_of(declaration.cases, entry);
        if (declaration.methods.count != 0) {
            members_of(declaration.methods, "methods", entry);
        }
    }

    void describe(nex::InterfaceId id, Entry& entry) const {
        if (!tree().contains(id)) {
            entry.line += std::format(" <missing interface #{}>", id.index);
            return;
        }
        const nex::InterfaceDecl& declaration = tree().interface_decl(id);
        field(entry, "pub", declaration.pub ? "true" : "false");
        field(entry, "name", name_at(declaration.name));
        if (!shown("sigs")) {
            return;
        }
        if (!tree().contains(declaration.sigs)) {
            entry.line += " sigs=<bad list>";
            return;
        }
        const std::span<const SigId> sigs = tree().list(declaration.sigs);
        entry.line += std::format(" sigs={}", sigs.size());
        for (const SigId sig : sigs) {
            entry.children.emplace_back(sig);
        }
    }

    void describe(nex::ImplId id, Entry& entry) const {
        if (!tree().contains(id)) {
            entry.line += std::format(" <missing impl #{}>", id.index);
            return;
        }
        const nex::ImplDecl& declaration = tree().impl_decl(id);
        field(entry, "path", names_of(declaration.path));
        if (shown("type")) {
            entry.children.emplace_back(declaration.type);
        }
        members_of(declaration.methods, "methods", entry);
    }

    void describe(const nex::Field& field_node, Entry& entry) const {
        field(entry, "pub", field_node.pub ? "true" : "false");
        field(entry, "name", name_at(field_node.name));
        if (shown("type")) {
            entry.children.emplace_back(field_node.type);
        }
        if (field_node.default_value.has_value() && shown("default")) {
            entry.children.emplace_back(*field_node.default_value);
        }
    }

    // The receiver, then the function as a function declaration prints it.
    void describe(const nex::MethodDecl& method, Entry& entry) const {
        field(entry, "receiver", receiver_text(method.receiver));
        if (!tree().contains(method.fn)) {
            entry.line += std::format(" <missing function #{}>", method.fn.index);
            return;
        }
        describe(tree().fn(method.fn), entry);
    }

    void describe(const nex::DropBlock& block, Entry& entry) const {
        if (shown("body")) {
            entry.children.emplace_back(block.body);
        }
    }

    void describe(const nex::NamedType& named, Entry& entry) const {
        field(entry, "path", names_of(named.path));
        if (!shown("args")) {
            return;
        }
        if (!tree().contains(named.type_args)) {
            entry.line += " args=<bad list>";
            return;
        }
        const std::span<const TypeId> arguments = tree().list(named.type_args);
        entry.line += std::format(" args={}", arguments.size());
        for (const TypeId argument : arguments) {
            entry.children.emplace_back(argument);
        }
    }

    void describe(const nex::ArrayType& array, Entry& entry) const {
        if (shown("element")) {
            entry.children.emplace_back(array.element);
        }
        if (shown("length")) {
            entry.children.emplace_back(array.length);
        }
    }

    static void describe(const nex::ErrorType& /*error_type*/, Entry& /*entry*/) {}

    void describe(const nex::Literal& literal, Entry& entry) const {
        field(entry, "kind", literal_name(literal.kind));
        field(entry, "spelling", std::format("{:?}", spelling(text_, entry.span)));
    }

    void describe(const nex::PathExpr& path, Entry& entry) const {
        field(entry, "path", names_of(path.path));
    }

    static void describe(const nex::ErrorExpr& /*error_expr*/, Entry& /*entry*/) {}

    static void describe(const nex::SelfExpr& /*self_expr*/, Entry& /*entry*/) {}

    void describe(const nex::ContextCase& context_case, Entry& entry) const {
        field(entry, "name", name_at(context_case.name));
    }

    void describe(const nex::Paren& paren, Entry& entry) const {
        child(entry, "inner", paren.inner);
    }

    void describe(const nex::Unary& unary, Entry& entry) const {
        field(entry, "op", unary_text(unary.op));
        child(entry, "operand", unary.operand);
    }

    void describe(const nex::Binary& binary, Entry& entry) const {
        field(entry, "op", binary_text(binary.op));
        child(entry, "lhs", binary.lhs);
        child(entry, "rhs", binary.rhs);
    }

    void describe(const nex::Call& call, Entry& entry) const {
        child(entry, "callee", call.callee);
        if (!shown("args")) {
            return;
        }
        if (!tree().contains(call.args)) {
            entry.line += " args=<bad list>";
            return;
        }
        const std::span<const nex::CallArg> arguments = tree().list(call.args);
        entry.line += std::format(" args={}", arguments.size());
        std::string marks;
        for (const nex::CallArg argument : arguments) {
            marks += marks.empty() ? "" : ",";
            if (argument.marker() == nex::ArgMarker::edit) {
                marks += "edit";
            } else if (argument.marker() == nex::ArgMarker::take) {
                marks += "take";
            } else {
                marks += "value";
            }
            entry.children.emplace_back(argument.value());
        }
        // Listed only where an argument is marked, so that any other call reads as it did.
        const bool marked = std::ranges::any_of(arguments, [](nex::CallArg argument) {
            return argument.marker() != nex::ArgMarker::none;
        });
        if (marked && shown("marks")) {
            entry.line += std::format(" marks=[{}]", marks);
        }
    }

    void describe(const nex::Index& index, Entry& entry) const {
        child(entry, "base", index.base);
        const nex::Subscript& subscript = index.subscript;
        field(entry, "subscript", subscript_text(subscript));
        if (subscript.lower.has_value()) {
            child(entry, "lower", *subscript.lower);
        }
        if (subscript.upper.has_value()) {
            child(entry, "upper", *subscript.upper);
        }
    }

    void describe(const nex::Member& member, Entry& entry) const {
        child(entry, "base", member.base);
        field(entry, "name", name_at(member.name));
    }

    void describe(const nex::Propagate& propagate, Entry& entry) const {
        child(entry, "operand", propagate.operand);
    }

    void describe(const nex::ArrayLiteral& array, Entry& entry) const {
        if (!shown("elements")) {
            return;
        }
        if (!tree().contains(array.elements)) {
            entry.line += " elements=<bad list>";
            return;
        }
        std::string kinds{"["};
        for (const nex::ArrayElement element : tree().list(array.elements)) {
            kinds += kinds.size() > 1U ? "," : "";
            kinds += element.spread ? "spread" : "value";
            entry.children.emplace_back(element.value);
        }
        entry.line += std::format(" elements={}]", kinds);
    }

    void describe(const nex::StructLiteral& literal, Entry& entry) const {
        field(entry, "path", names_of(literal.path));
        if (!shown("fields")) {
            return;
        }
        if (!tree().contains(literal.fields)) {
            entry.line += " fields=<bad list>";
            return;
        }
        std::string names{"["};
        for (const nex::FieldInit field_init : tree().list(literal.fields)) {
            names += names.size() > 1U ? "," : "";
            names += name_at(field_init.name);
            entry.children.emplace_back(field_init.value);
        }
        entry.line += std::format(" fields={}]", names);
    }

    void describe(const nex::CatchExpr& catch_expr, Entry& entry) const {
        child(entry, "lhs", catch_expr.lhs);
        field(entry, "capture",
              catch_expr.capture.has_value() ? name_at(*catch_expr.capture) : "none");
        child(entry, "handler", catch_expr.handler);
    }

    // The scrutinee, then the arms: each arm's pattern and body are children under the label arms.
    void describe(const nex::Match& match, Entry& entry) const {
        // Listed only where it is written, so that any other match reads as it did.
        if (match.mode && shown("mode")) {
            entry.line += match.mode == nex::AccessMode::edit ? " mode=edit" : " mode=take";
        }
        child(entry, "scrutinee", match.scrutinee);
        if (!shown("arms")) {
            return;
        }
        if (!tree().contains(match.arms)) {
            entry.line += " arms=<bad list>";
            return;
        }
        const std::span<const nex::Arm> arms = tree().list(match.arms);
        entry.line += std::format(" arms={}", arms.size());
        for (const nex::Arm arm : arms) {
            entry.children.emplace_back(arm.pattern);
            entry.children.emplace_back(arm.body);
        }
    }

    void describe(const nex::BlockExpr& block_expr, Entry& entry) const {
        if (shown("block")) {
            entry.children.emplace_back(block_expr.block);
        }
    }

    static void describe(const nex::ErrorStmt& /*error_stmt*/, Entry& /*entry*/) {}

    void describe(const nex::Binding& binding, Entry& entry) const {
        field(entry, "kind", binding.kind == nex::BindingKind::let ? "let" : "var");
        field(entry, "name", name_at(binding.name));
        if (binding.type.has_value() && shown("type")) {
            entry.children.emplace_back(*binding.type);
        }
        child(entry, "init", binding.init);
    }

    void describe(const nex::ConstStmt& constant, Entry& entry) const {
        field(entry, "name", name_at(constant.name));
        if (constant.type.has_value() && shown("type")) {
            entry.children.emplace_back(*constant.type);
        }
        child(entry, "init", constant.init);
    }

    void describe(const nex::Discard& discard, Entry& entry) const {
        child(entry, "expr", discard.expr);
    }

    void describe(const nex::Assignment& assignment, Entry& entry) const {
        field(entry, "op", assign_text(assignment.op));
        child(entry, "place", assignment.place);
        child(entry, "value", assignment.value);
    }

    void describe(const nex::Return& ret, Entry& entry) const {
        if (ret.value.has_value() && shown("value")) {
            entry.children.emplace_back(*ret.value);
        }
    }

    void describe(const nex::Throw& thrown, Entry& entry) const {
        child(entry, "value", thrown.value);
    }

    void describe(const nex::ExprStmt& statement, Entry& entry) const {
        child(entry, "expr", statement.expr);
    }

    // The statements of a block, each a child in source order.
    void describe(const nex::BlockStmt& block, Entry& entry) const {
        if (!tree().contains(block.statements)) {
            entry.line += " statements=<bad list>";
            return;
        }
        const std::span<const nex::StmtId> statements = tree().list(block.statements);
        if (!shown("statements")) {
            return;
        }
        entry.line += std::format(" statements={}", statements.size());
        for (const nex::StmtId statement : statements) {
            entry.children.emplace_back(statement);
        }
    }

    void describe(const nex::ComptimeAssert& assert_node, Entry& entry) const {
        child(entry, "condition", assert_node.condition);
    }

    // The condition, the then block, and the else (a block or a nested if) when there is one.
    void describe(const nex::If& if_stmt, Entry& entry) const {
        child(entry, "condition", if_stmt.condition);
        if (shown("then")) {
            entry.children.emplace_back(if_stmt.then_block);
        }
        if (if_stmt.else_branch.has_value() && shown("else")) {
            entry.children.emplace_back(*if_stmt.else_branch);
        }
    }

    void describe(const nex::For& for_stmt, Entry& entry) const {
        field(entry, "binding", for_stmt.wildcard ? std::string{"_"} : name_at(for_stmt.binding));
        child(entry, "from", for_stmt.from);
        child(entry, "to", for_stmt.to);
        if (shown("body")) {
            entry.children.emplace_back(for_stmt.body);
        }
    }

    static void describe(const nex::ErrorPattern& /*error_pattern*/, Entry& /*entry*/) {}

    static void describe(const nex::WildcardPattern& /*wildcard_pattern*/, Entry& /*entry*/) {}

    void describe(const nex::BindingPattern& binding, Entry& entry) const {
        field(entry, "name", name_at(binding.name));
    }

    // The path (written with a leading dot when the pattern has one), and the payload: none with
    // no parentheses, and the number of patterns inside them, which are children.
    void describe(const nex::CasePattern& pattern, Entry& entry) const {
        field(entry, "path", (pattern.leading_dot ? "." : "") + names_of(pattern.path));
        if (!shown("payload")) {
            return;
        }
        if (!tree().contains(pattern.payload)) {
            entry.line += " payload=<bad list>";
            return;
        }
        if (!pattern.has_payload) {
            entry.line += " payload=none";
            return;
        }
        const std::span<const nex::PatternId> payload = tree().list(pattern.payload);
        entry.line += std::format(" payload={}", payload.size());
        for (const nex::PatternId element : payload) {
            entry.children.emplace_back(element);
        }
    }

    // ----- Names and lists, as text, with their offsets when they are printed -----

    // The name that a node holds, which the tree gives its file.
    [[nodiscard]] std::string name_at(nex::LocalSpan span) const {
        return name_at(tree().span(span));
    }

    // A name as its text, with its offsets when they are printed: T@5..6.
    [[nodiscard]] std::string name_at(Span span) const {
        if (!options_.offsets) {
            return std::string{spelling(text_, span)};
        }
        return std::format("{}@{}..{}", spelling(text_, span), span.begin, span.end);
    }

    // The attributes of a list: each name, its span when offsets are printed, and its arguments in
    // parentheses when it has any.
    [[nodiscard]] std::string attributes_of(nex::AttributeListId handle) const {
        if (!tree().contains(handle)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const nex::Attribute attribute : tree().list(handle)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += name_at(attribute.name);
            if (options_.offsets) {
                out += std::format("{{{}..{}}}", attribute.span.begin, attribute.span.end);
            }
            if (attribute.has_parens) {
                out += '(' + arguments_of(attribute.args) + ')';
            }
        }
        out += ']';
        return out;
    }

    [[nodiscard]] std::string arguments_of(nex::AttrArgListId handle) const {
        if (!tree().contains(handle)) {
            return "<bad list>";
        }
        std::string out;
        for (const nex::AttrArg arg : tree().list(handle)) {
            if (!out.empty()) {
                out += ',';
            }
            out += form_text(arg.form);
            out += ' ';
            out += arg.form == nex::AttrArgForm::path ? names_of(arg.path) : name_at(arg.span);
        }
        return out;
    }

    // The conformances of a struct or an enum: the path, several in brackets, or none.
    [[nodiscard]] std::string conformances_of(nex::ConstraintListId handle) const {
        if (!tree().contains(handle)) {
            return "<bad list>";
        }
        const std::span<const nex::Path> paths = tree().list(handle);
        if (paths.empty()) {
            return "none";
        }
        std::string out = names_of(paths.front());
        for (const nex::Path& path : paths.subspan(1)) {
            out += '+';
            out += names_of(path);
        }
        return out;
    }

    // The members of a struct or the methods of an impl: their number on the line and each a child.
    template <typename Kind>
    void members_of(nex::ListId<Kind> handle, std::string_view label, Entry& entry) const {
        if (!shown(label)) {
            return;
        }
        if (!tree().contains(handle)) {
            entry.line += std::format(" {}=<bad list>", label);
            return;
        }
        const std::span<const MemberId> members = tree().list(handle);
        entry.line += std::format(" {}={}", label, members.size());
        for (const MemberId member : members) {
            entry.children.emplace_back(member);
        }
    }

    // The cases of an enum in brackets, each with the number of its payload types when it has any;
    // the payload types are children, in order.
    void cases_of(nex::EnumCaseListId handle, Entry& entry) const {
        if (!shown("cases")) {
            return;
        }
        if (!tree().contains(handle)) {
            entry.line += " cases=<bad list>";
            return;
        }
        std::string names{"["};
        for (const nex::EnumCase enum_case : tree().list(handle)) {
            names += names.size() > 1U ? "," : "";
            names += name_at(enum_case.name);
            if (!tree().contains(enum_case.payload)) {
                names += "(<bad list>)";
                continue;
            }
            const std::span<const TypeId> payload = tree().list(enum_case.payload);
            if (!payload.empty()) {
                names += std::format("({}{})", enum_case.from ? "from " : "", payload.size());
            }
            for (const TypeId type : payload) {
                entry.children.emplace_back(type);
            }
        }
        entry.line += std::format(" cases={}]", names);
    }

    // A path: its segments in brackets, separated by commas.
    [[nodiscard]] std::string names_of(const nex::Path& path) const {
        if (!tree().contains(path.segments)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const Span segment : tree().list(path.segments)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += name_at(segment);
        }
        out += ']';
        return out;
    }

    // The generic parameters of a list: each name, then its constraint paths after a colon.
    [[nodiscard]] std::string generics_of(nex::GenericListId handle) const {
        if (!tree().contains(handle)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const nex::GenericParam param : tree().list(handle)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += name_at(param.name);
            if (!tree().contains(param.constraints)) {
                out += ":<bad list>";
                continue;
            }
            for (const nex::Path& constraint : tree().list(param.constraints)) {
                out += ':';
                out += names_of(constraint);
            }
        }
        out += ']';
        return out;
    }

    // The parameters of a list: each mode, then its name.
    [[nodiscard]] std::string params_of(nex::ParamListId handle) const {
        if (!tree().contains(handle)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const nex::Param param : tree().list(handle)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += mode_text(param.mode);
            out += ' ';
            out += name_at(param.name);
        }
        out += ']';
        return out;
    }

    // The items of an import list in brackets; an alias follows its name.
    [[nodiscard]] std::string items_of(nex::ImportItemListId handle) const {
        if (!tree().contains(handle)) {
            return "<bad list>";
        }
        std::string out{"["};
        for (const nex::ImportItem item : tree().list(handle)) {
            if (out.size() > 1U) {
                out += ',';
            }
            out += name_at(item.name);
            if (item.alias && shown("alias")) {
                out += std::format(" as {}", name_at(*item.alias));
            }
        }
        out += ']';
        return out;
    }

    std::reference_wrapper<const SyntaxTree> tree_;
    std::string_view text_;
    DumpOptions options_;
    std::vector<Frame> stack_;
    std::string out_;
};

// The location of a diagnostic: its span, with the text it covers, or its path.
[[nodiscard]] std::string location_of(const nex::Location& location, std::string_view text) {
    if (const auto* span = std::get_if<Span>(&location)) {
        return std::format("{}..{} {:?}", span->begin, span->end, spelling(text, *span));
    }
    return std::format("path {:?}", std::get<nex::PathOnly>(location).path);
}

}  // namespace

std::string dump(const SyntaxTree& tree, std::string_view text, DumpOptions options) {
    return Printer{tree, text, options}.run();
}

std::string dump_diagnostics(std::span<const nex::Diagnostic> diagnostics, std::string_view text) {
    std::string out;
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        out += std::format("{} {} {} {:?}", diagnostic.code.text(),
                           nex::to_string(diagnostic.severity),
                           location_of(diagnostic.primary, text), diagnostic.message);
        for (const nex::RelatedLocation& related : diagnostic.related) {
            out += std::format(" related={}..{} {:?}", related.span.begin, related.span.end,
                               related.message);
        }
        if (const std::optional<std::string>& help = diagnostic.help; help.has_value()) {
            out += std::format(" help={:?}", *help);
        }
        out += '\n';
    }
    return out;
}

int dump_file(const std::filesystem::path& file, std::ostream& out, std::ostream& err) {
    std::ifstream input{file, std::ios::binary};
    if (!input.is_open()) {
        std::println(err, "cannot read {}", file.string());
        return 1;
    }
    std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    nex::SourceMap map;
    const std::expected<nex::FileId, nex::SourceError> id = map.add(file.string(), std::move(text));
    if (!id) {
        std::println(err, "cannot read {}: the file is too large", file.string());
        return 1;
    }
    const std::expected<nex::ParseResult, nex::SourceError> parsed = nex::parse(map, *id);
    if (!parsed) {
        std::println(err, "cannot read {}", file.string());
        return 1;
    }
    std::print(out, "{}", dump(parsed->tree, map.text(*id).value()));
    return 0;
}

}  // namespace nex_test
