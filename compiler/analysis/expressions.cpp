// Literals, negated literals, parentheses, self and the paths that are values.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/integer.hpp"
#include "analysis/literals.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <format>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

[[nodiscard]] constexpr bool is_untyped(TypeKind kind) noexcept {
    return kind == TypeKind::untyped_integer || kind == TypeKind::untyped_float;
}

[[nodiscard]] constexpr TargetKind value_target(SymbolKind kind) noexcept {
    if (kind == SymbolKind::constant) {
        return TargetKind::constant;
    }
    return kind == SymbolKind::field ? TargetKind::field : TargetKind::binding;
}

}  // namespace

void Walker::expression(const ExprWork& work, const Literal& literal) {
    switch (literal.kind) {
        case LiteralKind::integer:
        case LiteralKind::floating:
            set_type(work.expr, number_type(span_of(work.expr), work.expr, false, work.expected));
            return;
        case LiteralKind::string:
            set_type(work.expr, of(TypeKind::str));
            return;
        case LiteralKind::boolean_true:
        case LiteralKind::boolean_false:
            set_type(work.expr, of(TypeKind::boolean));
            return;
    }
}

std::optional<TypeRef> Walker::taken(std::optional<TypeRef> expected,
                                     bool floating) const noexcept {
    if (!expected) {
        return std::nullopt;
    }
    const TypeKind kind = kind_of(*expected);
    const bool matches =
        floating ? kind == TypeKind::f32 || kind == TypeKind::f64 || kind == TypeKind::untyped_float
                 : is_integer(kind) || kind == TypeKind::untyped_integer;
    if (matches || kind == TypeKind::error || kind == TypeKind::handed_off) {
        return expected;
    }
    return std::nullopt;
}

// Where the expected type cannot be taken, the literal has the type of R1, and whoever expected
// another type reports that.
TypeRef Walker::number_type(Span at, ExprId literal, bool negated,
                            std::optional<TypeRef> expected) {
    const Context& context = context_;
    const std::string_view text = spelling(context, span_of(literal));
    const auto* node = std::get_if<Literal>(&syntax().expr(literal).data);
    if (node == nullptr || node->kind != LiteralKind::floating) {
        return integer_type(at, text, negated, expected);
    }
    const TypeRef type = taken(expected, true).value_or(of(TypeKind::f64));
    const TypeKind kind = kind_of(type);
    if ((kind == TypeKind::f32 || kind == TypeKind::f64) &&
        !rounds_to_finite(text, kind == TypeKind::f32)) {
        report(kBadConversion, at, std::format("`{}` is too large for `{}`", text, spell(type)));
        return of(TypeKind::error);
    }
    return type;
}

TypeRef Walker::integer_type(Span at, std::string_view text, bool negated,
                             std::optional<TypeRef> expected) {
    const std::optional<TypeRef> wanted = taken(expected, false);
    if (wanted && !is_integer(kind_of(*wanted))) {
        return *wanted;  // error, handed off or untyped: the value is not checked here
    }
    std::optional<ExactInteger> value = ExactInteger::parse(text);
    if (!value) {
        report(
            kConstantOverflow, at,
            std::format("the integer has over {} bits, a limit of this compiler", kMaxIntegerBits));
        return of(TypeKind::error);
    }
    if (negated) {
        value = value->negated();
    }
    if (wanted) {
        if (integer_fits(*value, kind_of(*wanted))) {
            return *wanted;
        }
    } else {
        for (const TypeKind kind : {TypeKind::i64, TypeKind::u64}) {
            if (integer_fits(*value, kind)) {
                return of(kind);
            }
        }
    }
    report(kBadConversion, at,
           std::format("`{}{}` does not fit `{}`", negated ? "-" : "", text,
                       wanted ? spell(*wanted) : "i64` or `u64"));
    return of(TypeKind::error);
}

void Walker::expression(const ExprWork& work, const Paren& paren) {
    if (work.step == 0) {
        resume(work);
        push(paren.inner, work.expected);
        return;
    }
    set_type(work.expr, type_of(paren.inner));
}

