// Indexing, ranges and assignment (slice 7 spec, Lowering rules). The base of an index is borrowed
// first, to edit where the element is written, and that loan covers the whole pending access. Then
// come the index, the check, the right side and the write.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace nex::analysis::flow::detail {
namespace {

// The operator of a compound assignment.
[[nodiscard]] constexpr BinaryOp compound_operator(AssignOp op) noexcept {
    switch (op) {
        case AssignOp::add:
            return BinaryOp::add;
        case AssignOp::subtract:
            return BinaryOp::subtract;
        case AssignOp::multiply:
            return BinaryOp::multiply;
        case AssignOp::divide:
            return BinaryOp::divide;
        case AssignOp::remainder:
            return BinaryOp::remainder;
        case AssignOp::assign:
            break;  // no operator
    }
    std::unreachable();
}

}  // namespace

// ----- Indexing and ranges -----

std::optional<TypeRef> Lowerer::converted_of(ExprId expr) const {
    const auto found = converted_.find(expr.index);
    return found != converted_.end() ? std::optional{found->second} : info(expr).converted;
}

std::optional<TypeRef> Lowerer::view_mut_of(const ExprFrame& frame) const {
    const std::optional<TypeRef> converted = converted_of(frame.expr);
    if (converted && analysis_.get().types.get(*converted).kind == TypeKind::view_mut) {
        return converted;
    }
    return std::nullopt;
}

bool Lowerer::is_range(ExprId expr) const {
    const auto* index = std::get_if<Index>(&tree().expr(without_parentheses(tree(), expr)).data);
    return index != nullptr && index->subscript.is_range;
}

Site Lowerer::use_of(const ExprFrame& frame) const {
    // An exclusive view grants writes to what it is formed of.
    if (view_mut_of(frame)) {
        return Site::edit;
    }
    if (!frame.site) {
        return frame.use;
    }
    return *frame.site == Site::edit || *frame.site == Site::open ? *frame.site : Site::read;
}

// The base, then the lower bound, then the upper one, each once.
void Lowerer::expression(const ExprFrame& frame, const Index& index) {
    const Subscript& subscript = index.subscript;
    if (frame.step == 0) {
        // A range of a ViewMut is one, so it too is exclusive.
        const bool exclusive =
            subscript.is_range &&
            analysis_.get().types.get(info(frame.expr).type).kind == TypeKind::view_mut;
        const Site base = exclusive ? Site::edit : use_of(frame);
        work_.emplace_back(ExprFrame{.expr = frame.expr, .site = frame.site, .step = 1});
        if (subscript.upper) {
            work_.emplace_back(ExprFrame{.expr = *subscript.upper, .site = Site::read});
        }
        if (subscript.lower) {
            work_.emplace_back(ExprFrame{.expr = *subscript.lower, .site = Site::read});
        }
        work_.emplace_back(ExprFrame{.expr = index.base, .site = base});
        return;
    }
    // Popped last first. What is missing is then made in the order written.
    const std::optional<TempId> last = subscript.upper ? pop_temp() : std::nullopt;
    const std::optional<TempId> first = subscript.lower ? pop_temp() : std::nullopt;
    const TempId base = needed(pop_temp(), index.base);
    const auto written = [this](const std::optional<ExprId>& bound, std::optional<TempId> value) {
        return bound ? std::optional{needed(value, *bound)} : std::nullopt;
    };
    const std::optional<TempId> lower = written(subscript.lower, first);
    const std::optional<TempId> upper = written(subscript.upper, last);

    const Span span = span_of(frame.expr);
    const TempId length = temporary(usize_, span);
    builder_.emit(Len{.result = length, .base = base}, span);
    // A bound from the end is that far below the length.
    const auto bound = [this, length, span](TempId written, bool from_end) {
        if (!from_end) {
            return written;
        }
        const TempId result = temporary(usize_, span);
        builder_.emit(
            BinaryInstr{.result = result, .op = BinaryOp::subtract, .lhs = length, .rhs = written},
            span);
        return result;
    };

    if (!subscript.is_range) {
        const TempId at = bound(given(lower), subscript.lower_from_end);
        builder_.emit(CheckIndex{.index = at, .length = length}, span);
        leave(frame,
              Place{.root = base,
                    .projections = {{.kind = ProjectionKind::element, .name = {}, .index = at}}});
        return;
    }
    const TempId from =
        lower ? bound(*lower, subscript.lower_from_end) : constant(std::uint64_t{0}, usize_, span);
    const TempId to = upper ? bound(*upper, subscript.upper_from_end) : length;
    builder_.emit(CheckRange{.lower = from, .upper = to, .length = length}, span);
    // A range of an owner that is converted to a ViewMut is one: no view is formed of the subview.
    const std::optional<TypeRef> formed = view_mut_of(frame);
    const TempId result = temporary(formed.value_or(info(frame.expr).type), span, TempKind::loan);
    builder_.emit(Subview{.result = result, .base = base, .lower = from, .upper = to}, span);
    if (formed) {
        values_.emplace_back(result);
    } else {
        leave(frame, result);
    }
}

// ----- Assignment -----

bool Lowerer::is_indexed(ExprId place) const {
    for (;;) {
        const ExprData& data = tree().expr(place).data;
        if (const auto* member = std::get_if<Member>(&data)) {
            place = member->base;
        } else if (const auto* paren = std::get_if<Paren>(&data)) {
            place = paren->inner;
        } else {
            return std::holds_alternative<Index>(data);
        }
    }
}

// The place comes first where it is an element, which is reached and checked before the right side,
// and where its old value is read. A plain assignment to any other place evaluates the right side
// first.
void Lowerer::statement(const StmtFrame& frame, const Assignment& assignment) {
    const bool compound = assignment.op != AssignOp::assign;
    const bool place_first = compound || is_indexed(assignment.place);
    const ExprFrame place{.expr = assignment.place, .site = std::nullopt, .use = Site::edit};
    const ExprFrame value{.expr = assignment.value, .site = compound ? Site::read : Site::transfer};
    if (frame.step == 0) {
        builder_.begin_statement();
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 1});
        work_.emplace_back(place_first ? place : value);
        return;
    }
    if (frame.step == 1) {
        if (compound) {
            // The old value, while the place stays below it for the write.
            const std::optional<TempId> old = take(values_.back(), info(assignment.place).type,
                                                   Site::read, span_of(assignment.place));
            values_.emplace_back(needed(old, assignment.place));
        }
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 2});
        work_.emplace_back(place_first ? value : place);
        return;
    }
    const Span span = tree().span(tree().stmt(frame.stmt).span);
    Value target = place_first ? Value{} : pop();
    std::optional<TempId> stored = pop_temp();
    if (compound) {
        const TempId old = needed(pop_temp(), assignment.place);
        const TempId right = needed(stored, assignment.value);
        const TempId result = temporary(info(assignment.place).type, span);
        builder_.emit(
            BinaryInstr{
                .result = result, .op = compound_operator(assignment.op), .lhs = old, .rhs = right},
            span);
        stored = result;
    }
    if (place_first) {
        target = pop();
    }
    // A value of void is not stored.
    if (stored) {
        if (std::holds_alternative<std::monostate>(target)) {
            target = needed(std::nullopt, assignment.place);
        }
        const auto* temp = std::get_if<TempId>(&target);
        Place written = temp != nullptr ? Place{.root = *temp, .projections = {}}
                                        : std::get<Place>(std::move(target));
        builder_.emit(Store{.place = std::move(written), .value = *stored}, span);
    }
    builder_.end_statement(span);
}

}  // namespace nex::analysis::flow::detail
