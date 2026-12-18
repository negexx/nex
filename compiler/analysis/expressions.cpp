// Literals, parentheses, self and paths.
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

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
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
    if (kind == SymbolKind::enum_case) {
        return TargetKind::enum_case;
    }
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
        push(paren.inner, work.expected, work.site, work.returned);
        return;
    }
    set_type(work.expr, type_of(paren.inner));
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
    const std::optional<std::size_t> head = value_head(segments);
    if (!head) {
        type_path(work, segments);
        return;
    }
    if (const auto value = resolved(segment_at(segments, *head));
        value && awaits_constant(work, *value)) {
        return;
    }
    const std::expected<FoundMember, TypeRef> found =
        value_path(work.expr, segments, *head, work.expected);
    if (!found) {
        set_type(work.expr, found.error());
    } else if (found->method) {
        report(kTypeMismatch, span_of(work.expr), "a method can only be called");
        set_type(work.expr, of(TypeKind::error));
    } else {
        set_type(work.expr, found->type);
    }
}

void Walker::type_path(const ExprWork& work, const SegmentList& segments) {
    const Context& context = context_;
    const Span last = segments.back();
    const std::optional<names::SymbolId> symbol = resolved(last);
    if (!symbol) {
        set_type(work.expr, unresolved_path(segments));
        return;
    }
    const std::string_view text = spelling(context, last);
    switch (names::symbol(context.resolution, *symbol).kind) {
        case SymbolKind::enum_case: {
            const std::expected<CaseUse, TypeRef> use = path_case(work.expected, segments, *symbol);
            case_value(work.expr, use);
            if (use) {
                std::vector<SegmentInfo> infos(
                    segments.size(),
                    SegmentInfo{.target = std::nullopt, .type = of(TypeKind::error)});
                infos.back() =
                    SegmentInfo{.target = tables().targets[work.expr.index], .type = use->type};
                tables().paths.insert_or_assign(work.expr.index, std::move(infos));
            }
            return;
        }
        case SymbolKind::function:
        case SymbolKind::method:
            report(kTypeMismatch, span_of(work.expr),
                   std::format("`{}` is a function, which can only be called", text));
            break;
        case SymbolKind::test_context:
            report(kTypeMismatch, span_of(work.expr), std::format("`{}` is not a value", text));
            break;
        default:
            break;
    }
    set_type(work.expr, of(TypeKind::error));
}

// A case of an enum with no type parameters is a value too, where a member follows it. The types
// and modules before a value are passed over.
std::optional<std::size_t> Walker::value_head(const SegmentList& segments) const {
    const Context& context = context_;
    std::size_t index = 0;
    for (const Span segment : segments) {
        const std::optional<names::SymbolId> symbol = resolved(segment);
        if (!symbol) {
            break;
        }
        const names::Symbol& named = names::symbol(context.resolution, *symbol);
        switch (named.kind) {
            case SymbolKind::module:
            case SymbolKind::struct_type:
            case SymbolKind::enum_type:
            case SymbolKind::type_alias:
            case SymbolKind::builtin_type:
                ++index;
                continue;
            case SymbolKind::local:
            case SymbolKind::param:
            case SymbolKind::self_value:
            case SymbolKind::field:
            case SymbolKind::constant:
                return index;
            case SymbolKind::enum_case:
                if (index + 1 < segments.size() && named.module && named.parent) {
                    const auto own = declared_type(context, *named.parent);
                    if (own && data_of(*own).arguments.empty()) {
                        return index;
                    }
                }
                return std::nullopt;
            default:
                return std::nullopt;
        }
    }
    return std::nullopt;
}

// A module constant with no annotation is typed at its first use, and then the path again. One that
// is being typed names itself, through others or not: it has no type.
bool Walker::awaits_constant(const ExprWork& work, names::SymbolId value) {
    const Context& context = context_;
    if (names::symbol(context.resolution, value).kind != SymbolKind::constant ||
        declared_type(context, value) || open_constants_[value.index]) {
        return false;
    }
    work_.emplace_back(work);
    enter_constant(value);
    return true;
}

