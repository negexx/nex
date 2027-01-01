// The uses of generic declarations: calls of functions, methods and cases, and struct literals
// (slice 6 spec, Generic types). A type parameter is fixed by the arguments that have a type of
// their own, then by the expected result, then by the literals, and one that nothing fixes is
// NX0405. Constraints are not checked yet.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

// The order in which the arguments with no type of their own are typed.
enum class Rank : std::uint8_t { floats, wide_integers, integers, literal_context, context };

// A part of a node that is filled: compared too where the node was compared with what was not
// solved, or held it.
void add_part(std::vector<Filling>& parts, const Filling& node, bool holed, ExprId expr,
              TypeRef target, ViewSite site) {
    parts.push_back(Filling{.expr = expr,
                            .target = target,
                            .site = site,
                            .check = node.check || holed,
                            .quiet = node.quiet});
}

}  // namespace

TypeRef Walker::member_type(TypeRef receiver, names::SymbolId field) {
    const TypeRef declared = declared_type(context_, field).value_or(of(TypeKind::error));
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    const std::optional<Bindings> from = engine_.of_instance(receiver);
    return from ? engine_.instantiated(*from, declared) : of(TypeKind::error);
}

TypeRef Walker::parameter_type(const Bindings& from, TypeRef parameter) {
    return type_table().mentions_generic(parameter)
               ? engine_.substitute(from, parameter, from.unbound)
               : parameter;
}

// A parameter of the result that no argument mentions can only be fixed by the expected type.
void Walker::generic_shape(Shape& shape, const GenericSignature& signature, names::ModuleId module,
                           std::span<const CallArg> arguments) {
    if (arguments.size() != signature.generic.size() || !signature.in_result) {
        return;
    }
    if (signature.result_unfixed) {
        shape.base = Source::context;
    }
    shape.wraps = signature.wraps;
    for (const std::vector<std::uint32_t>& group : signature.groups) {
        for (const std::uint32_t position : group) {
            shape.parts.push_back(ExprRef{.module = module, .expr = arguments[position].value()});
        }
        shape.groups.push_back(shape.parts.size());
    }
}

// The arguments that do not depend on what the others fix are typed together: one whose parameter
// mentions no type parameter against it, and one that has a type of its own as it is. The others
// follow, floats first and the integers beyond i64 before the rest, so that literals take one type
// together as the operands of an operator do (R1), and what only the context types comes last.
void Walker::begin_generic_call(const ExprWork& work, std::span<const CallArg> arguments,
                                const Callee& callee, const GenericSignature& signature) {
    std::vector<ExprId> generic;
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at]) {
            generic.push_back(arguments[at].value());
        }
    }
    calls_.push_back(callee);
    const Context& context = context_;
    Inference inference{.bindings = {.signature = signature}};
    inference.reports = context.reports.size();
    inference.records = context.written.expressions.size();
    inference.constrained = callee.constrained;
    if (callee.receiver) {
        inference.receiver = data_of(*callee.receiver).arguments;
        inference.bindings.state = engine_.receiver_state(signature, *callee.receiver);
    } else {
        inference.bindings.state = engine_.empty_state(signature);
    }
    inference_.inferences.push_back(std::move(inference));
    resume(work);
    push_sources(generic);
}

void Walker::arrange_generic_call(const ExprWork& work, std::span<const CallArg> arguments,
                                  Inference& inference, const Callee& callee) {
    const GenericSignature& signature = inference.bindings.signature;
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at] && !synthesizes(arguments[at].value())) {
            inference.pending.push_back(at);
        }
    }
    std::ranges::stable_sort(inference.pending, {}, [this, arguments](std::uint32_t at) {
        const ExprRef argument{.module = body_.module, .expr = arguments[at].value()};
        const Source source = source_of(argument);
        if (source == Source::floats) {
            return Rank::floats;
        }
        if (source == Source::integers) {
            return sources_[argument.module.index][argument.expr.index].wide ? Rank::wide_integers
                                                                             : Rank::integers;
        }
        return sources_[argument.module.index][argument.expr.index].literals ? Rank::literal_context
                                                                             : Rank::context;
    });
    inference.arranged = true;

    resume(work);
    for (std::size_t at = arguments.size(); at-- > 0;) {
        if (!signature.generic[at]) {
            push(arguments[at].value(), parameter_type(inference.bindings, callee.params[at]),
                 parameter_site(callee.modes, at));
        } else if (synthesizes(arguments[at].value())) {
            push(arguments[at].value(), std::nullopt, view_parameter_site(callee, at));
        }
    }
}

// The site of an argument of a generic function, where its parameter is written as a view: a match
// that is such an argument forms the view in its arms even where nothing is expected of it.
ViewSite Walker::view_parameter_site(const Callee& callee, std::size_t at) const noexcept {
    const ViewSite site = parameter_site(callee.modes, at);
    return may_form(site, kind_of(callee.params[at])) ? site : ViewSite::none;
}

TypeRef Walker::given_by(ExprId argument) {
    const TypeRef typed = type_of(argument);
    return type_table().has_handed_off(typed) ? type_table().filled(typed, said_of(argument))
                                              : typed;
}

