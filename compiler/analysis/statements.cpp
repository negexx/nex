// Bindings, constants of a block, discards, assignments, returns and the statements that hold
// others. Conditions, ranges and throw are not typed yet.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <optional>
#include <ranges>

namespace nex::analysis::detail {

void Walker::statement(const StmtWork& work, const Binding& binding) {
    bind(work, binding.type, binding.init, false);
}

void Walker::statement(const StmtWork& work, const ConstStmt& constant) {
    bind(work, constant.type, constant.init, true);
}

void Walker::bind(const StmtWork& work, std::optional<TypeId> written, ExprId init, bool constant) {
    Context& context = context_;
    const std::optional<TypeRef> annotated = written.transform([&](TypeId type) {
        return type_of_written(context, body_.module, type, Placement::other);
    });
    if (work.step == 0) {
        std::optional<TypeRef> expected = annotated;
        if (!expected && constant) {
            expected = untyped_expected(init);
        } else if (!expected && !synthesizes(init) && untyped_expected(init)) {
            report(kCannotInfer, span_of(init),
                   "the literals here have no type of their own, so the binding needs one");
            expected = of(TypeKind::error);
        }
        resume(work);
        push(init, expected);
        return;
    }
    if (annotated) {
        require(type_of(init), *annotated, span_of(init), kTypeMismatch);
    }
    const TypeRef type = annotated.value_or(type_of(init));
    tables().bindings.insert_or_assign(work.stmt, type);
    if (const auto local =
            context.queries.declared(body_.module, names::SymbolKind::local, work.stmt)) {
        context.declared.symbols[local->index] = type;
    }
}

void Walker::statement(const StmtWork& /*work*/, const Discard& discard) { push(discard.expr); }

void Walker::statement(const StmtWork& /*work*/, const ExprStmt& statement) {
    push(statement.expr);
}

// The place is typed first, and its type is expected of the value. A compound assignment follows
// its operator, which is not typed yet.
void Walker::statement(const StmtWork& work, const Assignment& assignment) {
    if (work.step == 0) {
        resume(work);
        push(assignment.place);
    } else if (assignment.op != AssignOp::assign) {
        return;
    } else if (work.step == 1) {
        resume(work);
        push(assignment.value, type_of(assignment.place));
    } else {
        require(type_of(assignment.value), type_of(assignment.place), span_of(assignment.value),
                kTypeMismatch);
    }
}

void Walker::statement(const StmtWork& work, const Return& value) {
    if (!value.value) {
        return;
    }
    if (work.step == 0) {
        resume(work);
        push(*value.value, body_.result);
        return;
    }
    require(type_of(*value.value), body_.result, syntax().span(syntax().stmt(work.stmt).span),
            kBadReturn);
}

void Walker::statement(const StmtWork& /*work*/, const BlockStmt& block) {
    for (const StmtId statement : syntax().list(block.statements) | std::views::reverse) {
        push(statement);
    }
}

// The last one pushed runs first.
void Walker::statement(const StmtWork& /*work*/, const If& branch) {
    if (branch.else_branch) {
        push(*branch.else_branch);
    }
    push(branch.then_block);
    push(branch.condition);
}

void Walker::statement(const StmtWork& /*work*/, const For& loop) { push(loop.body); }

}  // namespace nex::analysis::detail
