// Array literals, indexes and ranges, get, and the places where a view is formed from an owner
// (slice 5 spec, Views, arrays and indexing; R4 and R5).
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constants.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/integer.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

[[nodiscard]] constexpr bool is_view_kind(TypeKind kind) noexcept {
    return kind == TypeKind::view || kind == TypeKind::view_mut;
}

[[nodiscard]] constexpr bool is_untyped_kind(TypeKind kind) noexcept {
    return kind == TypeKind::untyped_integer || kind == TypeKind::untyped_float;
}

}  // namespace

// ----- Forming a view -----

void Walker::require_at(ExprId value, TypeRef expected, ViewSite site, Span at,
                        DiagnosticCode code) {
    const TypeRef actual = type_of(value);
    if (!goes_with(actual, expected) && !form_view(value, expected, site)) {
        report_mismatch(code, at, expected, actual);
    }
}

bool Walker::form_view(ExprId value, TypeRef expected, ViewSite site) {
    if (!may_form(site, kind_of(expected))) {
        return false;
    }
    Context& context = context_;
    const auto elements = view_elements(context.result.types, type_of(value), expected);
    if (!elements || !goes_with(elements->first, elements->second)) {
        return false;
    }
    if (std::optional<ExprInfo>& info = tables().expressions[value.index]) {
        info->converted = expected;
    }
    return true;
}

// ----- Array literals -----

std::optional<TypeRef> Walker::expected_element(std::optional<TypeRef> expected) const {
    if (!expected) {
        return std::nullopt;
    }
    const TypeKind kind = kind_of(*expected);
    if (kind == TypeKind::array || is_view_kind(kind)) {
        return type_table().argument(*expected, 0);
    }
    return is_unknown(kind) || is_untyped_kind(kind) ? expected : std::nullopt;
}

bool Walker::leads_as_literal(ArrayElement element) const {
    // A match is one where an arm of it is, which the sources have found.
    const ExprId value = without_parentheses(element.value);
    if (std::holds_alternative<Match>(syntax().expr(value).data)) {
        return !element.spread && sources_[body_.module.index][value.index].array;
    }
    const auto literal_at = [this](ExprId expr) {
        return std::get_if<ArrayLiteral>(&syntax().expr(without_parentheses(expr)).data);
    };
    const ArrayLiteral* literal = literal_at(element.value);
    if (literal == nullptr) {
        return false;
    }
    const std::span<const ArrayElement> inner = syntax().list(literal->elements);
    // A spread gives the elements of its literal, so those have to be literals in turn.
    return element.spread ? std::ranges::any_of(inner,
                                                [&literal_at](const ArrayElement each) {
                                                    return literal_at(each.value) != nullptr;
                                                })
                          : !inner.empty();
}

// A literal of literals is not the scalar that literal_element gives, so one of those leads before
// any, a float before an integer as there. So does one that puts literals into a type of its own,
// as Option.some does. Where one needs a context, an element that literals give a type leads, in
// whatever place it stands; else the elements are typed from the first on, so that one mistake is
// reported once.
std::optional<ArrayElement> Walker::lead_element(std::span<const ArrayElement> elements) {
    // Wraps literals, needs no context, its source, is wide.
    using LeadRank = std::tuple<bool, bool, Source, bool>;
    std::optional<ArrayElement> nested;
    LeadRank nested_rank;
    std::optional<ArrayElement> literal;  // one that is not a literal of literals
    LeadRank literal_rank;
    bool needs_context = false;
    for (const ArrayElement element : elements) {
        const Source source = source_of(ExprRef{.module = body_.module, .expr = element.value});
        if (source == Source::itself) {
            return element;
        }
        needs_context = needs_context || source == Source::context;
        const SourceMark& mark = sources_[body_.module.index][element.value.index];
        const bool nests = leads_as_literal(element);
        const LeadRank rank{!nests && mark.wraps, source != Source::context, source, mark.wide};
        if (nests) {
            if (!nested || rank > nested_rank) {
                nested = element;
                nested_rank = rank;
            }
        } else if (mark.literals && (!literal || rank > literal_rank)) {
            literal = element;
            literal_rank = rank;
        }
    }
    if (nested) {
        return nested;
    }
    if (literal && (needs_context || std::get<0>(literal_rank))) {
        return literal;
    }
    return needs_context ? std::optional{elements.front()} : std::nullopt;
}