// What a value gives for a parameter type is found once for each state.
void Walker::continue_generic_call(const ExprWork& work, std::span<const CallArg> arguments) {
    Inference& inference = inference_.inferences.back();
    const Callee& callee = calls_.back();
    if (!inference.arranged) {
        arrange_generic_call(work, arguments, inference, callee);
        return;
    }
    if (!inference.solution) {
        solve(work, arguments, inference, callee);
    } else {
        const std::uint32_t last = inference.pending[inference.typed - 1];
        const TypeRef parameter = callee.params[last];
        const TypeRef value = given_by(arguments[last].value());
        const ViewSite site = parameter_site(callee.modes, last);
        if (!engine_.unify_argument(inference.bindings, parameter, value, site)) {
            inference.mismatched = true;
            report_argument(inference, parameter, arguments[last].value());
        }
    }
    if (inference.typed == inference.pending.size()) {
        finish_generic_call(work, arguments);
        return;
    }
    const std::uint32_t next = inference.pending[inference.typed++];
    const std::optional<TypeRef> expected =
        asked_of(inference, callee.params[next], arguments[next].value());
    resume(work);
    push(arguments[next].value(), expected, view_parameter_site(callee, next));
}

// void is not taken from the expected type: a call that stands where nothing is returned says
// nothing about its parameters.
void Walker::solve(const ExprWork& work, std::span<const CallArg> arguments, Inference& inference,
                   const Callee& callee) {
    const GenericSignature& signature = inference.bindings.signature;
    SolutionKey key{.callee = signature.symbol,
                    .variant = signature.variant,
                    .state = inference.bindings.state,
                    .expected = work.expected,
                    .arguments = {}};
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at] && synthesizes(arguments[at].value())) {
            key.arguments.emplace_back(at, given_by(arguments[at].value()));
        }
    }
    const auto [found, added] = inference_.solutions.try_emplace(std::move(key));
    Solution& solution = found->second;
    if (added) {
        for (const auto& [position, type] : found->first.arguments) {
            if (!engine_.unify(inference.bindings, callee.params[position], type, Side::argument,
                               parameter_site(callee.modes, position))) {
                solution.mismatched.push_back(position);
            }
        }
        if (work.expected && kind_of(*work.expected) != TypeKind::void_type &&
            signature.in_result) {
            // A result that does not fit is reported by the place that expects the type.
            solution.expected_refused =
                !engine_.unify(inference.bindings, callee.result, *work.expected, Side::result);
            // An error that a from case takes is converted at the ? (ADR 0044), so only the
            // success can be refused.
            if (solution.expected_refused && kind_of(callee.result) == TypeKind::result &&
                kind_of(*work.expected) == TypeKind::result &&
                from_case(type_table().argument(*work.expected, 1),
                          type_table().argument(callee.result, 1))) {
                solution.expected_refused =
                    !engine_.unify(inference.bindings, type_table().argument(callee.result, 0),
                                   type_table().argument(*work.expected, 0), Side::result);
            }
        }
        solution.state = inference.bindings.state;
    }
    inference.bindings.state = solution.state;
    inference.solution = solution;
    for (const std::uint32_t position : solution.mismatched) {
        report_argument(inference, callee.params[position], arguments[position].value());
    }
}

// A literal is asked for the type only when all of it is fixed, and else it has its own (R1). A
// context case that is the whole parameter needs a type to name its enum, so an unfixed one gets
// none. Inside a type that has other parts, what is unfixed is solved by the fill pass at the end
// of the use.
std::optional<TypeRef> Walker::asked_of(const Inference& inference, TypeRef parameter,
                                        ExprId argument) {
    const Asked asked = engine_.asked(inference.bindings, parameter);
    if (!asked.fixed) {
        const Source source = source_of(ExprRef{.module = body_.module, .expr = argument});
        if (source != Source::context || literals_give(argument) ||
            is_own(inference.bindings.signature, parameter)) {
            return std::nullopt;
        }
    }
    return asked.type;
}

void Walker::report_argument(const Inference& inference, TypeRef parameter, ExprId argument) {
    report_mismatch(kTypeMismatch, span_of(argument),
                    engine_.substitute(inference.bindings, parameter, Unbound::kept),
                    type_of(argument));
}

// A use inside another whose expected type is not solved waits for it. Else it is concluded, and
// what it has solved is taken to its arguments.
void Walker::finish_generic_call(const ExprWork& work, std::span<const CallArg> arguments) {
    Inference& inference = inference_.inferences.back();
    const bool inside = inference_.inferences.size() > 1;
    if (inside && may_be_solved(work.expected)) {
        const bool poisoned = std::ranges::any_of(arguments, [this](CallArg argument) {
            return kind_of(type_of(argument.value())) == TypeKind::error;
        });
        suspend(work, arguments, poisoned);
    } else {
        std::vector<Filling> parts;
        conclude(work, calls_.back(), inference, arguments, parts);
        if (inside) {
            inference_.concluded.insert(work.expr.index);
        } else {
            // It runs after what the fill types again.
            work_.emplace_back(FillWork{.expr = std::nullopt,
                                        .target = of(TypeKind::error),
                                        .reports = inference.reports,
                                        .records = inference.records,
                                        .held = {}});
        }
        fill(parts);
    }
    check_take_markers(work.expr, calls_.back().modes, arguments);
    calls_.pop_back();
    inference_.inferences.pop_back();
}

