// The traversal of a body and its blocks. The names are looked up in body_names.cpp.
#include "names/body_walker.hpp"

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/declared_types.hpp"
#include "names/resolution.hpp"
#include "names/types.hpp"
#include "support/source_map.hpp"

#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <variant>
#include <vector>

namespace nex::names::detail {

BodyWalker::BodyWalker(Context& context, BodyContext body, BodyFacts& facts)
    : context_{context}, body_{body}, facts_{facts} {
    // Room for a small body, so that the stack does not grow one frame at a time.
    work_.reserve(32);
    scopes_.open();
}

void BodyWalker::bind_parameters(std::span<const SymbolId> params) {
    const Context& context = context_;
    for (const SymbolId param : params) {
        if (const std::optional<Span> name = symbol(context.result, param).name_span) {
            // A clash is a repeated parameter: it stays out, and it is already reported.
            static_cast<void>(scopes_.declare(spelling(context, *name), param));
        }
    }
}

void BodyWalker::walk_expression(ExprId root) {
    then({EnterExpr{.expr = root, .role = {}}});
    run();
}

void BodyWalker::walk_body(StmtId block) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, body_.module);
    if (const auto* statements = std::get_if<BlockStmt>(&syntax.stmt(block).data)) {
        schedule_statements(*statements);
    }
    run();
}

void BodyWalker::run() {
    while (!work_.empty()) {
        const Frame frame = work_.back();
        work_.pop_back();
        std::visit([this](const auto& next) { step(next); }, frame);
    }
}

void BodyWalker::then(std::initializer_list<Frame> frames) {
    for (const Frame& frame : std::views::reverse(frames)) {
        work_.push_back(frame);
    }
}

void BodyWalker::schedule_statements(const BlockStmt& block) {
    const Context& context = context_;
    for (const StmtId statement :
         tree(context, body_.module).list(block.statements) | std::views::reverse) {
        work_.emplace_back(EnterStmt{.stmt = statement});
    }
}

void BodyWalker::step(const EnterExpr& frame) {
    const Context& context = context_;
    const ExprNode& node = tree(context, body_.module).expr(frame.expr);
    // Under the children, which enter puts on the stack.
    work_.emplace_back(LeaveExpr{.expr = frame.expr});
    std::visit([this, &frame](const auto& data) { enter(frame, data); }, node.data);
}

void BodyWalker::step(const LeaveExpr& frame) {
    const Context& context = context_;
    const ExprNode& node = tree(context, body_.module).expr(frame.expr);
    // A member is looked up here, when the type of its base is known.
    if (const auto* member = std::get_if<Member>(&node.data)) {
        member_expression(frame.expr, *member);
    }
    BodyFacts& facts = facts_;
    facts.expr_types[frame.expr.index] =
        type_of_expression(context, body_.module, facts, frame.expr);
}

void BodyWalker::step(const EnterStmt& frame) {
    const Context& context = context_;
    const StmtNode& node = tree(context, body_.module).stmt(frame.stmt);
    std::visit([this, &frame](const auto& data) { enter(frame.stmt, data); }, node.data);
}

void BodyWalker::step(const EnterPattern& frame) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, body_.module);
    const PatternNode& node = syntax.pattern(frame.pattern);
    if (const auto* binding = std::get_if<BindingPattern>(&node.data)) {
        bind_local(syntax.span(binding->name), frame.pattern, std::nullopt);
    } else if (const auto* named = std::get_if<CasePattern>(&node.data)) {
        case_pattern(frame.pattern, *named);
        for (const PatternId payload : syntax.list(named->payload) | std::views::reverse) {
            work_.emplace_back(EnterPattern{.pattern = payload});
        }
    }
}

void BodyWalker::step(const OpenScope& /*frame*/) { scopes_.open(); }

void BodyWalker::step(const CloseScope& /*frame*/) { scopes_.close(); }