TypeRef Walker::literal_element(std::span<const ArrayElement> elements) {
    Source source = Source::integers;
    bool wide = false;
    for (const ArrayElement element : elements) {
        source =
            std::max(source, source_of(ExprRef{.module = body_.module, .expr = element.value}));
        wide = wide || sources_[body_.module.index][element.value.index].wide;
    }
    return literal_default(source, wide);
}

TypeRef Walker::any_length(TypeRef element) {
    Context& context = context_;
    return context.result.types.intern(
        TypeData{.kind = TypeKind::array,
                 .arguments = context.result.types.list(std::array{element}),
                 .length = {},
                 .symbol = {}});
}

// A spread is asked for an array of the element, of any length. The last one pushed runs first.
void Walker::push_elements(std::span<const ArrayElement> elements, TypeRef element) {
    const TypeKind kind = kind_of(element);
    std::optional<TypeRef> spread;
    for (const ArrayElement each : elements | std::views::reverse) {
        if (!each.spread) {
            push(each.value, element);
            continue;
        }
        if (!spread) {
            spread = is_unknown(kind) || is_untyped_kind(kind) ? element : any_length(element);
        }
        push(each.value, spread);
    }
}

void Walker::begin_array(const ExprWork& work, std::span<const ArrayElement> elements,
                         std::optional<TypeRef> element) {
    if (!element || is_open(*element)) {
        if (!element && elements.empty()) {
            report(kCannotInfer, span_of(work.expr), "`[]` needs an expected array or view type");
            set_type(work.expr, of(TypeKind::error));
            return;
        }
        std::vector<ExprId> values;
        values.reserve(elements.size());
        for (const ArrayElement each : elements) {
            values.push_back(each.value);
        }
        if (awaits_sources(Work{work}, values)) {
            return;
        }
        if (const std::optional<ArrayElement> lead = lead_element(elements)) {
            work_.emplace_back(ExprWork{
                .expr = work.expr, .step = 2, .expected = work.expected, .site = work.site});
            push(lead->value,
                 element && lead->spread ? std::optional{any_length(*element)} : element);
            return;
        }
        if (!element) {
            element = literal_element(elements);
        }
    }
    resume(work);
    push_elements(elements, *element);
}

// The steps: 1 finishes a literal whose element was known from the start or comes from literals, 2
// follows the element that leads, and 3 finishes that one. An array of any length is not the type
// of an element, so where one is asked for the elements give the type as where nothing is asked,
// and each of them that leads is asked for it.
void Walker::expression(const ExprWork& work, const ArrayLiteral& literal) {
    const std::span<const ArrayElement> elements = syntax().list(literal.elements);
    std::optional<TypeRef> element = expected_element(work.expected);
    if (work.step == 0) {
        begin_array(work, elements, element);
        return;
    }
    if (!element || is_open(*element)) {
        if (const std::optional<ArrayElement> lead = lead_element(elements)) {
            element = type_of(lead->value);
            const TypeKind kind = kind_of(*element);
            if (lead->spread && kind == TypeKind::array) {
                element = type_table().argument(*element, 0);
            } else if (lead->spread && !is_unknown(kind)) {
                element = of(TypeKind::error);  // no array, which array_of reports
            }
        } else if (!element) {
            element = literal_element(elements);
        }
    }
    if (work.step == 2) {
        resume(work);
        push_elements(elements, *element);  // the one that leads is typed already
        return;
    }
    set_type(work.expr, array_of(work.expr, elements, *element));
}

bool Walker::is_open(TypeRef type) const noexcept {
    return context_.get().result.types.openness(type) != Openness::closed;
}

// Where an array of any length is still asked for, no element is a literal of literals, so the
// first one gives the type that the others are checked against. So it does in a constant made of
// literals, whose elements can be arrays.
std::optional<TypeRef>
Walker::spread_element(ExprId literal, std::span<const ArrayElement> elements, TypeRef element) {
    if (!is_open(element) && !is_untyped_kind(kind_of(element))) {
        return element;
    }
    if (elements.empty()) {
        report(kCannotInfer, span_of(literal), "`[]` needs an expected array or view type");
        return std::nullopt;
    }
    const TypeRef first = type_of(elements.front().value);
    if (elements.front().spread && kind_of(first) == TypeKind::array) {
        return type_table().argument(first, 0);
    }
    return first;
}