// Its type has what is not solved as handed_off, which the use around it solves.
void Walker::suspend(const ExprWork& work, std::span<const CallArg> arguments, bool poisoned) {
    Inference& inference = inference_.inferences.back();
    const Callee& callee = calls_.back();
    set_type(work.expr, generic_result(inference, callee.result, poisoned));
    inference_.suspended.insert_or_assign(
        work.expr.index, Suspended{.inference = std::move(inference),
                                   .callee = callee,
                                   .arguments = arguments,
                                   .expected = work.expected.value_or(of(TypeKind::handed_off))});
}

// A parameter that is written as a view has its elements matched already, so here the view that the
// argument forms is only recorded.
void Walker::conclude(const ExprWork& use, const Callee& callee, Inference& inference,
                      std::span<const CallArg> arguments, std::vector<Filling>& parts) {
    const Context& context = context_;
    const GenericSignature& signature = inference.bindings.signature;
    const auto is_error = [this](TypeRef type) { return kind_of(type) == TypeKind::error; };
    bool poisoned = use.expected && is_error(*use.expected);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        poisoned = poisoned || (signature.generic[at] && is_error(given_by(arguments[at].value())));
    }
    close_unfixed(use, arguments, inference);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        const ExprId argument = arguments[at].value();
        const ViewSite site = parameter_site(callee.modes, at);
        if (!signature.generic[at]) {
            require_at(argument, parameter_type(inference.bindings, callee.params[at]), site,
                       span_of(argument), kTypeMismatch);
        } else if (may_form(site, kind_of(callee.params[at]))) {
            const Unbound unbound =
                inference.bindings.unbound == Unbound::failed ? Unbound::failed : Unbound::kept;
            form_view(argument, engine_.substitute(inference.bindings, callee.params[at], unbound),
                      site);
        }
    }
    // An argument that is reported does not have them compared again.
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    if (!inference.mismatched && (!solution || solution->get().mismatched.empty())) {
        agree_arguments(callee, signature, arguments);
    }
    retype(use.expr, generic_result(inference, callee.result, poisoned));
    // A static of a built-in type has no body to instantiate.
    const std::optional<GenericUse> recorded =
        signature.built_in ? std::nullopt : record_use(use.expr, inference);
    // What is wrong is reported already where there is a report, so nothing more is compared.
    const bool quiet = context.reports.size() != inference.reports;
    if (signature.replaces && !quiet && !poisoned) {
        check_built_in_argument(
            context_, body_.module, span_of(use.expr),
            engine_.substitute(inference.bindings, callee.result, inference.bindings.unbound),
            "replace");
    }
    if (recorded && !quiet && !poisoned) {
        (void)check_use(context_.get(), body_.module, span_of(use.expr), *recorded,
                        owner_is_given(use, inference, *recorded), Placement::other);
    }
    add_parts(callee, inference, arguments, quiet, parts);
}

void Walker::add_parts(const Callee& callee, const Inference& inference,
                       std::span<const CallArg> arguments, bool quiet,
                       std::vector<Filling>& parts) {
    const bool waiting = !inference_.suspended.empty() || !inference_.unnamed.empty();
    for (std::size_t at = arguments.size(); at-- > 0;) {
        const std::optional<ExprInfo>& info = tables().expressions[arguments[at].value().index];
        const bool holed =
            info && (type_table().has_handed_off(info->type) ||
                     (info->converted && type_table().has_handed_off(*info->converted)));
        if (holed || waiting) {
            parts.push_back(Filling{.expr = arguments[at].value(),
                                    .target = parameter_type(inference.bindings, callee.params[at]),
                                    .site = parameter_site(callee.modes, at),
                                    .check = holed,
                                    .quiet = quiet});
        }
    }
}

// The type that is now expected of it may bind what nothing else did.
void Walker::resume_use(Suspended& use, const Filling& part, std::vector<Filling>& parts) {
    Inference& inference = use.inference;
    const GenericSignature& signature = inference.bindings.signature;
    const TypeKind kind = kind_of(part.target);
    std::optional<TypeRef> wanted = part.target;
    // Where it says nothing of the result that the use does not have, the use is solved as far as
    // it can be: solving it again with error would only fill its state. What is left open is then
    // its own to report, unless there is a report since the use began.
    if (const TypeRef result = type_of(part.expr);
        type_table().filled(result, part.target) == result && type_table().has_handed_off(result)) {
        const Context& context = context_;
        const bool anothers = context.reports.size() != inference.reports;
        wanted = anothers ? std::optional{use.expected} : std::nullopt;
    } else if (signature.in_result && kind != TypeKind::void_type &&
               !engine_.unify(inference.bindings, use.callee.result, part.target, Side::result)) {
        inference.incomplete = true;  // whoever expects the type reports that it is not one of it
    }
    conclude(ExprWork{.expr = part.expr, .step = 0, .expected = wanted, .site = part.site},
             use.callee, inference, use.arguments, parts);
    // The callee of a case has the type of the case.
    const std::optional<Target>& target = tables().targets[part.expr.index];
    if (const auto* call = std::get_if<Call>(&syntax().expr(part.expr).data);
        call != nullptr && target && target->kind == TargetKind::enum_case) {
        set_callee_type(call->callee, type_of(part.expr));
    } else if (const std::span<SegmentInfo> found = tables().paths.find(part.expr.index);
               !found.empty()) {
        found.back().type = type_of(part.expr);
    }
}

