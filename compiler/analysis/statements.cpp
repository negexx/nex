// Bindings, constants of a block, discards, assignments and the statements that hold others, with
// their conditions and ranges. Return and throw are in results.cpp.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/literals.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <array>
#include <format>
#include <optional>
#include <ranges>
#include <utility>

namespace nex::analysis::detail {

namespace {

// The operator that a compound assignment follows, and the token that writes it. Not for =.
[[nodiscard]] constexpr std::pair<BinaryOp, TokenKind> operator_of(AssignOp op) noexcept {
    switch (op) {
        case AssignOp::add:
            return {BinaryOp::add, TokenKind::plus_equal};
        case AssignOp::subtract:
            return {BinaryOp::subtract, TokenKind::minus_equal};
        case AssignOp::multiply:
            return {BinaryOp::multiply, TokenKind::star_equal};
        case AssignOp::divide:
            return {BinaryOp::divide, TokenKind::slash_equal};
        case AssignOp::remainder:
            return {BinaryOp::remainder, TokenKind::percent_equal};
        case AssignOp::assign:
            break;
    }
    std::unreachable();
}

}  // namespace

void Walker::statement(const StmtWork& work, const Binding& binding) {
    bind(work, binding.type, binding.init, false);
}

void Walker::statement(const StmtWork& work, const ConstStmt& constant) {
    bind(work, constant.type, constant.init, true);
}

void Walker::bind(const StmtWork& work, std::optional<TypeId> written, ExprId init, bool constant) {
    Context& context = context_;
    if (work.step == 0 && written && awaits_lengths(work, *written)) {
        return;
    }
    const std::optional<TypeRef> annotated = written.transform([&](TypeId type) {
        return type_of_written(context, body_.module, type, Placement::other);
    });
    if (work.step == 0 && !written && awaits_sources(Work{work}, std::array{init})) {
        return;
    }
    // A const is no site of a view.
    const ViewSite site = constant ? ViewSite::none : ViewSite::value;
    if (work.step == 0) {
        std::optional<TypeRef> expected = annotated;
        if (!expected && constant) {
            expected = untyped_expected(init);
        } else if (!expected && !synthesizes(init) && untyped_expected(init)) {
            report(kCannotInfer, span_of(init),
                   "the literals here have no type of their own, so the binding needs one");
            expected = of(TypeKind::error);
        }
        resume(StmtWork{.stmt = work.stmt, .step = 0, .reports = context.reports.size()});
        push(init, expected, site);
        return;
    }
    if (annotated) {
        require_at(init, *annotated, site, span_of(init), kTypeMismatch);
    }
    const TypeRef type = annotated.value_or(type_of(init));
    set_binding(work.stmt, type);
    const auto local = context.queries.declared(body_.module, names::SymbolKind::local, work.stmt);
    if (constant && local) {
        // One with a mistake has no value, so that the mistake is reported once.
        evaluator_.define(*local, work.reports == context.reports.size()
                                      ? evaluator_.evaluate(body_.module, init, type)
                                      : std::nullopt);
    }
}

void Walker::statement(const StmtWork& work, const ComptimeAssert& asserted) {
    Context& context = context_;
    if (work.step == 0) {
        resume(StmtWork{.stmt = work.stmt, .step = 0, .reports = context.reports.size()});
        push(asserted.condition, of(TypeKind::boolean));
        return;
    }
    require_condition(asserted.condition);
    if (work.reports == context.reports.size()) {
        verify_assert(asserted.condition, syntax().span(syntax().stmt(work.stmt).span));
    }
}

void Walker::set_binding(StmtId stmt, TypeRef type) {
    Context& context = context_;
    tables().bindings.insert_or_assign(stmt, type);
    if (const auto local = context.queries.declared(body_.module, names::SymbolKind::local, stmt)) {
        context.declared.symbols[local->index] = type;
    }
}

void Walker::statement(const StmtWork& /*work*/, const Discard& discard) { push(discard.expr); }

void Walker::statement(const StmtWork& /*work*/, const ExprStmt& statement) {
    push(statement.expr);
}

// The place is typed first, and its type is expected of the value. A compound assignment follows
// its operator.
void Walker::statement(const StmtWork& work, const Assignment& assignment) {
    if (work.step == 0) {
        resume(work);
        push(assignment.place);
    } else if (work.step == 1) {
        resume(work);
        push(assignment.value, type_of(assignment.place));
    } else if (assignment.op == AssignOp::assign) {
        require(type_of(assignment.value), type_of(assignment.place), span_of(assignment.value),
                kTypeMismatch);
    } else {
        const auto [op, token] = operator_of(assignment.op);
        check_operands(Operation{.op = op,
                                 .token = token,
                                 .lhs = assignment.place,
                                 .rhs = assignment.value,
                                 .at = syntax().span(syntax().stmt(work.stmt).span)});
    }
}

void Walker::statement(const StmtWork& /*work*/, const BlockStmt& block) {
    for (const StmtId statement : syntax().list(block.statements) | std::views::reverse) {
        push(statement);
    }
}

// The condition, then the blocks. The last one pushed runs first.
void Walker::statement(const StmtWork& work, const If& branch) {
    if (work.step == 0) {
        resume(work);
        push(branch.condition, of(TypeKind::boolean));
        return;
    }
    require_condition(branch.condition);
    if (branch.else_branch) {
        push(*branch.else_branch);
    }
    push(branch.then_block);
}

// The bound that has a type of its own is typed first, from when both or neither do, and its type
// is expected of the other. Two bounds with none are usize.
void Walker::statement(const StmtWork& work, const For& loop) {
    if (work.step == 0 && awaits_sources(Work{work}, std::array{loop.from, loop.to})) {
        return;
    }
    const bool to_first = !synthesizes(loop.from) && synthesizes(loop.to);
    const ExprId first = to_first ? loop.to : loop.from;
    if (work.step == 0) {
        resume(work);
        push(first, synthesizes(first) ? std::nullopt : std::optional{of(TypeKind::usize)});
    } else if (work.step == 1) {
        resume(work);
        push(to_first ? loop.from : loop.to, type_of(first));
    } else {
        set_binding(work.stmt, counter_type(loop));
        push(loop.body);
    }
}

// Both bounds have one integer type. A bound that is no integer is reported at it, and two
// different types at the second bound.
TypeRef Walker::counter_type(const For& loop) {
    const TypeRef from = type_of(loop.from);
    const TypeRef to = type_of(loop.to);
    const auto either = [this, from, to](TypeKind kind) {
        return kind_of(from) == kind || kind_of(to) == kind;
    };
    if (either(TypeKind::error)) {
        return of(TypeKind::error);
    }
    if (either(TypeKind::handed_off)) {
        return of(TypeKind::handed_off);
    }
    if (either(TypeKind::generic_param)) {
        hand_off(span_of(loop.from), HandoffReason::generic_operation);
        return of(TypeKind::handed_off);
    }
    if (!is_integer(kind_of(from))) {
        report(kTypeMismatch, span_of(loop.from),
               std::format("a bound of `for` is an integer, not `{}`", spell(from)));
    } else if (to != from) {
        report(kTypeMismatch, span_of(loop.to),
               std::format("the bounds are `{}` and `{}`, two different types", spell(from),
                           spell(to)));
    } else {
        return from;
    }
    return of(TypeKind::error);
}

}  // namespace nex::analysis::detail
