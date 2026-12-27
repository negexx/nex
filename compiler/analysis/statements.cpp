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

#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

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
        } else if (!expected && literals_give(init)) {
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
    const std::optional<names::SymbolId> local = local_of(work.stmt);
    set_binding(work.stmt, local, type);
    if (constant && local) {
        // One with a mistake has no value, so that the mistake is reported once.
        const bool sound = work.reports == context.reports.size();
        evaluator_.declare(*local, body_.module, sound ? std::optional{init} : std::nullopt, type);
        evaluator_.force(*local);
    }
}

void Walker::statement(const StmtWork& work, const ComptimeAssert& asserted) {
    const Context& context = context_;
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

std::optional<names::SymbolId> Walker::local_of(StmtId stmt) const {
    const Context& context = context_;
    return context.queries.declared(body_.module, names::SymbolKind::local, stmt);
}

void Walker::set_binding(StmtId stmt, std::optional<names::SymbolId> local, TypeRef type) {
    Context& context = context_;
    tables().bindings.insert_or_assign(stmt, type);
    if (local) {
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
        assign(assignment);
    } else {
        const Context& context = context_;
        const std::size_t reports = context.reports.size();
        const auto [op, token] = operator_of(assignment.op);
        check_operands(Operation{.op = op,
                                 .token = token,
                                 .lhs = assignment.place,
                                 .rhs = assignment.value,
                                 .at = syntax().span(syntax().stmt(work.stmt).span)});
        if (reports == context.reports.size()) {
            agree_compound(assignment);
        }
    }
}

std::optional<AssignedLocal> Walker::assigned_local(ExprId place) const {
    const Context& context = context_;
    ExprId at = without_parentheses(place);
    std::size_t depth = 0;
    // A range keeps the elements, so it is no step towards them.
    while (const auto* index = std::get_if<Index>(&syntax().expr(at).data)) {
        depth += index->subscript.is_range ? 0U : 1U;
        at = without_parentheses(index->base);
    }
    const auto* path = std::get_if<PathExpr>(&syntax().expr(at).data);
    if (path == nullptr) {
        return std::nullopt;
    }
    const SegmentList segments = syntax().list(path->path.segments);
    const std::optional<ValueHead> head = find_value(segments);
    // A field has the type that its struct declares, and a generic one is not solved yet.
    if (!head || head->index + 1 != segments.size()) {
        return std::nullopt;
    }
    const names::Symbol& symbol = names::symbol(context.resolution, head->symbol);
    const auto* stmt = std::get_if<StmtId>(&symbol.site);
    if (symbol.kind != names::SymbolKind::local || stmt == nullptr) {
        return std::nullopt;
    }
    const auto* binding = std::get_if<Binding>(&syntax().stmt(*stmt).data);
    if (binding == nullptr || binding->type) {
        return std::nullopt;
    }
    return AssignedLocal{.stmt = *stmt, .symbol = head->symbol, .depth = depth};
}

// The type of the variable is read here and not from the place, which was typed before the value:
// an assignment in the value may have added to it.
void Walker::assign(const Assignment& assignment) {
    const Context& context = context_;
    const TypeRef value = type_of(assignment.value);
    TypeRef part = type_of(assignment.place);
    // A place with nothing unsolved in it has nothing to learn.
    const bool open = type_table().has_open_length(part) || type_table().has_handed_off(part);
    const std::optional<AssignedLocal> local =
        open ? assigned_local(assignment.place) : std::nullopt;
    const std::optional<TypeRef> whole =
        local ? declared_type(context, local->symbol) : std::nullopt;
    std::vector<TypeRef> layers;  // the arrays and views down to the part, the outermost first
    if (whole) {
        TypeRef at = *whole;
        for (std::size_t step = 0; step < local->depth; ++step) {
            const TypeKind kind = kind_of(at);
            if (kind == TypeKind::array || kind == TypeKind::buffer || kind == TypeKind::view ||
                kind == TypeKind::view_mut) {
                layers.push_back(at);
                at = type_table().argument(at, 0);
            }
        }
        // Where a step is no array, the place is what it was typed as: refused, or unsolved.
        if (layers.size() == local->depth || kind_of(at) == TypeKind::handed_off) {
            part = at;
        }
    }
    require(value, part, span_of(assignment.value), kTypeMismatch);
    if (!whole || !goes_with(value, part)) {
        return;
    }
    TypeRef known = part;
    join_lengths(known, value);
    if (known != part) {
        for (const TypeRef layer : layers | std::views::reverse) {
            TypeData data = data_of(layer);
            data.arguments = type_table().list(std::array{known});
            known = type_table().intern(data);
        }
        set_binding(local->stmt, local->symbol, known);
    }
    if (type_table().has_handed_off(part)) {
        agree_assigned(*local, part, assignment.value);
    }
}

void Walker::agree_compound(const Assignment& assignment) {
    const TypeRef place = type_of(assignment.place);
    if (!type_table().has_handed_off(place)) {
        return;
    }
    if (const std::optional<AssignedLocal> local = assigned_local(assignment.place)) {
        agree_assigned(*local, place, assignment.value);
    }
}

void Walker::agree_assigned(const AssignedLocal& local, TypeRef part, ExprId value) {
    const auto [entry, added] =
        assigned_.try_emplace({local.symbol, local.depth}, Agreement{.type = part});
    const auto* binding = std::get_if<Binding>(&syntax().stmt(local.stmt).data);
    if (added && binding != nullptr) {
        TypeRef said = said_of(binding->init);
        std::size_t depth = 0;
        for (; depth < local.depth; ++depth) {
            const TypeKind kind = kind_of(said);
            if (kind != TypeKind::array && kind != TypeKind::buffer && kind != TypeKind::view &&
                kind != TypeKind::view_mut) {
                break;
            }
            said = type_table().argument(said, 0);
        }
        if (depth == local.depth) {
            entry->second.type = type_table().filled(part, said);
        }
    }
    agree(entry->second, value, said_of(value), false);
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
        set_binding(work.stmt, local_of(work.stmt), counter_type(loop));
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
        // No constraint gives a type parameter a range (NX0404).
        const bool first = kind_of(from) == TypeKind::generic_param;
        report(kBadOperand, span_of(first ? loop.from : loop.to),
               std::format("a bound of `for` is an integer, not `{}`", spell(first ? from : to)));
    } else if (!is_integer(kind_of(from))) {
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
