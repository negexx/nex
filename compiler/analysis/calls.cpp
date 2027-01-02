// The calls of functions, methods, cases, print, assert and expect: the count and types of the
// arguments. And the conversions between scalars.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/literals.hpp"
#include "analysis/member_tables.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

constexpr std::string_view kPrint{"print"};
constexpr std::string_view kReplace{"replace"};
// The built-in type of the test context.
constexpr std::string_view kExpect{"expect"};

[[nodiscard]] bool is_scalar(TypeKind kind) noexcept {
    return kind == TypeKind::boolean || is_integer(kind) || kind == TypeKind::f32 ||
           kind == TypeKind::f64;
}

// Whether a value of source converts to target, the identity apart: the conversions that keep
// every value on every target (reference, Integer types and conversions).
[[nodiscard]] bool widens(TypeKind source, TypeKind target) noexcept {
    using enum TypeKind;
    const auto one_of = [source](std::initializer_list<TypeKind> sources) {
        return std::ranges::contains(sources, source);
    };
    switch (target) {
        case u16:
            return source == u8;
        case u32:
            return one_of({u8, u16});
        case u64:
        case usize:
            return one_of({u8, u16, u32});
        case i16:
            return one_of({i8, u8});
        case i32:
            return one_of({i8, i16, u8, u16});
        case i64:
            return one_of({i8, i16, i32, u8, u16, u32});
        case isize:
            return one_of({i8, i16, i32, u8, u16});
        default:
            return false;
    }
}

}  // namespace

// The base of a member callee is typed first, and expect types its second argument after the first.
void Walker::expression(const ExprWork& work, const Call& call) {
    if (work.step == 0) {
        begin_call(work, call);
        return;
    }
    const ExprData& callee = syntax().expr(without_parentheses(call.callee)).data;
    if (const auto* access = std::get_if<Member>(&callee); access != nullptr && work.step == 1) {
        begin_member_call(work, call, *access);
        return;
    }
    finish_call(work, call);
}

void Walker::begin_call(const ExprWork& work, const Call& call) {
    const ExprData& callee = syntax().expr(without_parentheses(call.callee)).data;
    if (const auto* access = std::get_if<Member>(&callee)) {
        resume(work);
        push(access->base);
    } else if (const auto* name = std::get_if<ContextCase>(&callee)) {
        begin_case_call(work, call,
                        context_case(work.expected, syntax().span(name->name),
                                     syntax().list(call.args).size()));
    } else if (const auto* path = std::get_if<PathExpr>(&callee)) {
        begin_path_call(work, call, *path);
    } else {
        not_a_function(work, call);
    }
}

void Walker::begin_path_call(const ExprWork& work, const Call& call, const PathExpr& path) {
    const Context& context = context_;
    const SegmentList segments = syntax().list(path.path.segments);
    const FoundName last = look_up(segments.back());
    if (last.deferred == names::DeferReason::wrong_kind) {
        set_callee_type(call.callee, of(TypeKind::error));
        not_a_function(work, call);
        return;
    }
    if (const std::optional<ValueHead> head = find_value(segments, last)) {
        begin_value_path_call(work, call, segments, *head);
        return;
    }
    const std::optional<names::SymbolId> symbol = last.symbol;
    if (!symbol) {
        if (segments.size() == 2 &&
            deferred_reason(segments.front()) == names::DeferReason::generic_type) {
            if (const std::optional<TypeRef> parameter = generic_named(segments.front())) {
                begin_constraint_static_call(work, call, *parameter, segments.back());
                return;
            }
        }
        const TypeRef type = unresolved_path(segments);
        set_callee_type(call.callee, type);
        skip_call(work, call, type);
        return;
    }
    const names::Symbol& callee = names::symbol(context.resolution, *symbol);
    switch (callee.kind) {
        case SymbolKind::function:
            if (const std::optional<Callee> function = callee_of(*symbol)) {
                name_callee(work, call,
                            Target{.kind = callee.module ? TargetKind::function
                                                         : TargetKind::builtin_function,
                                   .symbol = symbol,
                                   .builtin_member = {},
                                   .type = {}});
                begin_checked_call(work, call, *function, callee.name);
                return;
            }
            break;  // one with no signature
        case SymbolKind::method:
            if (callee.parent == context.queries.builtin(kExpect)) {
                begin_expect_call(work, call, *symbol);
            } else {
                begin_static_call(work, call, segments, *symbol);
            }
            return;
        case SymbolKind::enum_case:
            // A case with no payload is a value, so a call of it calls no function.
            if (declares_no_payload(*symbol)) {
                set_callee_type(call.callee, of(TypeKind::error));
                not_a_function(work, call);
                return;
            }
            begin_case_call(
                work, call,
                path_case(work.expected, segments, *symbol, syntax().list(call.args).size()));
            return;
        case SymbolKind::builtin_type:
        case SymbolKind::type_alias:
            if (const std::optional<TypeRef> target = conversion_target(*symbol)) {
                begin_conversion(work, call, *target);
                return;
            }
            break;
        case SymbolKind::test_context:
            set_callee_type(call.callee, of(TypeKind::error));
            not_a_function(work, call);
            return;
        default:
            break;
    }
    set_callee_type(call.callee, of(TypeKind::error));
    skip_call(work, call, of(TypeKind::error));
}