// Result<T, _> of a known T asks only for any error, which the use around has no part in.
bool Walker::may_be_solved(std::optional<TypeRef> expected) const {
    if (!expected || !type_table().has_handed_off(*expected)) {
        return false;
    }
    return kind_of(*expected) != TypeKind::result ||
           type_table().has_handed_off(type_table().argument(*expected, 0)) ||
           kind_of(type_table().argument(*expected, 1)) != TypeKind::handed_off;
}

void Walker::infer_case(const ExprWork& work, const CaseUse& use) {
    if (!use.generic) {
        return;  // not reached: a case is inferred only where its enum has parameters
    }
    const GenericSignature& signature = use.generic->get();
    calls_.push_back(Callee{.form = CallForm::parameters,
                            .params = use.payload,
                            .modes = {},
                            .result = use.type,
                            .generic = use.generic});
    inference_.inferences.push_back(
        Inference{.bindings = {.signature = signature, .state = engine_.empty_state(signature)},
                  .arranged = true});
    const Context& context = context_;
    inference_.inferences.back().reports = context.reports.size();
    inference_.inferences.back().records = context.written.expressions.size();
    solve(work, {}, inference_.inferences.back(), calls_.back());
    finish_generic_call(work, {});
}

// What nothing fixes is deferred where the type that is expected of the use, or an argument with a
// type of its own, is deferred: the end of the use reports what is still open then. A test and a
// catch expect a Result of any error, which fixes nothing and defers nothing.
void Walker::close_unfixed(const ExprWork& work, std::span<const CallArg> arguments,
                           Inference& inference) {
    const GenericSignature& signature = inference.bindings.signature;
    bool deferred = may_be_solved(work.expected);
    for (std::size_t at = 0; at < arguments.size() && !deferred; ++at) {
        deferred = signature.generic[at] && synthesizes(arguments[at].value()) &&
                   type_table().has_handed_off(given_by(arguments[at].value()));
    }

    // What a receiver gives is not for the use to fix.
    const bool owner_given = inference.receiver.has_value();
    const std::optional<std::size_t> unfixed =
        engine_.first_unfixed(inference.bindings, owner_given, deferred);
    if (!unfixed) {
        return;
    }
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    const bool refused =
        inference.mismatched || inference.incomplete ||
        (solution && (!solution->get().mismatched.empty() || solution->get().expected_refused));
    if (!refused) {
        report_unfixed(work, signature, *unfixed);
    }
    engine_.close_unfixed(inference.bindings, owner_given, deferred);
}

void Walker::report_unfixed(const ExprWork& work, const GenericSignature& signature,
                            std::size_t position) {
    const ListRef list =
        position < signature.owner_count ? signature.declared_owner : signature.declared;
    const TypeRef parameter = type_table().element(
        list, position < signature.owner_count ? position : position - signature.owner_count);
    Context& context = context_;
    const auto [message, added] = context.unfixed.try_emplace(parameter);
    if (added) {
        message->second = std::format("nothing fixes `{}`", spell(parameter));
    }
    report_shared(context, body_.module, kCannotInfer, span_of(work.expr), message->second);
}

// What nothing has bound is handed off. The type arguments of the owner are those of the receiver
// where there is one.
std::optional<GenericUse> Walker::record_use(ExprId at, const Inference& inference) {
    const GenericSignature& signature = inference.bindings.signature;
    ListRef type_arguments;
    if (inference.constrained) {
        // Through a constraint, the one receiver type: the instance step finds the method (S12).
        type_arguments = type_table().list(std::array{*inference.constrained});
    } else if (inference.receiver) {
        type_arguments = *inference.receiver;
    } else {
        type_arguments = engine_.owner_arguments(inference.bindings);
    }
    const GenericUse use{.declaration = signature.of_type && signature.owner
                                            ? signature.owner->get().symbol
                                            : signature.symbol,
                         .type_arguments = type_arguments,
                         .arguments = engine_.substitute(inference.bindings, signature.declared,
                                                         inference.bindings.unbound)};
    const auto [slot, added] = tables().generic_uses.try_emplace(at.index, use);
    if (added) {
        return use;
    }
    // A use that is typed again and has what it had is the one that was checked.
    const GenericUse before = slot->second;
    slot->second = use;
    const bool same = before.declaration == use.declaration &&
                      before.type_arguments == use.type_arguments &&
                      before.arguments == use.arguments;
    return same ? std::nullopt : std::optional{use};
}

// The owner of a method comes from the receiver, or from an expected type that is written or given
// by another use, where its arguments are the ones that the expected type has.
bool Walker::owner_is_given(const ExprWork& use, const Inference& inference,
                            const GenericUse& recorded) const {
    if (inference.receiver) {
        return true;
    }
    if (!use.expected || recorded.type_arguments == ListRef{}) {
        return false;
    }
    const TypeData& expected = data_of(*use.expected);
    return (expected.kind == TypeKind::structure || expected.kind == TypeKind::enumeration) &&
           expected.arguments == recorded.type_arguments;
}