// R5: a spread takes a fixed array and adds its length. The length of a literal does not depend on
// what is expected of it, so the place that expects another reports that.
TypeRef Walker::array_of(ExprId literal, std::span<const ArrayElement> elements, TypeRef element) {
    std::uint64_t length = 0;
    bool counted = true;
    bool open =
        false;  // the length of a spread is open (none is since slice 6), and so is the whole
    bool overflowed = false;
    bool failed = false;
    const auto add = [&length, &overflowed](std::uint64_t more) {
        overflowed = overflowed || more > std::numeric_limits<std::uint64_t>::max() - length;
        length += more;
    };
    const std::optional<TypeRef> checked_against = spread_element(literal, elements, element);
    if (!checked_against) {
        return of(TypeKind::error);
    }
    element = *checked_against;
    std::optional<Agreement> agreed = agreement_of(element);
    for (const ArrayElement each : elements) {
        const TypeRef type = type_of(each.value);
        if (!each.spread) {
            require(type, element, span_of(each.value), kTypeMismatch);
            join_value(element, agreed, each.value, type, false);
            add(1);
            continue;
        }
        const TypeData& data = data_of(type);
        if (data.kind == TypeKind::array) {
            const TypeRef spread = type_table().argument(type, 0);
            require(spread, element, span_of(each.value), kTypeMismatch);
            join_value(element, agreed, each.value, spread, true);
            // No expression has an array of any length.
            open = open || data.open_length;
            add(data.length.value_or(0));
        } else if (data.kind == TypeKind::handed_off) {
            counted = false;
        } else {
            failed = true;
            if (data.kind != TypeKind::error) {
                report(kTypeMismatch, span_of(each.value),
                       std::format("a spread takes a fixed array, not `{}`", spell(type)));
            }
        }
    }
    // A literal that is not counted is typed again, and its spreads are checked then.
    if (counted || failed) {
        require_copy_spreads(elements, element);
    }
    if (failed || kind_of(element) == TypeKind::error) {
        return of(TypeKind::error);
    }
    if (!counted) {
        return of(TypeKind::handed_off);
    }
    if (overflowed && !open) {
        report(kConstantOverflow, span_of(literal), "the array length does not fit `usize`");
        return of(TypeKind::error);
    }
    Context& context = context_;
    const TypeData array{.kind = TypeKind::array,
                         .arguments = context.result.types.list(std::array{element}),
                         .length = open ? std::nullopt : std::optional{length},
                         .symbol = {},
                         .open_length = open};
    const TypeRef type = context.result.types.intern(array);
    record_elements_said(literal, array, type, agreed);
    return type;
}

// ADR 0017, clarification 10. A spread of another type than the literal's is reported already.
// Where the elements of its source are not solved, those of the literal stand for them, and where
// neither is solved, fill_parts checks.
void Walker::require_copy_spreads(std::span<const ArrayElement> elements, TypeRef element) {
    for (const ArrayElement each : elements) {
        if (!each.spread || kind_of(type_of(each.value)) != TypeKind::array) {
            continue;
        }
        const TypeRef source = type_table().argument(type_of(each.value), 0);
        const TypeRef copied = type_table().has_handed_off(source) ? element : source;
        if (goes_with(source, element) && !type_table().has_handed_off(copied)) {
            require_copy_spread(each.value, copied);
        }
    }
}

void Walker::require_copy_spread(ExprId source, TypeRef element) {
    if (is_copy(element)) {
        return;
    }
    Context& context = context_;
    const auto [message, added] = context.uncopied.try_emplace(element);
    if (added) {
        message->second =
            std::format("a spread needs `Copy` elements, and `{}` is not", spell(element));
    }
    report_shared(context, body_.module, kTypeMismatch, span_of(source), message->second);
}

// An array of what its elements say they are of.
void Walker::record_elements_said(ExprId literal, TypeData array, TypeRef typed,
                                  const std::optional<Agreement>& agreed) {
    if (!agreed) {
        return;
    }
    array.arguments = type_table().list(std::array{agreed->type});
    record_said(literal, type_table().intern(array), typed);
}