// A negated literal is checked as one value. Other operators are not typed yet.
void Walker::expression(const ExprWork& work, const Unary& unary) {
    // The operand and the parentheses round it all get the type.
    std::vector<ExprId> parts{work.expr, unary.operand};
    while (const auto* paren = std::get_if<Paren>(&syntax().expr(parts.back()).data)) {
        parts.push_back(paren->inner);
    }
    const auto* literal = std::get_if<Literal>(&syntax().expr(parts.back()).data);
    if (unary.op != UnaryOp::negate || literal == nullptr ||
        (literal->kind != LiteralKind::integer && literal->kind != LiteralKind::floating)) {
        set_type(work.expr, of(TypeKind::error));
        return;
    }
    const TypeRef type = number_type(span_of(work.expr), parts.back(), true, work.expected);
    for (const ExprId part : parts) {
        set_type(part, type);
    }
}

void Walker::expression(const ExprWork& work, const SelfExpr& /*self*/) {
    const Context& context = context_;
    const std::optional<names::SymbolId> self = resolved(span_of(work.expr));
    const std::optional<TypeRef> type = self ? declared_type(context, *self) : std::nullopt;
    set_type(work.expr, type.value_or(of(TypeKind::error)));
}

void Walker::expression(const ExprWork& work, const PathExpr& path) {
    const Context& context = context_;
    const SegmentList segments = syntax().list(path.path.segments);
    const Span last = segments.back();
    if (names_no_value(last)) {
        report(kTypeMismatch, span_of(work.expr),
               std::format("`{}` is not a value", spelling(context, last)));
        set_type(work.expr, of(TypeKind::error));
        return;
    }
    const std::optional<names::SymbolId> symbol = resolved(last);
    // A value before the last segment makes it a member of that value, and a type makes it a
    // member or a case of the type. Neither is typed yet.
    if (!symbol || !through_modules(segments)) {
        set_type(work.expr, of(TypeKind::error));
        return;
    }
    switch (names::symbol(context.resolution, *symbol).kind) {
        case SymbolKind::local:
        case SymbolKind::param:
        case SymbolKind::self_value:
        case SymbolKind::field:
        case SymbolKind::constant:
            value_path(work, segments, *symbol);
            return;
        case SymbolKind::function:
            report(kTypeMismatch, span_of(work.expr),
                   std::format("`{}` is a function, which can only be called",
                               spelling(context, last)));
            break;
        default:
            break;
    }
    set_type(work.expr, of(TypeKind::error));
}

void Walker::value_path(const ExprWork& work, const SegmentList& segments, names::SymbolId value) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, value);
    const std::optional<TypeRef> declared = declared_type(context, value);
    // A module constant with no annotation is typed at its first use, and then the path again. One
    // that is being typed names itself, through others or not: it has no type.
    if (!declared && named.kind == SymbolKind::constant && !open_constants_[value.index]) {
        work_.emplace_back(work);
        enter_constant(value);
        return;
    }
    TypeRef type = declared.value_or(of(TypeKind::error));
    // In an impl for an instance of a generic struct, a bare field needs its type arguments.
    if (named.kind == SymbolKind::field && named.parent &&
        declared_type(context, *named.parent) != body_.self_type) {
        hand_off(span_of(work.expr), HandoffReason::generic_member);
        type = of(TypeKind::handed_off);
    }
    if (is_untyped(kind_of(type))) {
        const bool floating = kind_of(type) == TypeKind::untyped_float;
        type =
            taken(work.expected, floating).value_or(of(floating ? TypeKind::f64 : TypeKind::i64));
    }
    set_type(work.expr, type);

    // A module before the value has no target and no type.
    std::vector<SegmentInfo> infos(
        segments.size(), SegmentInfo{.target = std::nullopt, .type = of(TypeKind::error)});
    infos.back() = SegmentInfo{.target = Target{.kind = value_target(named.kind),
                                                .symbol = value,
                                                .builtin_member = {},
                                                .type = {}},
                               .type = type};
    tables().paths.insert_or_assign(work.expr.index, std::move(infos));
}

// Leaves the initializer as the next item, in the body of the constant's module.
void Walker::enter_constant(names::SymbolId constant) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, constant);
    const auto* id = std::get_if<DeclId>(&named.site);
    if (!named.module || id == nullptr) {
        return;
    }
    const auto* declaration = std::get_if<ConstDecl>(&tree(context, *named.module).decl(*id).data);
    if (declaration == nullptr) {
        return;
    }
    open_constants_[constant.index] = true;
    work_.emplace_back(
        ConstantWork{.constant = constant, .init = declaration->init, .resume = body_});
    body_ =
        Body{.module = *named.module, .result = of(TypeKind::void_type), .self_type = std::nullopt};
    push(declaration->init, untyped_expected(declaration->init));
}

}  // namespace nex::analysis::detail