// The arguments of parameters that are declared with one type are of one type, unless views of
// them are formed. What a type parameter is bound to holds handed_off only where one of them does.
void Walker::agree_arguments(const Callee& callee, const GenericSignature& signature,
                             std::span<const CallArg> arguments) {
    const auto partly = [this, &signature, &arguments](std::size_t at) {
        return signature.generic[at] && type_table().has_handed_off(type_of(arguments[at].value()));
    };
    if (std::ranges::none_of(std::views::iota(std::size_t{0}, arguments.size()), partly)) {
        return;
    }
    std::map<TypeRef, Agreement> agreed;  // by the type of the parameter
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        const TypeRef parameter = callee.params[at];
        const ViewSite site = parameter_site(callee.modes, at);
        if (!signature.generic[at] || may_form(site, kind_of(parameter))) {
            continue;
        }
        const auto [entry, added] =
            agreed.try_emplace(parameter, Agreement{.type = of(TypeKind::handed_off)});
        agree(entry->second, arguments[at].value(), said_of(arguments[at].value()), false);
    }
}

// error where an argument does not fit, or has no type, and the result depends on it: then the
// mistake is reported already. A parameter that nothing fixed makes its own part error, and the
// rest of the type is what the others fix.
TypeRef Walker::generic_result(Inference& inference, TypeRef declared, bool poisoned) {
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    const GenericSignature& signature = inference.bindings.signature;
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    const bool refused = inference.mismatched || (solution && !solution->get().mismatched.empty());
    if (signature.in_result && refused) {
        return of(TypeKind::error);
    }
    return poisoned ? engine_.instantiated(inference.bindings, declared)
                    : engine_.substitute(inference.bindings, declared, inference.bindings.unbound);
}

void Walker::fill(std::vector<Filling>& parts) {
    while (!parts.empty()) {
        const Filling part = parts.back();
        parts.pop_back();
        if (inference_.unnamed.erase(part.expr.index) != 0) {
            type_again(part);
        } else if (const auto use = inference_.suspended.extract(part.expr.index)) {
            resume_use(use.mapped(), part, parts);
            check_filled(part);
        } else if (inference_.concluded.contains(part.expr.index)) {
            check_filled(part);
        } else {
            fill_node(part, parts);
        }
    }
}

void Walker::fill_node(const Filling& part, std::vector<Filling>& parts) {
    const std::optional<ExprInfo>& info = tables().expressions[part.expr.index];
    if (!info) {
        return;  // such as the callee of a call
    }
    const TypeRef typed = info->type;
    if (const auto* array = std::get_if<ArrayLiteral>(&syntax().expr(part.expr).data);
        array != nullptr && kind_of(typed) == TypeKind::handed_off) {
        fill_untyped_array(part, *array, parts);
        return;
    }
    const bool holed = type_table().has_handed_off(typed);
    const TypeKind wanted = kind_of(part.target);
    const bool view = wanted == TypeKind::view || wanted == TypeKind::view_mut;
    TypeRef type = typed;
    // A number that is filled is checked against its type after it has it.
    const bool number = holed && fill_number(part);
    if (number) {
        type = type_of(part.expr);
    } else if (holed) {
        // A view that the value forms has the elements of the array.
        const TypeRef target = view && kind_of(typed) == TypeKind::array
                                   ? any_length(type_table().argument(part.target, 0))
                                   : part.target;
        type = type_table().solved(typed, target);
        retype(part.expr, type);
    }
    if (std::optional<ExprInfo>& kept = tables().expressions[part.expr.index];
        view && kept && kept->converted && type_table().has_handed_off(*kept->converted)) {
        kept->converted = type_table().solved(*kept->converted, part.target);
    }
    check_filled(part);
    if (!number) {
        fill_parts(part, type, holed, parts);
    }
}

// Only a wanted array says what the parts are. rejoin_array runs after the cases among them have
// been typed again, which are pushed on top of it.
void Walker::fill_untyped_array(const Filling& part, const ArrayLiteral& literal,
                                std::vector<Filling>& parts) {
    const TypeRef element = expected_element(part.target).value_or(of(TypeKind::handed_off));
    const TypeRef spread = is_unknown(kind_of(element)) ? element : any_length(element);
    const Context& context = context_;
    work_.emplace_back(FillWork{.expr = part.expr,
                                .target = part.target,
                                .site = part.site,
                                .reports = part.quiet ? 0 : context.reports.size(),
                                .rejoin = true,
                                .held = {}});
    for (const ArrayElement each : syntax().list(literal.elements)) {
        parts.push_back(Filling{.expr = each.value,
                                .target = each.spread ? spread : element,
                                .check = true,
                                .quiet = part.quiet});
    }
}

// Typed as where nothing is asked, from the first element: a spread of what is no array is then
// reported as it is anywhere. Where the parts are reported already, nothing more is said.
void Walker::rejoin_array(const Filling& part) {
    if (part.quiet) {
        retype(part.expr, of(TypeKind::error));
        return;
    }
    const std::span<const ArrayElement> elements =
        syntax().list(std::get<ArrayLiteral>(syntax().expr(part.expr).data).elements);
    const ArrayElement first = elements.front();  // a literal with a spread has one
    TypeRef element = type_of(first.value);
    if (first.spread && kind_of(element) == TypeKind::array) {
        element = type_table().argument(element, 0);
    } else if (first.spread && !is_unknown(kind_of(element))) {
        element = of(TypeKind::error);  // no array, which array_of reports
    }
    retype(part.expr, array_of(part.expr, elements, element));
    if (may_form(part.site, kind_of(part.target))) {
        form_view(part.expr, part.target, part.site);
    }
    check_filled(part);
}