void Walker::begin_value_path_call(const ExprWork& work, const Call& call,
                                   const SegmentList& segments, ValueHead head) {
    const ExprId named = without_parentheses(call.callee);
    const std::expected<FoundMember, TypeRef> found =
        value_path(named, segments, head, std::nullopt);
    if (!found) {
        set_callee_type(call.callee, found.error());
        skip_call(work, call, found.error());
    } else if (found->method) {
        begin_method_call(work, call, tables().paths.find(named.index)[segments.size() - 2].type,
                          *found);
    } else {
        set_callee_type(call.callee, found->type);
        not_a_function(work, call);
    }
}

void Walker::begin_member_call(const ExprWork& work, const Call& call, const Member& access) {
    const TypeRef receiver = type_of(access.base);
    const std::expected<FoundMember, TypeRef> found =
        value_member(receiver, syntax().span(access.name));
    if (!found) {
        set_callee_type(call.callee, found.error());
        skip_call(work, call, found.error());
    } else if (found->method) {
        begin_method_call(work, call, receiver, *found);
    } else {
        tables().targets.set(without_parentheses(call.callee).index, found->target);
        set_callee_type(call.callee, found->type);
        report(kTypeMismatch, span_of(work.expr), "only a function can be called");
        skip_call(work, call, of(TypeKind::error));
    }
}