void BodyWalker::step(const BindStmt& frame) {
    const Context& context = context_;
    const BodyFacts& facts = facts_;
    const SyntaxTree& syntax = tree(context, body_.module);
    const StmtData& data = syntax.stmt(frame.stmt).data;
    const auto bind = [&](LocalSpan name, std::optional<TypeId> type, ExprId init) {
        bind_local(syntax.span(name), frame.stmt,
                   type ? type_of_written(context, body_.module, *type)
                        : facts.expr_types[init.index]);
    };
    if (const auto* binding = std::get_if<Binding>(&data)) {
        bind(binding->name, binding->type, binding->init);
    } else if (const auto* constant = std::get_if<ConstStmt>(&data)) {
        bind(constant->name, constant->type, constant->init);
    }
}

void BodyWalker::step(const BindName& frame) { bind_local(frame.name, frame.site, std::nullopt); }

void BodyWalker::bind_local(Span name, SymbolSite site, std::optional<KnownType> type) {
    Context& context = context_;
    const SymbolId local = add_symbol(
        context, source_symbol(context, body_.module, SymbolKind::local, name, site, false));
    context.symbol_types[local.index] = type;
    if (const auto first = scopes_.declare(spelling(context, name), local)) {
        report_duplicate(context, body_.module, *first, local, body_.placement);
    }
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const Literal& /*node*/) {}

void BodyWalker::enter(const EnterExpr& /*frame*/, const ErrorExpr& /*node*/) {}

void BodyWalker::enter(const EnterExpr& frame, const PathExpr& node) {
    path_expression(frame.expr, node, frame.role);
}

void BodyWalker::enter(const EnterExpr& frame, const SelfExpr& /*node*/) {
    self_expression(frame.expr);
}

void BodyWalker::enter(const EnterExpr& frame, const ContextCase& node) {
    const Context& context = context_;
    record(UseKind::context_case, frame.expr, tree(context, body_.module).span(node.name),
           Deferred{DeferReason::leading_dot_case});
}