// A literal, negated or not, that was typed with no type to take.
bool Walker::fill_number(const Filling& part) {
    const TypeKind wanted = kind_of(part.target);
    if (wanted == TypeKind::handed_off) {
        return false;
    }
    const ExprData& data = syntax().expr(part.expr).data;
    std::vector<ExprId> chain{part.expr};
    const bool negated =
        std::holds_alternative<Unary>(data) && std::get<Unary>(data).op == UnaryOp::negate;
    if (negated) {
        chain.push_back(std::get<Unary>(data).operand);
        while (const auto* paren = std::get_if<Paren>(&syntax().expr(chain.back()).data)) {
            chain.push_back(paren->inner);
        }
    }
    const auto* literal = std::get_if<Literal>(&syntax().expr(chain.back()).data);
    if (literal == nullptr ||
        (literal->kind != LiteralKind::integer && literal->kind != LiteralKind::floating)) {
        return false;
    }
    const TypeRef type = number_type(span_of(part.expr), chain.back(), negated, part.target);
    for (const ExprId each : chain) {
        retype(each, type);
    }
    return true;
}

// Only what was compared with a type that is not solved: a view has its elements compared.
void Walker::check_filled(const Filling& part) {
    if (!part.check || part.quiet) {
        return;
    }
    const std::optional<ExprInfo>& info = tables().expressions[part.expr.index];
    if (!info) {
        return;
    }
    TypeRef actual = info->converted.value_or(info->type);
    TypeRef expected = part.target;
    const TypeData& wanted = data_of(expected);
    // Of a view, and of an array of any length such as a base is asked for, only the elements
    // are compared.
    const bool elements = wanted.kind == TypeKind::view || wanted.kind == TypeKind::view_mut ||
                          (wanted.kind == TypeKind::array && !wanted.length && !wanted.open_length);
    if (elements && kind_of(actual) == TypeKind::array) {
        actual = type_table().argument(actual, 0);
        expected = type_table().argument(expected, 0);
    }
    require(actual, expected, span_of(part.expr), kTypeMismatch);
}

// An array is of any length, and what holds no elements stays as it is.
TypeRef Walker::of_elements(TypeRef holder, TypeRef element) {
    const TypeKind kind = kind_of(holder);
    if (kind == TypeKind::array) {
        return any_length(element);
    }
    if (kind != TypeKind::view && kind != TypeKind::view_mut && kind != TypeKind::vec) {
        return holder;
    }
    TypeData data = data_of(holder);
    Context& context = context_;
    data.arguments = context.result.types.list(std::array{element});
    return context.result.types.intern(data);
}

void Walker::retype(ExprId expr, TypeRef type) {
    std::optional<ExprInfo>& info = tables().expressions[expr.index];
    if (!info) {
        set_type(expr, type);
        return;
    }
    info->type = type;
    said_.erase({body_.module.index, expr.index});
}

// The result type of an operand of `?` or `catch` that gives this success value.
TypeRef Walker::with_success(TypeRef success, ExprId operand) {
    const TypeRef of_operand = type_of(operand);
    if (kind_of(of_operand) != TypeKind::result) {
        return of_operand;  // it gives no value to fill
    }
    Context& context = context_;
    return context.result.types.intern(TypeData{.kind = TypeKind::result,
                                                .arguments = context.result.types.list(std::array{
                                                    success, type_table().argument(of_operand, 1)}),
                                                .length = {},
                                                .symbol = {}});
}

// Each part is compared too where the node was compared with what was not solved, or held it.
void Walker::fill_parts(const Filling& part, TypeRef type, bool holed,
                        std::vector<Filling>& parts) {
    const ExprData& data = syntax().expr(part.expr).data;
    if (const auto* paren = std::get_if<Paren>(&data)) {
        add_part(parts, part, holed, paren->inner, type, part.site);
    } else if (const auto* array = std::get_if<ArrayLiteral>(&data)) {
        fill_elements(part, *array, type, holed, parts);
    } else if (const auto* match = std::get_if<Match>(&data)) {
        for (const Arm arm : syntax().list(match->arms)) {
            if (!leaves(arm.body)) {
                add_part(parts, part, holed, arm.body, type, part.site);
            }
        }
    } else if (const auto* index = std::get_if<Index>(&data)) {
        fill_indexed(part, *index, type, holed, parts);
    } else if (const auto* propagated = std::get_if<Propagate>(&data)) {
        add_part(parts, part, holed, propagated->operand, with_success(type, propagated->operand),
                 ViewSite::none);
    } else if (const auto* caught = std::get_if<CatchExpr>(&data)) {
        fill_catch(part, *caught, type, holed, parts);
    } else if (const auto* call = std::get_if<Call>(&data)) {
        fill_case(part, *call, type, holed, parts);
    } else if (const auto* literal = std::get_if<StructLiteral>(&data)) {
        fill_fields(part, *literal, type, holed, parts);
    } else if (std::holds_alternative<ContextCase>(data) ||
               std::holds_alternative<PathExpr>(data)) {
        record_instance(part.expr, type);
        if (const std::span<SegmentInfo> found = tables().paths.find(part.expr.index);
            holed && !found.empty()) {
            found.back().type = type;
        }
    } else if (holed) {
        fill_operator(part, parts);
    }
}