std::expected<FoundMember, TypeRef> Walker::value_path(ExprId expr, const SegmentList& segments,
                                                       std::size_t head,
                                                       std::optional<TypeRef> expected) {
    const Context& context = context_;
    const std::optional<names::SymbolId> value = resolved(segment_at(segments, head));
    if (!value) {
        return std::unexpected{of(TypeKind::error)};
    }
    const names::Symbol& named = names::symbol(context.resolution, *value);
    std::optional<TypeRef> declared = declared_type(context, *value);
    if (named.kind == SymbolKind::enum_case && named.parent) {
        declared = declared_type(context, *named.parent);
    }
    TypeRef type = declared.value_or(of(TypeKind::error));
    // In an impl for an instance of a generic struct, a bare field needs its type arguments.
    if (named.kind == SymbolKind::field && named.parent &&
        declared_type(context, *named.parent) != body_.self_type) {
        hand_off(segment_at(segments, head), HandoffReason::generic_member);
        type = of(TypeKind::handed_off);
    }
    if (is_untyped(kind_of(type))) {
        // Only the value itself takes what is expected: a member of it has its own type.
        const bool floating = kind_of(type) == TypeKind::untyped_float;
        const std::optional<TypeRef> wanted =
            head + 1 == segments.size() ? taken(expected, floating) : std::nullopt;
        type = wanted.value_or(of(floating ? TypeKind::f64 : TypeKind::i64));
    }

    // A module before the value has no target and no type.
    std::vector<SegmentInfo> infos(
        segments.size(), SegmentInfo{.target = std::nullopt, .type = of(TypeKind::error)});
    std::expected<FoundMember, TypeRef> found{
        FoundMember{.target = Target{.kind = value_target(named.kind),
                                     .symbol = value,
                                     .builtin_member = {},
                                     .type = {}},
                    .type = type,
                    .method = false}};
    infos[head] = SegmentInfo{.target = found->target, .type = type};
    if (named.kind == SymbolKind::enum_case && !payload_types(context_, *value).empty()) {
        report(kTypeMismatch, segment_at(segments, head),
               std::format("`{}` takes arguments", named.name));
        found = std::unexpected{of(TypeKind::error)};
    }
    for (std::size_t at = head + 1; found && at < segments.size(); ++at) {
        if (found->method) {
            report(kTypeMismatch, segment_at(segments, at - 1), "a method can only be called");
            found = std::unexpected{of(TypeKind::error)};
            break;
        }
        found = value_member(found->type, segment_at(segments, at));
        if (found) {
            infos[at] = SegmentInfo{.target = found->target,
                                    .type = found->method ? of(TypeKind::error) : found->type};
        }
        // The handoff of a segment covers the segments after it: slice 6 looks them up once it
        // has the type.
        if (found && !found->method && kind_of(found->type) == TypeKind::handed_off &&
            at + 1 < segments.size()) {
            found = std::unexpected{of(TypeKind::handed_off)};
        }
    }
    tables().paths.insert_or_assign(expr.index, std::move(infos));
    return found;
}

// A type parameter is a type, so it is no value by itself, and what follows it is looked up with
// the type that it stands for. So is a static member that only a generic impl supplies. The
// appendix lists what a built-in type has, so another name after one is no member (R13). A case
// with type parameters stands before a member only when nothing gives its type arguments. The
// other reasons that reach here are of later checks.
TypeRef Walker::unresolved_path(const SegmentList& segments) {
    const Context& context = context_;
    if (deferred_reason(segments.front()) == names::DeferReason::generic_type) {
        if (segments.size() == 1) {
            report(kTypeMismatch, segments.front(),
                   std::format("`{}` is a type parameter, not a value",
                               spelling(context, segments.front())));
            return of(TypeKind::error);
        }
        hand_off(segment_at(segments, 1), HandoffReason::generic_member);
        return of(TypeKind::handed_off);
    }
    std::optional<names::SymbolId> before;
    Span before_at{};
    for (const Span segment : segments) {
        const std::optional<names::SymbolId> symbol = resolved(segment);
        if (symbol) {
            before = symbol;
            before_at = segment;
            continue;
        }
        if (!before) {
            break;
        }
        const names::Symbol& named = names::symbol(context.resolution, *before);
        if (named.kind == SymbolKind::enum_case) {
            if (named.module) {
                hand_off(segment, HandoffReason::generic_member);
                return of(TypeKind::handed_off);
            }
            report(kCannotInfer, before_at,
                   std::format("nothing here gives the type arguments of `{}`", named.name));
        } else if (deferred_reason(segment) == names::DeferReason::generic_type) {
            hand_off(segment, HandoffReason::generic_impl_member);
            return of(TypeKind::handed_off);
        } else if (deferred_reason(segment) == names::DeferReason::library_member) {
            const std::optional<TypeRef> type = library_type(*before);
            if (type && kind_of(*type) != TypeKind::error) {
                missing_member(*type, segment);
            }
        }
        break;
    }
    return of(TypeKind::error);
}

std::optional<TypeRef> Walker::library_type(names::SymbolId type) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, type);
    if (named.kind == SymbolKind::type_alias) {
        return declared_type(context, type);
    }
    const auto shape = std::ranges::find(kBuiltinShapes, named.name, &BuiltinShape::name);
    return shape == kBuiltinShapes.end() ? std::nullopt : std::optional{of(shape->kind)};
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
    body_ = Body{.module = *named.module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::constant};
    // Where no source waits, the work pushed above goes on at once.
    push_sources(std::array{declaration->init});
}

}  // namespace nex::analysis::detail