void BodyWalker::enter(const EnterExpr& frame, const Paren& node) {
    then({EnterExpr{.expr = node.inner, .role = frame.role}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const Unary& node) {
    then({EnterExpr{.expr = node.operand, .role = {}}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const Binary& node) {
    then({EnterExpr{.expr = node.lhs, .role = {}}, EnterExpr{.expr = node.rhs, .role = {}}});
}

void BodyWalker::enter(const EnterExpr& frame, const Call& node) {
    const Context& context = context_;
    for (const CallArg argument :
         tree(context, body_.module).list(node.args) | std::views::reverse) {
        work_.emplace_back(EnterExpr{.expr = argument.value(), .role = {}});
    }
    // The throw exception reaches one call: the callee of a callee does not inherit it.
    const bool thrown = frame.role.thrown && !frame.role.callee;
    then({EnterExpr{.expr = node.callee, .role = {.callee = true, .thrown = thrown}}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const Index& node) {
    const Subscript& subscript = node.subscript;
    // The last one put on the stack is walked first.
    if (subscript.upper) {
        then({EnterExpr{.expr = *subscript.upper, .role = {}}});
    }
    if (subscript.lower) {
        then({EnterExpr{.expr = *subscript.lower, .role = {}}});
    }
    then({EnterExpr{.expr = node.base, .role = {}}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const Member& node) {
    then({EnterExpr{.expr = node.base, .role = {}}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const Propagate& node) {
    then({EnterExpr{.expr = node.operand, .role = {}}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const ArrayLiteral& node) {
    const Context& context = context_;
    for (const ArrayElement element :
         tree(context, body_.module).list(node.elements) | std::views::reverse) {
        work_.emplace_back(EnterExpr{.expr = element.value, .role = {}});
    }
}

void BodyWalker::enter(const EnterExpr& frame, const StructLiteral& node) {
    struct_literal(frame.expr, node);
}

// The capture is in scope in the handler only, which may shadow it.
void BodyWalker::enter(const EnterExpr& frame, const CatchExpr& node) {
    // Put on the stack from the last step to the first.
    then({EnterExpr{.expr = node.handler, .role = {}}, CloseScope{}});
    if (node.capture) {
        const Context& context = context_;
        then({BindName{.name = tree(context, body_.module).span(*node.capture),
                       .site = frame.expr}});
    }
    then({EnterExpr{.expr = node.lhs, .role = {}}, OpenScope{}});
}

// Each arm is a block of its own, around the bindings of its pattern and its body.
void BodyWalker::enter(const EnterExpr& /*frame*/, const Match& node) {
    const Context& context = context_;
    for (const Arm arm : tree(context, body_.module).list(node.arms) | std::views::reverse) {
        then({OpenScope{}, EnterPattern{.pattern = arm.pattern},
              EnterExpr{.expr = arm.body, .role = {}}, CloseScope{}});
    }
    then({EnterExpr{.expr = node.scrutinee, .role = {}}});
}

void BodyWalker::enter(const EnterExpr& /*frame*/, const BlockExpr& node) {
    then({EnterStmt{.stmt = node.block}});
}

void BodyWalker::enter(StmtId /*id*/, const ErrorStmt& /*node*/) {}

void BodyWalker::enter(StmtId id, const Binding& node) { enter_binding(id, node.type, node.init); }

void BodyWalker::enter(StmtId id, const ConstStmt& node) {
    enter_binding(id, node.type, node.init);
}

void BodyWalker::enter_binding(StmtId id, std::optional<TypeId> type, ExprId init) {
    then({EnterExpr{.expr = init, .role = {}}, BindStmt{.stmt = id}});
    if (type) {
        Context& context = context_;
        const std::vector<ExprId> lengths =
            resolve_type(context, body_.module, *type, body_.types, body_.placement, value_scope());
        for (const ExprId length : lengths | std::views::reverse) {
            work_.emplace_back(EnterExpr{.expr = length, .role = {}});
        }
    }
}

void BodyWalker::enter(StmtId /*id*/, const Discard& node) {
    then({EnterExpr{.expr = node.expr, .role = {}}});
}

void BodyWalker::enter(StmtId /*id*/, const Assignment& node) {
    then({EnterExpr{.expr = node.place, .role = {}}, EnterExpr{.expr = node.value, .role = {}}});
}

void BodyWalker::enter(StmtId /*id*/, const Return& node) {
    if (node.value) {
        then({EnterExpr{.expr = *node.value, .role = {}}});
    }
}

void BodyWalker::enter(StmtId /*id*/, const Throw& node) {
    then({EnterExpr{.expr = node.value, .role = {.callee = false, .thrown = true}}});
}

void BodyWalker::enter(StmtId /*id*/, const ExprStmt& node) {
    then({EnterExpr{.expr = node.expr, .role = {}}});
}

// The last one put on the stack is taken first.
void BodyWalker::enter(StmtId /*id*/, const BlockStmt& node) {
    then({CloseScope{}});
    schedule_statements(node);
    then({OpenScope{}});
}

void BodyWalker::enter(StmtId /*id*/, const ComptimeAssert& node) {
    then({EnterExpr{.expr = node.condition, .role = {}}});
}

// An else-if is a statement like any other, so a chain of them needs no special case.
void BodyWalker::enter(StmtId /*id*/, const If& node) {
    if (node.else_branch) {
        then({EnterStmt{.stmt = *node.else_branch}});
    }
    then({EnterExpr{.expr = node.condition, .role = {}}, EnterStmt{.stmt = node.then_block}});
}

// The variable is in scope in the body only, which may shadow it.
void BodyWalker::enter(StmtId id, const For& node) {
    then({EnterStmt{.stmt = node.body}, CloseScope{}});
    if (!node.wildcard) {
        const Context& context = context_;
        then({BindName{.name = tree(context, body_.module).span(node.binding), .site = id}});
    }
    then({EnterExpr{.expr = node.from, .role = {}}, EnterExpr{.expr = node.to, .role = {}},
          OpenScope{}});
}

}  // namespace nex::names::detail