void Walker::fill_elements(const Filling& part, const ArrayLiteral& literal, TypeRef type,
                           bool holed, std::vector<Filling>& parts) {
    const TypeRef element =
        kind_of(type) == TypeKind::array ? type_table().argument(type, 0) : of(TypeKind::error);
    for (const ArrayElement each : syntax().list(literal.elements)) {
        // A spread whose elements were not solved when the literal was typed, nor those of
        // the literal. The part is not filled yet, so it still has that type.
        if (holed && each.spread && !part.quiet && !type_table().has_handed_off(element) &&
            kind_of(type_of(each.value)) == TypeKind::array &&
            type_table().has_handed_off(type_table().argument(type_of(each.value), 0))) {
            require_copy_spread(each.value, element);
        }
        add_part(parts, part, holed, each.value, each.spread ? any_length(element) : element,
                 ViewSite::none);
    }
}

// The operand of a catch is a result whose success has the type, and so is its fallback.
void Walker::fill_catch(const Filling& part, const CatchExpr& caught, TypeRef type, bool holed,
                        std::vector<Filling>& parts) {
    add_part(parts, part, holed, caught.lhs, with_success(type, caught.lhs), ViewSite::none);
    // A handler that is typed again at the end of the use is filled then.
    if (!std::holds_alternative<BlockExpr>(syntax().expr(caught.handler).data) &&
        !inference_.catches.contains(part.expr.index)) {
        add_part(parts, part, holed, caught.handler, type, part.site);
    }
}

// A range has the elements of its base, and an index gives one of them.
void Walker::fill_indexed(const Filling& part, const Index& index, TypeRef type, bool holed,
                          std::vector<Filling>& parts) {
    const TypeKind kind = kind_of(type);
    const TypeRef base = type_of(index.base);
    const bool ranged = kind == TypeKind::array || kind == TypeKind::view ||
                        kind == TypeKind::view_mut || kind == TypeKind::vec;
    if (!index.subscript.is_range) {
        add_part(parts, part, holed, index.base, of_elements(base, type), ViewSite::none);
        return;
    }
    add_part(parts, part, holed, index.base,
             ranged ? of_elements(base, type_table().argument(type, 0)) : base, ViewSite::none);
}

// The fields that the literal gives take the types that the struct gives them.
void Walker::fill_fields(const Filling& part, const StructLiteral& literal, TypeRef type,
                         bool holed, std::vector<Filling>& parts) {
    const std::optional<names::SymbolId> structure = literal_struct(literal);
    if (!structure) {
        return;
    }
    const FieldInitList fields = syntax().list(literal.fields);
    const std::vector<std::optional<names::SymbolId>> initialized =
        initialized_fields(*structure, fields);
    const bool known = kind_of(type) == TypeKind::structure;
    for (std::size_t at = 0; at < fields.size(); ++at) {
        if (const std::optional<names::SymbolId> field = initialized[at]) {
            add_part(parts, part, holed, fields[static_cast<std::ptrdiff_t>(at)].value,
                     known ? member_type(type, *field) : of(TypeKind::error), ViewSite::value);
        }
    }
    record_instance(part.expr, type);
}

// Of a call, only a case is what gives its value: the payload of it takes the types that the type
// of the case gives it.
void Walker::fill_case(const Filling& part, const Call& node, TypeRef type, bool holed,
                       std::vector<Filling>& parts) {
    const std::optional<Target>& target = tables().targets[part.expr.index];
    if (!target || target->kind != TargetKind::enum_case || !target->symbol) {
        return;
    }
    const names::SymbolId symbol = *target->symbol;
    const auto arguments = syntax().list(node.args);
    const TypeKind kind = kind_of(type);
    if (holed) {
        set_callee_type(node.callee, type);
    }
    record_instance(part.expr, type);
    const std::span<const TypeRef> payload = has_cases(kind)
                                                 ? case_of(type, symbol, arguments.size()).payload
                                                 : std::span<const TypeRef>{};
    // A case that is still not known says nothing of its values, which is not an error of theirs.
    const TypeRef without =
        of(kind == TypeKind::handed_off ? TypeKind::handed_off : TypeKind::error);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        parts.push_back(Filling{.expr = arguments[at].value(),
                                .target = at < payload.size() ? payload[at] : without,
                                .site = ViewSite::value,
                                .check = part.check || holed,
                                .quiet = part.quiet});
    }
}