// ----- Indexes and ranges -----

// What is expected is asked of a base that has no type of its own, such as a literal: an index asks
// it for elements of that type, and a range for the elements of the view that is expected. A base
// whose elements have a type is asked for nothing, so that each of them is not reported.
void Walker::expression(const ExprWork& work, const Index& index) {
    const Subscript& subscript = index.subscript;
    if (work.step == 0) {
        if (work.expected && awaits_sources(Work{work}, std::array{index.base})) {
            return;
        }
        std::optional<TypeRef> base;
        if (work.expected && !synthesizes(index.base)) {
            const TypeKind kind = kind_of(*work.expected);
            if (subscript.is_range) {
                if (is_view_kind(kind)) {
                    base = any_length(type_table().argument(*work.expected, 0));
                } else if (is_open(*work.expected)) {
                    base = work.expected;  // a range of arrays of any length is one of them
                }
            } else if (is_view_kind(kind)) {
                // A view is formed from an array of the elements.
                base = any_length(any_length(type_table().argument(*work.expected, 0)));
            } else if (kind != TypeKind::void_type) {
                base = any_length(*work.expected);
            }
        }
        resume(work);
        if (subscript.upper) {
            push(*subscript.upper, of(TypeKind::usize));
        }
        if (subscript.lower) {
            push(*subscript.lower, of(TypeKind::usize));
        }
        push(index.base, base);
        return;
    }
    set_type(work.expr, index_type(work.expr, index));
}

TypeRef Walker::index_type(ExprId expr, const Index& index) {
    const TypeRef base = type_of(index.base);
    const TypeData& data = data_of(base);
    const bool range = index.subscript.is_range;
    const auto refuse = [&] {
        const Span before = span_of(index.base);
        const std::optional<ExprId> bound =
            index.subscript.lower ? index.subscript.lower : index.subscript.upper;
        const std::uint32_t end = bound ? span_of(*bound).begin : span_of(expr).end;
        const Span gap{.file = before.file, .begin = before.end, .end = end};
        report(kBadOperand, token_in(context_, gap, TokenKind::l_bracket),
               std::format("`{}` cannot be indexed", spell(base)));
        return of(TypeKind::error);
    };
    switch (data.kind) {
        case TypeKind::error:
        case TypeKind::handed_off:
            return base;
        case TypeKind::str:
            if (!range) {
                return refuse();  // R5
            }
            check_bounds(base, index);
            return base;
        case TypeKind::array:
        case TypeKind::buffer:
        case TypeKind::view:
        case TypeKind::view_mut:
            break;
        default:
            return refuse();
    }
    check_bounds(base, index);
    if (!range) {
        return type_table().argument(base, 0);
    }
    if (data.kind == TypeKind::view_mut) {
        return base;  // slice 8 rejects one from a read parameter
    }
    Context& context = context_;
    const ListRef element = context.result.types.list(std::array{type_table().argument(base, 0)});
    return context.result.types.intern(
        TypeData{.kind = TypeKind::view, .arguments = element, .length = {}, .symbol = {}});
}

// Every bound is a usize. Constant ones of a fixed array are within it and, from the start, in
// order. At most one of those is reported for a subscript.
void Walker::check_bounds(TypeRef base, const Index& index) {
    const Subscript& subscript = index.subscript;
    for (const std::optional<ExprId>& bound : {subscript.lower, subscript.upper}) {
        if (bound && !goes_with(type_of(*bound), of(TypeKind::usize))) {
            report(
                kBadIndex, span_of(*bound),
                std::format("an index or a bound is a `usize`, not `{}`", spell(type_of(*bound))));
        }
    }
    const TypeData& data = data_of(base);
    if (data.kind != TypeKind::array || !data.length) {
        return;
    }
    const std::uint64_t length = *data.length;

    // A bound that is constant, with its expression.
    struct Constant {
        ExprId at;
        std::uint64_t value{};
    };

    const auto constant = [&](const std::optional<ExprId>& bound,
                              bool from_end) -> std::optional<Constant> {
        const std::optional<std::uint64_t> value = constant_bound(bound, from_end);
        if (!bound || !value) {
            return std::nullopt;
        }
        return Constant{.at = *bound, .value = *value};
    };
    const auto lower = constant(subscript.lower, subscript.lower_from_end);
    const auto upper = constant(subscript.upper, subscript.upper_from_end);
    const auto outside = [&](ExprId at) {
        report(kBadIndex, span_of(at), std::format("outside an array of length {}", length));
    };
    if (!subscript.is_range) {
        if (lower && lower->value >= length) {
            outside(lower->at);
        }
    } else if (lower && lower->value > length) {
        outside(lower->at);
    } else if (upper && upper->value > length) {
        outside(upper->at);
    } else if (lower && upper && lower->value > upper->value) {
        report(kBadIndex, span_of(lower->at),
               std::format("the range starts at {} and ends at {}", lower->value, upper->value));
    }
}