void Walker::begin_method_call(const ExprWork& work, const Call& call, TypeRef receiver,
                               const FoundMember& method) {
    const Context& context = context_;
    name_callee(work, call, method.target);
    if (!method.target.symbol) {
        const std::optional<names::SymbolId> owner = owner_of(receiver);
        const auto built_in =
            owner ? names::find_builtin_member(names::symbol(context.resolution, *owner).name,
                                               method.target.builtin_member)
                  : std::nullopt;
        if (!built_in) {
            skip_call(work, call, of(TypeKind::error));
            return;
        }
        const BuiltinSignature& signature = members_.builtin_signature(receiver, *built_in);
        if (built_in->copy_element) {
            require_copy_element(receiver, work.expr, built_in->name);
        }
        begin_checked_call(work, call,
                           Callee{.form = CallForm::parameters,
                                  .params = signature.params,
                                  .modes = built_in->modes,
                                  .result = signature.result},
                           built_in->name);
        return;
    }
    std::optional<Callee> callee = callee_of(*method.target.symbol);
    if (!callee) {
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    if (callee->generic && callee->generic->get().owner) {
        callee->receiver = receiver;
    }
    if (kind_of(receiver) == TypeKind::generic_param) {
        mark_constrained(work, *method.target.symbol, receiver, *callee);
    }
    begin_checked_call(work, call, *callee,
                       names::symbol(context.resolution, *method.target.symbol).name);
}

// T.f(...), where the constraints of the type parameter T give f. The callee is the signature of an
// interface, whose implementation the instance of the use finds (S12).
void Walker::begin_constraint_static_call(const ExprWork& work, const Call& call, TypeRef parameter,
                                          Span name) {
    const Context& context = context_;
    const std::optional<FoundMember> found =
        constraint_member(parameter, spelling(context, name), true, name);
    const std::optional<names::SymbolId> symbol = found ? found->target.symbol : std::nullopt;
    std::optional<Callee> callee = symbol ? callee_of(*symbol) : std::nullopt;
    if (!found || !symbol || !callee) {
        // Reported where it is looked up.
        set_callee_type(call.callee, of(TypeKind::error));
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    name_callee(work, call, found->target);
    // The segment of the type parameter has that type, and no declaration to name.
    if (const std::span<SegmentInfo> segments =
            tables().paths.find(without_parentheses(call.callee).index);
        !segments.empty()) {
        segments.front().type = parameter;
    }
    mark_constrained(work, *symbol, parameter, *callee);
    begin_checked_call(work, call, *callee, spelling(context, name));
}

// The callee is made through a constraint: a signature with no generic parameter of its own is a
// use of its own, and one that has some records its use when it concludes.
void Walker::mark_constrained(const ExprWork& work, names::SymbolId method, TypeRef parameter,
                              Callee& callee) {
    callee.constrained = parameter;
    if (!callee.generic) {
        record_constraint_use(work.expr, method, parameter, ListRef{});
    }
}

// An alias before the method gives the type arguments of its struct; else the call infers them.
void Walker::begin_static_call(const ExprWork& work, const Call& call, const SegmentList& segments,
                               names::SymbolId method) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, method);
    const std::optional<names::SymbolId> before =
        segments.size() > 1 ? resolved(segment_at(segments, segments.size() - 2)) : std::nullopt;
    const std::optional<names::SymbolId> owner =
        before ? context.queries.unaliased(*before) : std::nullopt;
    if (!owner) {
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    if (!named.module) {
        begin_builtin_static_call(work, call, method, *owner, *before);
        return;
    }
    name_callee(
        work, call,
        Target{.kind = TargetKind::method, .symbol = method, .builtin_member = {}, .type = {}});
    if (std::holds_alternative<SigId>(named.site)) {
        // A signature of an interface, called by the name of the interface: it names no
        // implementation. A call through a type parameter that has the constraint does.
        report(kTypeMismatch, segments.back(),
               std::format("`{}` is a signature of an interface, which names no implementation",
                           named.name));
        set_callee_type(call.callee, of(TypeKind::error));
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    std::optional<Callee> callee = callee_of(method);
    if (!callee) {
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    if (callee->generic && callee->generic->get().owner &&
        names::symbol(context.resolution, *before).kind == SymbolKind::type_alias) {
        const TypeRef aliased = declared_type(context, *before).value_or(of(TypeKind::error));
        if (kind_of(aliased) != TypeKind::structure && kind_of(aliased) != TypeKind::enumeration) {
            // What the alias stands for is reported where it is declared.
            skip_call(work, call,
                      of(kind_of(aliased) == TypeKind::handed_off ? TypeKind::handed_off
                                                                  : TypeKind::error));
            return;
        }
        callee->receiver = aliased;
        callee->generic = generic_signatures_.of(method, true);
    }
    begin_checked_call(work, call, *callee, named.name);
}

// An alias before the member gives the element; else the use fixes it, as that of a generic one.
void Walker::begin_builtin_static_call(const ExprWork& work, const Call& call,
                                       names::SymbolId method, names::SymbolId owner,
                                       names::SymbolId before) {
    Context& context = context_;
    const names::Symbol& type = names::symbol(context.resolution, owner);
    const auto built_in =
        names::find_builtin_member(type.name, names::symbol(context.resolution, method).name);
    const auto shape = std::ranges::find(kBuiltinShapes, type.name, &BuiltinShape::name);
    if (!built_in || shape == kBuiltinShapes.end()) {
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    name_callee(work, call,
                Target{.kind = TargetKind::builtin_member,
                       .symbol = std::nullopt,
                       .builtin_member = built_in->name,
                       .type = {}});
    TypeRef receiver = of(shape->kind);
    std::optional<std::reference_wrapper<const GenericSignature>> generic;
    if (shape->arguments != 0) {
        if (names::symbol(context.resolution, before).kind == SymbolKind::type_alias) {
            receiver = declared_type(context, before).value_or(of(TypeKind::error));
            if (kind_of(receiver) != shape->kind) {
                // What the alias stands for is reported where it is declared.
                skip_call(work, call, of(TypeKind::error));
                return;
            }
        } else {
            generic = generic_signatures_.of(method);
            if (generic) {
                const ListRef element =
                    context.result.types.list(std::array{generic->get().own.front()});
                receiver = context.result.types.intern(TypeData{
                    .kind = shape->kind, .arguments = element, .length = {}, .symbol = {}});
            }
        }
    }
    const BuiltinSignature& signature = members_.builtin_signature(receiver, *built_in);
    begin_checked_call(work, call,
                       Callee{.form = CallForm::parameters,
                              .params = signature.params,
                              .modes = built_in->modes,
                              .result = signature.result,
                              .generic = generic},
                       built_in->name);
}

void Walker::begin_case_call(const ExprWork& work, const Call& call,
                             const std::expected<CaseUse, TypeRef>& use) {
    if (!use) {
        set_callee_type(call.callee, use.error());
        skip_call(work, call, use.error());
        note_unnamed(work.expr, use.error());
        return;
    }
    if (declares_no_payload(use->symbol)) {
        not_a_function(work, call);  // only .name() reaches here: the path form is checked first
        return;
    }
    const Context& context = context_;
    name_callee(work, call,
                Target{.kind = TargetKind::enum_case,
                       .symbol = use->symbol,
                       .builtin_member = {},
                       .type = {}});
    // Where the case infers the type arguments, the callee has the type once the call has it.
    set_callee_type(call.callee, use->generic ? of(TypeKind::error) : use->type);
    if (!use->generic) {
        record_instance(work.expr, use->type);
    }
    begin_checked_call(work, call,
                       Callee{.form = use->wraps ? CallForm::wraps : CallForm::parameters,
                              .params = use->payload,
                              .modes = {},
                              .result = use->type,
                              .generic = use->generic},
                       names::symbol(context.resolution, use->symbol).name);
}

void Walker::begin_expect_call(const ExprWork& work, const Call& call, names::SymbolId method) {
    const Context& context = context_;
    const auto built_in =
        names::find_builtin_member(kExpect, names::symbol(context.resolution, method).name);
    if (!built_in) {
        skip_call(work, call, of(TypeKind::error));
        return;
    }
    const bool equal = built_in->name == "equal";
    // At the first step nothing is recorded yet, so the call can be begun again.
    if (equal && syntax().list(call.args).size() == 2 &&
        awaits_sources(Work{work}, std::array{syntax().list(call.args).front().value(),
                                              syntax().list(call.args).back().value()})) {
        return;
    }
    name_callee(work, call,
                Target{.kind = TargetKind::builtin_member,
                       .symbol = std::nullopt,
                       .builtin_member = built_in->name,
                       .type = {}});
    const Callee callee{.form = equal ? CallForm::expect_equal : CallForm::expect_error,
                        .params = {},
                        .modes = {},
                        .result = of(TypeKind::void_type)};
    const auto arguments = syntax().list(call.args);
    if (arguments.size() != arity_of(callee)) {
        report(kTypeMismatch, span_of(work.expr),
               std::format("`{}` takes 2 arguments, not {}", built_in->name, arguments.size()));
        skip_call(work, call, of(TypeKind::error));
        set_type(work.expr, callee.result);
        return;
    }
    check_markers(work, call, {}, equal ? "expect.equal" : "expect.error");
    set_type(work.expr, callee.result);
    calls_.push_back(callee);
    resume(work);
    if (!equal) {
        push(arguments.front().value());
        return;
    }
    // As for an operator: the argument that has a type of its own is typed first.
    const bool right_first =
        !synthesizes(arguments.front().value()) && synthesizes(arguments.back().value());
    push(right_first ? arguments.back().value() : arguments.front().value(),
         shared_expected(arguments.front().value(), arguments.back().value(), std::nullopt));
}

void Walker::continue_expect(const ExprWork& work, const Call& call, CallForm form) {
    const auto arguments = syntax().list(call.args);
    if (form == CallForm::expect_equal) {
        const bool right_first =
            !synthesizes(arguments.front().value()) && synthesizes(arguments.back().value());
        const ExprId first = right_first ? arguments.back().value() : arguments.front().value();
        resume(work);
        push(right_first ? arguments.front().value() : arguments.back().value(), type_of(first));
        return;
    }
    const TypeRef actual = type_of(arguments.front().value());
    const TypeKind kind = kind_of(actual);
    TypeRef expected = actual;  // error or handed_off
    if (kind == TypeKind::result) {
        expected = type_table().argument(actual, 1);
    } else if (kind != TypeKind::error && kind != TypeKind::handed_off) {
        report(kTypeMismatch, span_of(arguments.front().value()),
               std::format("`expect.error` takes a result, not `{}`", spell(actual)));
        expected = of(TypeKind::error);
    }
    resume(work);
    push(arguments.back().value(), expected);
}

// expect.equal takes two integers or two bool values, of one type.
void Walker::finish_expect(const Call& call, CallForm form) {
    const auto arguments = syntax().list(call.args);
    const TypeRef first = type_of(arguments.front().value());
    const TypeRef second = type_of(arguments.back().value());
    if (form == CallForm::expect_error) {
        if (kind_of(first) == TypeKind::result) {
            require(second, type_table().argument(first, 1), span_of(arguments.back().value()),
                    kTypeMismatch);
        }
        return;
    }
    const auto either = [this, first, second](TypeKind kind) {
        return kind_of(first) == kind || kind_of(second) == kind;
    };
    if (either(TypeKind::error) || either(TypeKind::handed_off)) {
        return;
    }
    const bool takes = is_integer(kind_of(first)) || kind_of(first) == TypeKind::boolean;
    if (!takes || first != second) {
        report(kTypeMismatch, span_of(takes ? arguments.back().value() : arguments.front().value()),
               std::format("`expect.equal` takes two integers or two `bool` values, not `{}` and "
                           "`{}`",
                           spell(first), spell(second)));
    }
}

void Walker::name_callee(const ExprWork& work, const Call& call, const Target& target) {
    const ExprId named = without_parentheses(call.callee);
    tables().targets.set(work.expr.index, target);
    tables().targets.set(named.index, target);
    if (const auto* path = std::get_if<PathExpr>(&syntax().expr(named).data)) {
        // A path of a value is recorded already.
        const std::span<SegmentInfo> segments =
            tables().paths.claim(named.index, syntax().list(path->path.segments).size(),
                                 SegmentInfo{.target = std::nullopt, .type = of(TypeKind::error)});
        segments.back().target = target;
    }
}

void Walker::set_callee_type(ExprId callee, TypeRef type) {
    while (const auto* paren = std::get_if<Paren>(&syntax().expr(callee).data)) {
        set_type(callee, type);
        callee = paren->inner;
    }
    set_type(callee, type);
    if (const std::span<SegmentInfo> found = tables().paths.find(callee.index); !found.empty()) {
        found.back().type = type;
    }
}

// A wrong number of arguments is one mistake, so then no argument is checked against a parameter.
void Walker::begin_checked_call(const ExprWork& work, const Call& call, const Callee& callee,
                                std::string_view name) {
    const auto arguments = syntax().list(call.args);
    const bool counted = arguments.size() == arity_of(callee);
    if (!counted) {
        report(kTypeMismatch, span_of(work.expr),
               std::format("`{}` takes {} argument{}, not {}", name, arity_of(callee),
                           arity_of(callee) == 1 ? "" : "s", arguments.size()));
    }
    if (counted) {
        check_markers(work, call, callee.modes, name);
        // The one call that must show what it changes (ADR 0054, row 9).
        if (callee.generic && callee.generic->get().replaces &&
            arguments.front().marker() == ArgMarker::none) {
            report(kBadMarker, span_of(arguments.front().value()),
                   "write `edit` before the place that `replace` changes");
        }
    }
    if (counted && callee.generic) {
        begin_generic_call(work, arguments, callee, callee.generic->get());
        return;
    }
    Callee checked = callee;
    if (checked.generic) {  // the count is wrong, so nothing is inferred
        const GenericSignature& signature = checked.generic->get();
        if (signature.in_result) {
            checked.result = of(TypeKind::error);
        } else if (checked.receiver) {
            const Bindings of_receiver{.signature = signature,
                                       .state =
                                           engine_.receiver_state(signature, *checked.receiver)};
            checked.result = engine_.instantiated(of_receiver, checked.result);
        }
        checked.generic.reset();
    }
    set_type(work.expr, checked.result);
    calls_.push_back(checked);
    resume(work);
    for (std::size_t at = arguments.size(); at-- > 0;) {
        std::optional<TypeRef> expected;
        ViewSite site = ViewSite::none;
        if (!counted) {
            expected = of(TypeKind::error);
        } else if (callee.form == CallForm::parameters) {
            expected = callee.params[at];
            site = parameter_site(callee.modes, at);
        } else if (callee.form == CallForm::wraps && work.expected &&
                   context_.get().result.types.is_untyped(*work.expected)) {
            expected = work.expected;  // of a constant made of literals
        }
        push(arguments[at].value(), expected, site);
    }
}

void Walker::check_markers(const ExprWork& work, const Call& call,
                           std::span<const AccessMode> modes, std::string_view name) {
    const auto arguments = syntax().list(call.args);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        const ArgMarker marker = arguments[at].marker();
        const AccessMode asked = marker == ArgMarker::edit ? AccessMode::edit : AccessMode::take;
        if (marker == ArgMarker::none || (at < modes.size() && modes[at] == asked)) {
            continue;
        }
        const Context& context = context_;
        const Span written = span_of(arguments[at].value());
        report(kBadMarker, written,
               std::format("`{}` is not {} here: {}", spelling(context, written),
                           marker == ArgMarker::edit ? "lent for change" : "taken",
                           marker_refusal(work.expr, at, marker, modes, name)));
    }
}

std::string Walker::marker_refusal(ExprId call, std::size_t at, ArgMarker marker,
                                   std::span<const AccessMode> modes, std::string_view name) {
    if (at >= modes.size()) {
        return std::format("{} takes no `{}` argument",
                           name.empty() ? "a conversion" : std::format("`{}`", name),
                           marker == ArgMarker::edit ? "edit" : "take");
    }
    const Context& context = context_;
    const std::optional<Span> declared = parameter_name(call, at);
    std::string_view mode{"read"};
    if (modes[at] == AccessMode::take) {
        mode = "take";
    } else if (modes[at] == AccessMode::edit) {
        mode = "edit";
    }
    return std::format("parameter {} of `{}` is `{}`",
                       declared ? std::format("`{}`", spelling(context, *declared))
                                : std::format("{}", at + 1),
                       name, mode);
}

bool Walker::is_named_place(ExprId expr) {
    for (;;) {
        const ExprData& data = syntax().expr(expr).data;
        const auto* index = std::get_if<Index>(&data);
        if (const auto* paren = std::get_if<Paren>(&data)) {
            expr = paren->inner;
        } else if (const auto* member = std::get_if<Member>(&data)) {
            expr = member->base;
        } else if (index != nullptr && !index->subscript.is_range) {  // a range is a new view
            expr = index->base;
        } else {
            break;
        }
    }
    const ExprData& data = syntax().expr(expr).data;
    if (std::holds_alternative<SelfExpr>(data)) {
        return true;
    }
    const auto* path = std::get_if<PathExpr>(&data);
    if (path == nullptr) {
        return false;
    }
    const std::optional<names::SymbolId> root =
        resolved(syntax().list(path->path.segments).front());
    if (!root) {
        return false;
    }
    const Context& context = context_;
    const SymbolKind kind = names::symbol(context.resolution, *root).kind;
    return kind == SymbolKind::local || kind == SymbolKind::param || kind == SymbolKind::field ||
           kind == SymbolKind::self_value;
}

const std::set<names::SymbolId>& Walker::lent_bindings() {
    if (!lent_) {
        lent_.emplace();
    }
    const auto [at, added] = lent_->try_emplace(body_.module);
    if (!added) {
        return at->second;
    }
    const Context& context = context_;
    std::vector<PatternId> left;
    for (std::uint32_t index = 0; index < syntax().expr_count(); ++index) {
        const auto* match = std::get_if<Match>(&syntax().expr({.index = index}).data);
        // What a temporary holds goes to the arm, as what a match take is given does.
        if (match == nullptr || match->mode == AccessMode::take ||
            (match->mode != AccessMode::edit && !is_named_place(match->scrutinee))) {
            continue;
        }
        const auto add_payload = [this, &left](PatternId pattern) {
            if (const auto* named = std::get_if<CasePattern>(&syntax().pattern(pattern).data)) {
                left.append_range(syntax().list(named->payload));
            }
        };
        // A binding of the whole value is not lent it, but moves it (ADR 0056, row 11).
        for (const Arm arm : syntax().list(match->arms)) {
            add_payload(arm.pattern);
        }
        while (!left.empty()) {
            const PatternId pattern = left.back();
            left.pop_back();
            add_payload(pattern);
            if (const auto local =
                    context.queries.declared(body_.module, SymbolKind::local, pattern)) {
                at->second.insert(*local);
            }
        }
    }
    return at->second;
}

bool Walker::is_lent_name(ExprId named) {
    const ExprData& data = syntax().expr(named).data;
    if (std::holds_alternative<SelfExpr>(data)) {
        // Only a drop block has a self and no function, and it is lent to it.
        return !body_.function || is_borrowed_name(named);
    }
    const std::optional<names::SymbolId> root =
        resolved(syntax().list(std::get<PathExpr>(data).path.segments).front());
    if (!root) {
        return false;
    }
    const Context& context = context_;
    const names::Symbol& symbol = names::symbol(context.resolution, *root);
    if (std::holds_alternative<PatternId>(symbol.site)) {
        return lent_bindings().contains(*root);
    }
    return (symbol.kind == SymbolKind::field && !body_.function) || is_borrowed_name(named);
}

bool Walker::has_drop_block(TypeRef type) {
    const Context& context = context_;
    const TypeData& data = data_of(type);
    if (data.kind != TypeKind::structure || !data.symbol) {
        return false;
    }
    const names::Symbol& named = names::symbol(context.resolution, *data.symbol);
    const auto* id = std::get_if<StructId>(&named.site);
    if (!named.module || id == nullptr) {
        return false;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    return std::ranges::any_of(
        declaring.list(declaring.struct_decl(*id).members), [&declaring](MemberId member) {
            return std::holds_alternative<DropBlock>(declaring.member(member).data);
        });
}

bool Walker::is_never_movable(ExprId place) {
    std::size_t fields = 0;
    for (;;) {
        const ExprData& data = syntax().expr(place).data;
        if (const auto* paren = std::get_if<Paren>(&data)) {
            place = paren->inner;
        } else if (const auto* member = std::get_if<Member>(&data)) {
            place = member->base;
            ++fields;
        } else if (std::holds_alternative<Index>(data)) {
            return true;  // an element, or a field of one
        } else {
            break;
        }
    }
    const Context& context = context_;
    std::optional<TypeRef> owner = body_.self_type;  // of the value that the one field is in
    if (const auto* path = std::get_if<PathExpr>(&syntax().expr(place).data)) {
        const auto segments = syntax().list(path->path.segments);
        fields += segments.size() - 1;
        const std::optional<names::SymbolId> root = resolved(segments.front());
        if (root && names::symbol(context.resolution, *root).kind == SymbolKind::field) {
            ++fields;  // a bare field is a part of self
        } else if (root) {
            owner = declared_type(context, *root);
        }
    }
    return fields > 1 || is_lent_name(place) || (fields == 1 && owner && has_drop_block(*owner));
}

void Walker::check_take_markers(ExprId call, std::span<const AccessMode> modes,
                                std::span<const CallArg> arguments) {
    for (std::size_t at = 0; at < arguments.size() && at < modes.size(); ++at) {
        // check_markers has reported an `edit` on a `take` parameter.
        if (modes[at] == AccessMode::take && arguments[at].marker() != ArgMarker::edit) {
            check_take_marker(call, at, arguments[at]);
        }
    }
}

void Walker::check_take_marker(ExprId call, std::size_t at, CallArg argument) {
    const ExprId value = argument.value();
    const TypeRef type = type_of(value);
    if (kind_of(type) == TypeKind::handed_off || type_table().has_error(type) ||
        type_table().has_handed_off(type)) {
        return;
    }
    const bool marked = argument.marker() == ArgMarker::take;
    const bool named = is_named_place(value);
    if (marked == (named && !is_copy(type))) {
        return;
    }
    const Context& context = context_;
    const Span written = span_of(value);
    const std::string_view text = spelling(context, written);
    if (!marked) {
        // Where the ownership rules refuse the move, the word would not help.
        if (!is_never_movable(value)) {
            report_marker(written, missing_take(call, at, value));
        }
    } else if (named) {
        report_marker(written, std::format("remove `take`: `{}` is `{}`, which is copied, so "
                                           "`{}` stays usable",
                                           text, spell(type), text));
    } else if (is_constant(value)) {
        report_marker(written,
                      std::format("remove `take`: `{}` is a constant, which stays usable", text));
    } else {
        report_marker(written,
                      std::format("remove `take`: `{}` has no name to use afterwards", text));
    }
}

std::string Walker::missing_take(ExprId call, std::size_t at, ExprId value) {
    // `take (x)` would call a function named `take`.
    while (const auto* paren = std::get_if<Paren>(&syntax().expr(value).data)) {
        value = paren->inner;
    }
    const Context& context = context_;
    const std::string_view typed = spelling(context, span_of(value));
    const std::string suggestion =
        typed.starts_with('(')
            ? std::format("write `take` before `{}`, without its parentheses", typed)
            : std::format("write `take {}`", typed);
    const std::optional<Target>& target = tables().targets[call.index];
    std::string_view callee;
    if (target && target->symbol) {
        callee = names::symbol(context.resolution, *target->symbol).name;
    } else if (target) {
        callee = target->builtin_member;
    }
    const std::optional<Span> declared = parameter_name(call, at);
    return std::format(
        "{}: `{}` takes ownership of {}, so `{}` cannot be used after this call", suggestion,
        callee, declared ? std::format("`{}`", spelling(context, *declared)) : std::string{"it"},
        typed);
}

// Kept apart from the reports, whose number says whether a use goes on being checked: a marker
// quiets nothing. What is held for a handler stays with it.
void Walker::report_marker(Span at, std::string message) {
    Context& context = context_;
    std::vector<Report>& kept = context.muted != 0 ? context.held : context.markers;
    kept.push_back(Report{.module = body_.module,
                          .code = kBadMarker,
                          .at = at,
                          .message = std::move(message),
                          .related = {}});
}

bool Walker::is_constant(ExprId expr) {
    while (const auto* paren = std::get_if<Paren>(&syntax().expr(expr).data)) {
        expr = paren->inner;
    }
    const auto* path = std::get_if<PathExpr>(&syntax().expr(expr).data);
    if (path == nullptr) {
        return false;
    }
    const std::optional<names::SymbolId> named =
        resolved(syntax().list(path->path.segments).back());
    const Context& context = context_;
    return named && names::symbol(context.resolution, *named).kind == SymbolKind::constant;
}

std::optional<Span> Walker::parameter_name(ExprId call, std::size_t at) {
    const std::optional<Target>& target = tables().targets[call.index];
    if (!target || !target->symbol) {
        return std::nullopt;
    }
    const Context& context = context_;
    const names::Symbol& callee = names::symbol(context.resolution, *target->symbol);
    if (!callee.module) {
        return std::nullopt;
    }
    const SyntaxTree& declaring = tree(context, *callee.module);
    if (const auto* fn = std::get_if<FnId>(&callee.site)) {
        return declaring.list(declaring.fn(*fn).signature.params)[static_cast<std::ptrdiff_t>(at)]
            .name;
    }
    if (const auto* signature = std::get_if<SigId>(&callee.site)) {
        return declaring
            .list(declaring.sig(*signature).data.signature.params)[static_cast<std::ptrdiff_t>(at)]
            .name;
    }
    return std::nullopt;
}

void Walker::skip_call(const ExprWork& work, const Call& call, TypeRef type) {
    set_type(work.expr, type);
    for (const CallArg argument : syntax().list(call.args) | std::views::reverse) {
        push(argument.value(), type);
    }
}

void Walker::finish_call(const ExprWork& work, const Call& call) {
    const std::optional<Target>& target = tables().targets[work.expr.index];
    if (target && target->kind == TargetKind::conversion) {
        finish_conversion(work, call, target->type);
        return;
    }
    const Callee callee = calls_.back();
    if (callee.generic) {
        continue_generic_call(work, syntax().list(call.args));
        if (target && target->kind == TargetKind::enum_case) {
            set_callee_type(call.callee, type_of(work.expr));
        }
        return;
    }
    const bool is_expect =
        callee.form == CallForm::expect_equal || callee.form == CallForm::expect_error;
    if (is_expect && work.step == 1) {
        continue_expect(work, call, callee.form);
        return;
    }
    calls_.pop_back();
    const auto arguments = syntax().list(call.args);
    if (arguments.size() != arity_of(callee)) {
        return;
    }
    check_take_markers(work.expr, callee.modes, arguments);
    switch (callee.form) {
        case CallForm::parameters:
            if (check_thrown_case(work.expr, callee, arguments)) {
                break;
            }
            for (std::size_t at = 0; at < arguments.size(); ++at) {
                const ExprId argument = arguments[at].value();
                require_at(argument, callee.params[at], parameter_site(callee.modes, at),
                           span_of(argument), kTypeMismatch);
            }
            join_case_lengths(work.expr, arguments);
            break;
        case CallForm::print:
            // No constraint justifies printing a type parameter (NX0404).
            if (!printable(type_of(arguments.front().value()))) {
                report(kind_of(type_of(arguments.front().value())) == TypeKind::generic_param
                           ? kBadOperand
                           : kTypeMismatch,
                       span_of(arguments.front().value()),
                       std::format(
                           "`print` takes an integer, `bool`, `str` or payload-free enum, not `{}`",
                           spell(type_of(arguments.front().value()))));
            }
            break;
        case CallForm::wraps:
            finish_wraps(work, call);
            break;
        case CallForm::expect_equal:
        case CallForm::expect_error:
            finish_expect(call, callee.form);
            break;
    }
}

// Option.some, ok and err can take their type from what is expected, which may leave an open length
// (none is made since slice 6) where the value knows it.
void Walker::join_case_lengths(ExprId call, std::span<const CallArg> arguments) {
    const std::optional<Target>& target = tables().targets[call.index];
    const TypeRef type = type_of(call);
    const TypeKind kind = kind_of(type);
    // ok() of a void success has no value.
    if (arguments.empty() || !target || target->kind != TargetKind::enum_case || !target->symbol ||
        (kind != TypeKind::option && kind != TypeKind::result) ||
        !type_table().has_open_length(type)) {
        return;
    }
    const Context& context = context_;
    const bool is_error = names::symbol(context.resolution, *target->symbol).name == "err";
    const std::size_t at = is_error ? 1 : 0;
    TypeRef payload = type_table().argument(type, at);
    join_lengths(payload, type_of(arguments.front().value()));
    std::vector<TypeRef> types = type_table().arguments(type);
    types.at(at) = payload;
    TypeData joined = data_of(type);
    joined.arguments = type_table().list(types);
    if (std::optional<ExprInfo>& info = tables().expressions[call.index]) {
        info->type = type_table().intern(joined);
    }
}

// Option.some(x) with no T to take: T is the type of x.
void Walker::finish_wraps(const ExprWork& work, const Call& call) {
    TypeRef type = type_of(syntax().list(call.args).front().value());
    if (kind_of(type) != TypeKind::error && kind_of(type) != TypeKind::handed_off) {
        Context& context = context_;
        type = context.result.types.intern(
            TypeData{.kind = TypeKind::option,
                     .arguments = context.result.types.list(std::array{type}),
                     .length = {},
                     .symbol = {}});
    }
    set_type(work.expr, type);
    set_callee_type(call.callee, type);
}

// x is asked to have the type T, which a literal takes.
void Walker::begin_conversion(const ExprWork& work, const Call& call, TypeRef target) {
    name_callee(work, call,
                Target{.kind = TargetKind::conversion,
                       .symbol = std::nullopt,
                       .builtin_member = {},
                       .type = target});
    set_type(work.expr, target);

    const auto arguments = syntax().list(call.args);
    const bool counted = arguments.size() == 1;
    if (!counted) {
        report(kBadConversion, span_of(work.expr),
               std::format("a conversion takes 1 argument, not {}", arguments.size()));
    } else {
        check_markers(work, call, {}, {});
    }
    resume(work);
    for (const CallArg argument : arguments | std::views::reverse) {
        push(argument.value(), counted ? target : of(TypeKind::error));
    }
}

// T(x) is the identity, or widens x. No constraint converts a type parameter (NX0404).
void Walker::finish_conversion(const ExprWork& work, const Call& call, TypeRef target) {
    const auto arguments = syntax().list(call.args);
    if (arguments.size() != 1) {
        return;
    }
    const TypeRef source = type_of(arguments.front().value());
    const TypeKind kind = kind_of(source);
    if (kind == TypeKind::generic_param) {
        report(kBadOperand, span_of(work.expr),
               std::format("`{}` does not convert to `{}`", spell(source), spell(target)));
    } else if (source != target && kind != TypeKind::error && kind != TypeKind::handed_off &&
               !widens(kind, kind_of(target))) {
        report(kBadConversion, span_of(work.expr),
               std::format("`{}` does not convert to `{}`", spell(source), spell(target)));
    }
}

std::optional<TypeRef> Walker::conversion_target(names::SymbolId type) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, type);
    std::optional<TypeRef> target;
    if (named.kind == SymbolKind::type_alias) {
        target = declared_type(context, type);
    } else if (const auto found =
                   std::ranges::find(kBuiltinShapes, named.name, &BuiltinShape::name);
               found != kBuiltinShapes.end() && found->arguments == 0) {
        target = of(found->kind);
    }
    return target && is_scalar(kind_of(*target)) ? target : std::nullopt;
}

void Walker::not_a_function(const ExprWork& work, const Call& call) {
    report(kTypeMismatch, span_of(work.expr), "only a function can be called");
    // What the callee and the arguments are is checked anyway. A path callee is already typed.
    skip_call(work, call, of(TypeKind::error));
    const ExprId callee = without_parentheses(call.callee);
    if (!std::holds_alternative<PathExpr>(syntax().expr(callee).data)) {
        push(call.callee, of(TypeKind::error));
    }
}

std::optional<Callee> Walker::callee_of(names::SymbolId function) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, function);
    if (!named.module && named.name == kReplace) {
        const auto signature = generic_signatures_.of(function);
        const auto built_in =
            std::ranges::find(names::builtin_functions(), kReplace, &names::BuiltinFunction::name);
        if (!signature || built_in == names::builtin_functions().end()) {
            return std::nullopt;
        }
        replaced_.fill(signature->get().own.front());
        return Callee{.form = CallForm::parameters,
                      .params = replaced_,
                      .modes = built_in->modes,
                      .result = replaced_.front(),
                      .generic = signature};
    }
    if (!named.module) {
        // print, whose argument has a rule of its own, and assert.
        const bool is_print = named.name == kPrint;
        return Callee{.form = is_print ? CallForm::print : CallForm::parameters,
                      .params = is_print ? std::span<const TypeRef>{}
                                         : std::span<const TypeRef>{&boolean_, 1},
                      .modes = {},
                      .result = of(TypeKind::void_type)};
    }
    const FnTypes* known = nullptr;
    if (const auto types = fn_types(context, function)) {
        known = &types->get();
    } else if (const auto held = context.declared.interface_methods.find(function);
               held != context.declared.interface_methods.end()) {
        known = &held->second;  // a signature of an interface, called through a constraint
    }
    if (known == nullptr) {
        return std::nullopt;
    }
    const FnTypes& signature = *known;
    return Callee{.form = CallForm::parameters,
                  .params = signature.params,
                  .modes = signature.modes,
                  .result = signature.throws ? result_type(signature.result, *signature.throws)
                                             : signature.result,
                  .generic = generic_signatures_.of(function)};
}

// What print takes.
bool Walker::printable(TypeRef type) {
    const Context& context = context_;
    const TypeData& data = context.result.types.get(type);
    using enum TypeKind;
    constexpr std::array kPrintable{boolean, str, alloc_error, io_error, error, handed_off};
    if (is_integer(data.kind) || std::ranges::contains(kPrintable, data.kind)) {
        return true;
    }
    return data.kind == enumeration && data.symbol && copies_.payload_free(*data.symbol);
}

}  // namespace nex::analysis::detail