// What the case was typed as is taken back. Its values keep their types: they are compared again,
// and what is not solved in them is filled after.
void Walker::type_again(const Filling& part) {
    const Context& context = context_;
    ExprId at = part.expr;
    const auto take_back = [this](ExprId expr) {
        tables().expressions[expr.index].reset();
        tables().targets.reset(expr.index);
        tables().paths.erase(expr.index);
    };
    take_back(at);
    if (const auto* call = std::get_if<Call>(&syntax().expr(at).data)) {
        for (at = call->callee;; at = std::get<Paren>(syntax().expr(at).data).inner) {
            take_back(at);
            if (!std::holds_alternative<Paren>(syntax().expr(at).data)) {
                break;
            }
        }
    }
    work_.emplace_back(FillWork{.expr = part.expr,
                                .target = part.target,
                                .site = part.site,
                                .reports = context.reports.size(),
                                .held = {}});
    // Where nothing is known, the case is one that nothing names. That is not said again where the
    // use has a report.
    std::optional<TypeRef> expected = part.target;
    if (kind_of(part.target) == TypeKind::handed_off) {
        expected = part.quiet ? std::optional{of(TypeKind::error)} : std::nullopt;
    }
    work_.emplace_back(
        ExprWork{.expr = part.expr, .step = 0, .expected = expected, .site = part.site});
}

// With no expression: a use or a case that no fill has reached is one whose type stays unsolved.
void Walker::step(const FillWork& work) {
    const Context& context = context_;
    std::vector<Filling> parts;
    if (work.expr) {
        const Filling part{.expr = *work.expr,
                           .target = work.target,
                           .site = work.site,
                           .check = true,
                           .quiet = context.reports.size() != work.reports};
        if (work.rejoin) {
            rejoin_array(part);
            return;
        }
        const std::optional<Target>& target = tables().targets[part.expr.index];
        const auto* call = std::get_if<Call>(&syntax().expr(part.expr).data);
        if (call != nullptr && !target) {
            // It names no case of the type: its values have none to take.
            for (const CallArg argument : syntax().list(call->args)) {
                parts.push_back(Filling{.expr = argument.value(), .target = of(TypeKind::error)});
            }
        } else {
            fill_node(part, parts);
        }
        fill(parts);
        return;
    }
    if (!work.held.empty()) {
        FillWork rest = work;
        rest.held.clear();
        work_.emplace_back(rest);
        keep_held(work);
        return;
    }
    if (!inference_.catches.empty() && retype_catches(work)) {
        return;
    }
    if (inference_.suspended.empty() && inference_.unnamed.empty()) {
        inference_.concluded.clear();
        // What holds handed_off with no report is what nothing fixes and no use has said so of.
        if (context.reports.size() == work.reports) {
            const std::optional<ExprId> open = first_open(work.records);
            if (!open) {
                return;
            }
            report(kCannotInfer, span_of(*open), "nothing here gives this a type");
        }
        close_records(work.records);
        return;
    }
    work_.emplace_back(work);
    const std::uint32_t index = inference_.suspended.empty() ? *inference_.unnamed.begin()
                                                             : inference_.suspended.begin()->first;
    parts.push_back(Filling{.expr = ExprId{.index = index}, .target = of(TypeKind::handed_off)});
    fill(parts);
}

// The first expression recorded since then that holds handed_off, or whose use or path does.
std::optional<ExprId> Walker::first_open(std::size_t since) {
    const Context& context = context_;
    const TypeTable& types = context.result.types;
    const std::span all{context.written.expressions};
    for (const auto& [module, expr] : all.subspan(std::min(since, all.size()))) {
        const ModuleTypes& records = context.result.modules[module.index];
        bool open = false;
        if (const std::optional<ExprInfo>& info = records.expressions[expr.index]) {
            open = types.has_handed_off(info->type) ||
                   (info->converted && types.has_handed_off(*info->converted));
        }
        if (const auto use = records.generic_uses.find(expr.index);
            !open && use != records.generic_uses.end()) {
            open = types.has_handed_off(use->second.type_arguments) ||
                   types.has_handed_off(use->second.arguments);
        }
        if (open) {
            return expr;
        }
    }
    return std::nullopt;
}

// Only a program that is reported has any, so no table of a program that is accepted changes.
void Walker::close_records(std::size_t since) {
    Context& context = context_;
    TypeTable& types = context.result.types;
    const auto close = [&types](TypeRef& type) {
        if (types.has_handed_off(type)) {
            type = types.closed(type);
        }
    };
    // A list is closed as the arguments of a type that holds it.
    const auto close_list = [this, &types](ListRef& list) {
        if (types.has_handed_off(list)) {
            const TypeRef holder = types.intern(
                TypeData{.kind = TypeKind::option, .arguments = list, .length = {}, .symbol = {}});
            list = data_of(types.closed(holder)).arguments;
        }
    };
    const std::span all{context.written.expressions};
    for (const auto& [module, expr] : all.subspan(std::min(since, all.size()))) {
        ModuleTypes& records = context.result.modules[module.index];
        if (std::optional<ExprInfo>& info = records.expressions[expr.index]) {
            close(info->type);
            if (info->converted) {
                TypeRef converted = *info->converted;
                close(converted);
                info->converted = converted;
            }
        }
        for (SegmentInfo& segment : records.paths.find(expr.index)) {
            close(segment.type);
        }
        if (const auto use = records.generic_uses.find(expr.index);
            use != records.generic_uses.end()) {
            close_list(use->second.type_arguments);
            close_list(use->second.arguments);
        }
    }
}

}  // namespace nex::analysis::detail
