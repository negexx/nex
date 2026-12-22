// The unary and binary operators, the check of two operands that compound assignment shares, and
// what a condition takes (spec, Conversions and operators, R3).
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/literals.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

// Integers and floats, untyped ones included.
[[nodiscard]] bool is_number(TypeKind kind) noexcept {
    using enum TypeKind;
    return is_integer(kind) || kind == f32 || kind == f64 || kind == untyped_integer ||
           kind == untyped_float;
}

// What unary - applies to (R3).
[[nodiscard]] bool is_signed_number(TypeKind kind) noexcept {
    using enum TypeKind;
    return is_number(kind) && kind != u8 && kind != u16 && kind != u32 && kind != u64 &&
           kind != usize;
}

[[nodiscard]] constexpr TokenKind token_of(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::multiply:
            return TokenKind::star;
        case BinaryOp::divide:
            return TokenKind::slash;
        case BinaryOp::remainder:
            return TokenKind::percent;
        case BinaryOp::add:
            return TokenKind::plus;
        case BinaryOp::subtract:
            return TokenKind::minus;
        case BinaryOp::equal:
            return TokenKind::equal_equal;
        case BinaryOp::not_equal:
            return TokenKind::bang_equal;
        case BinaryOp::less:
            return TokenKind::less;
        case BinaryOp::less_equal:
            return TokenKind::less_equal;
        case BinaryOp::greater:
            return TokenKind::greater;
        case BinaryOp::greater_equal:
            return TokenKind::greater_equal;
        case BinaryOp::logical_and:
            return TokenKind::amp_amp;
        case BinaryOp::logical_or:
            return TokenKind::pipe_pipe;
    }
    std::unreachable();
}

}  // namespace

// A negated literal is checked as one value. ! takes a bool, and - a signed integer or a float.
void Walker::expression(const ExprWork& work, const Unary& unary) {
    if (unary.op == UnaryOp::negate) {
        // The operand and the parentheses round it all get the type.
        std::vector<ExprId> parts{work.expr, unary.operand};
        while (const auto* paren = std::get_if<Paren>(&syntax().expr(parts.back()).data)) {
            parts.push_back(paren->inner);
        }
        const auto* literal = std::get_if<Literal>(&syntax().expr(parts.back()).data);
        if (literal != nullptr &&
            (literal->kind == LiteralKind::integer || literal->kind == LiteralKind::floating)) {
            const TypeRef type = number_type(span_of(work.expr), parts.back(), true, work.expected);
            for (const ExprId part : parts) {
                set_type(part, type);
            }
            return;
        }
    }
    if (work.step == 0) {
        resume(work);
        push(unary.operand, unary.op == UnaryOp::logical_not ? std::optional{of(TypeKind::boolean)}
                                                             : work.expected);
        return;
    }
    if (unary.op == UnaryOp::logical_not) {
        require_condition(unary.operand);
        set_type(work.expr, of(TypeKind::boolean));
        return;
    }
    set_type(work.expr, negated_type(unary.operand, span_of(work.expr)));
}

TypeRef Walker::negated_type(ExprId operand, Span at) {
    const TypeRef type = type_of(operand);
    const TypeKind kind = kind_of(type);
    if (kind == TypeKind::error || kind == TypeKind::handed_off || is_signed_number(kind)) {
        return type;
    }
    if (kind == TypeKind::generic_param) {
        hand_off(at, HandoffReason::generic_operation);
        return of(TypeKind::handed_off);
    }
    report(kBadOperand, at, std::format("`-` does not apply to `{}`", spell(type)));
    return of(TypeKind::error);
}

// The operand that has a type of its own is typed first, the left one when both or neither do, and
// its type is expected of the other.
void Walker::expression(const ExprWork& work, const Binary& binary) {
    if (binary.op == BinaryOp::logical_and || binary.op == BinaryOp::logical_or) {
        logical_operator(work, binary);
        return;
    }
    if (work.step == 0 && awaits_sources(Work{work}, std::array{binary.lhs, binary.rhs})) {
        return;
    }
    const bool right_first = !synthesizes(binary.lhs) && synthesizes(binary.rhs);
    const ExprId first = right_first ? binary.rhs : binary.lhs;
    if (work.step == 0) {
        resume(work);
        push(first, shared_expected(binary.lhs, binary.rhs,
                                    is_arithmetic(binary.op) ? work.expected : std::nullopt));
    } else if (work.step == 1) {
        resume(work);
        push(right_first ? binary.lhs : binary.rhs, type_of(first));
    } else {
        const TypeRef operand = check_operands(Operation{.op = binary.op,
                                                         .token = token_of(binary.op),
                                                         .lhs = binary.lhs,
                                                         .rhs = binary.rhs,
                                                         .at = span_of(work.expr)});
        set_type(work.expr, is_arithmetic(binary.op) ? operand : of(TypeKind::boolean));
    }
}

void Walker::logical_operator(const ExprWork& work, const Binary& binary) {
    if (work.step == 0) {
        resume(work);
        push(binary.rhs, of(TypeKind::boolean));
        push(binary.lhs, of(TypeKind::boolean));
        return;
    }
    require_condition(binary.lhs);
    require_condition(binary.rhs);
    set_type(work.expr, of(TypeKind::boolean));
}