std::optional<std::uint64_t> Walker::constant_bound(std::optional<ExprId> bound, bool from_end) {
    if (!bound || from_end) {
        return std::nullopt;
    }
    const std::optional<ExprInfo>& info =
        context_.get().result.modules[body_.module.index].expressions[bound->index];
    if (!info || kind_of(info->type) != TypeKind::usize) {
        return std::nullopt;
    }
    const ExprId inner = without_parentheses(*bound);
    const ExprData& data = syntax().expr(inner).data;
    if (const auto* path = std::get_if<PathExpr>(&data)) {
        const SegmentList segments = syntax().list(path->path.segments);
        const std::optional<std::size_t> head = value_head(segments);
        if (!head || *head + 1 != segments.size()) {
            return std::nullopt;
        }
        const std::optional<names::SymbolId> named = resolved(segments.back());
        const std::optional<ValueId> value = named ? evaluator_.value_of(*named) : std::nullopt;
        return value ? evaluator_.as_unsigned(*value) : std::nullopt;
    }
    const auto* literal = std::get_if<Literal>(&data);
    if (literal == nullptr || literal->kind != LiteralKind::integer) {
        return std::nullopt;
    }
    const auto value = ExactInteger::parse(spelling(context_, span_of(inner)));
    return value ? value->as_unsigned() : std::nullopt;
}

// ----- Copy types -----

// What is found is kept for every part, so that a type is looked at once however many types hold
// it.
bool Walker::is_copy(TypeRef type) {
    if (const auto found = copy_.find(type); found != copy_.end()) {
        return found->second;  // before the stack, which allocates
    }
    std::vector<TypeRef> stack{type};
    while (!stack.empty()) {
        const TypeRef at = stack.back();
        if (copy_.contains(at)) {
            stack.pop_back();
            continue;
        }
        const TypeData& data = data_of(at);
        bool copy = true;
        bool waits = false;
        switch (data.kind) {
            case TypeKind::view_mut:
            case TypeKind::array:
            case TypeKind::buffer:
            case TypeKind::string:
            case TypeKind::file:
            case TypeKind::structure:  // no struct is Copy until @derive(Copy) exists
                copy = false;
                break;
            case TypeKind::enumeration:
                copy = data.symbol && payload_free(*data.symbol);
                break;
            case TypeKind::generic_param:
                // A type parameter is Copy exactly where it declares Copy.
                copy = data.symbol && constraints_of(context_.get(), *data.symbol).copy;
                break;
            case TypeKind::option:
            case TypeKind::result:
                // An Option and a Result have at most two.
                for (std::size_t index = 0; index < type_table().arity(at); ++index) {
                    const TypeRef part = type_table().argument(at, index);
                    if (const auto found = copy_.find(part); found != copy_.end()) {
                        copy = copy && found->second;
                    } else {
                        stack.push_back(part);
                        waits = true;
                    }
                }
                break;
            default:
                break;  // the scalars, void, str, View, the error types and what is not known
        }
        if (!waits) {
            copy_.emplace(at, copy);
            stack.pop_back();
        }
    }
    return copy_.at(type);
}

void Walker::require_copy_element(TypeRef receiver, ExprId call) {
    if (type_table().arity(receiver) == 0) {
        return;
    }
    const TypeRef element = type_table().argument(receiver, 0);
    if (!is_copy(element)) {
        report(kTypeMismatch, span_of(call),
               std::format("`get` needs a `Copy` element, and `{}` is not", spell(element)));
    }
}

}  // namespace nex::analysis::detail