// Literals and untyped constants take one type together: the one that is expected of them where
// they can take it, else i64, or u64 when one does not fit, and f64 for floats (R1).
std::optional<TypeRef> Walker::shared_expected(ExprId lhs, ExprId rhs,
                                               std::optional<TypeRef> expected) {
    const ExprRef left{.module = body_.module, .expr = lhs};
    const ExprRef right{.module = body_.module, .expr = rhs};
    const Source source = std::max(source_of(left), source_of(right));
    if (source == Source::itself) {
        return std::nullopt;  // the first operand has a type of its own
    }
    if (source == Source::context) {
        return expected;
    }
    if (const std::optional<TypeRef> wanted = taken(expected, source == Source::floats)) {
        return wanted;
    }
    const std::vector<SourceMark>& marks = sources_[body_.module.index];
    return literal_default(source, marks[lhs.index].wide || marks[rhs.index].wide);
}

TypeRef Walker::literal_default(Source source, bool wide) {
    if (source == Source::floats) {
        return of(TypeKind::f64);
    }
    return of(wide ? TypeKind::u64 : TypeKind::i64);
}

// An operand out of what the operator takes is NX0404, and two different types NX0401, both at the
// operator. An operand that is a generic parameter is left to slice 6.
TypeRef Walker::check_operands(const Operation& operation) {
    const TypeRef left = type_of(operation.lhs);
    const TypeRef right = type_of(operation.rhs);
    const auto either = [this, left, right](TypeKind kind) {
        return kind_of(left) == kind || kind_of(right) == kind;
    };
    if (either(TypeKind::error)) {
        return of(TypeKind::error);
    }
    if (either(TypeKind::handed_off)) {
        return of(TypeKind::handed_off);
    }
    if (either(TypeKind::generic_param)) {
        hand_off(operation.at, HandoffReason::generic_operation);
        return of(TypeKind::handed_off);
    }
    const bool equality = operation.op == BinaryOp::equal || operation.op == BinaryOp::not_equal;
    const auto takes = [this, equality](TypeRef type) {
        const TypeKind kind = kind_of(type);
        return is_number(kind) || (equality && kind == TypeKind::boolean);
    };
    if (takes(left) && left == right) {
        return left;
    }
    const Span at = operator_span(operation.lhs, operation.rhs, operation.token);
    if (takes(left) && takes(right)) {
        report(kTypeMismatch, at,
               std::format("the operands of `{}` are `{}` and `{}`, two different types",
                           spelling(context_, at), spell(left), spell(right)));
    } else {
        report(kBadOperand, at,
               std::format("`{}` does not apply to `{}`", spelling(context_, at),
                           spell(takes(left) ? right : left)));
    }
    return of(TypeKind::error);
}

// The operands of an arithmetic operator and of `-` take the type of the result, where it can be
// one of the operator. Else this is reported, and they take error.
void Walker::fill_operator(const Filling& part, std::vector<Filling>& parts) {
    const ExprData& data = syntax().expr(part.expr).data;
    const auto add = [&parts, &part](ExprId expr, TypeRef target) {
        parts.push_back(Filling{.expr = expr,
                                .target = target,
                                .site = ViewSite::none,
                                .check = true,
                                .quiet = part.quiet});
    };
    const TypeKind kind = kind_of(part.target);
    const bool unsolved = kind == TypeKind::error || kind == TypeKind::handed_off;
    const Span at = span_of(part.expr);
    if (const auto* binary = std::get_if<Binary>(&data);
        binary != nullptr && is_arithmetic(binary->op)) {
        TypeRef operand = part.target;
        if (kind == TypeKind::generic_param) {
            hand_off(at, HandoffReason::generic_operation);
            operand = of(TypeKind::error);
        } else if (!unsolved && !is_number(kind)) {
            const Span token = operator_span(binary->lhs, binary->rhs, token_of(binary->op));
            report(kBadOperand, token,
                   std::format("`{}` does not apply to `{}`", spelling(context_, token),
                               spell(part.target)));
            operand = of(TypeKind::error);
        }
        add(binary->lhs, operand);
        add(binary->rhs, operand);
    } else if (const auto* unary = std::get_if<Unary>(&data);
               unary != nullptr && unary->op == UnaryOp::negate) {
        TypeRef operand = part.target;
        if (kind == TypeKind::generic_param) {
            hand_off(at, HandoffReason::generic_operation);
            operand = of(TypeKind::error);
        } else if (!unsolved && !is_signed_number(kind)) {
            report(kBadOperand, at, std::format("`-` does not apply to `{}`", spell(part.target)));
            operand = of(TypeKind::error);
        }
        add(unary->operand, operand);
    }
}

// A node keeps no operator position, so what stands between the operands is lexed: the operator,
// with comments and line breaks round it.
Span Walker::operator_span(ExprId lhs, ExprId rhs, TokenKind token) const {
    const Span before = span_of(lhs);
    return token_in(
        context_, Span{.file = before.file, .begin = before.end, .end = span_of(rhs).begin}, token);
}

// The condition of an if and the operands of !, && and || are bool.
void Walker::require_condition(ExprId expr) {
    const TypeRef type = type_of(expr);
    const TypeKind kind = kind_of(type);
    if (kind == TypeKind::generic_param) {
        hand_off(span_of(expr), HandoffReason::generic_operation);
    } else if (kind != TypeKind::boolean && kind != TypeKind::error &&
               kind != TypeKind::handed_off) {
        report(kBadOperand, span_of(expr), std::format("expected `bool`, found `{}`", spell(type)));
    }
}

}  // namespace nex::analysis::detail
