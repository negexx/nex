// The calls of generic functions and methods (slice 5 spec, Handoffs to slice 6). A type parameter
// is fixed by the arguments that have a type of their own, then by the expected result, then by the
// literals, and one that nothing fixes is handed off. Constraints are checked by slice 6.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

// The order in which the arguments with no type of their own are typed.
enum class Rank : std::uint8_t { floats, wide_integers, integers, context };

// Whether the parameter is one that the function declares.
[[nodiscard]] bool is_own(const GenericSignature& signature, TypeRef type) {
    return std::ranges::binary_search(signature.own, type);
}

// What the parameter is bound to: by the pending arguments, else by the solution.
[[nodiscard]] std::optional<Bound> bound_to(const Inference& inference, TypeRef parameter) {
    if (const auto found = inference.added.find(parameter); found != inference.added.end()) {
        return found->second;
    }
    if (inference.solution) {
        const Bindings& solved = inference.solution->get().bindings;
        if (const auto found = solved.find(parameter); found != solved.end()) {
            return found->second;
        }
    }
    return std::nullopt;
}

}  // namespace

const std::vector<TypeRef>& Walker::mentioned(TypeRef type) {
    const auto [at, added] = mentioned_.try_emplace(type);
    if (!added) {
        return at->second;
    }
    std::vector<TypeRef> stack{type};
    std::set<TypeRef> seen;  // a type shares its parts
    while (!stack.empty()) {
        const TypeRef part = stack.back();
        stack.pop_back();
        if (!mentions_generic(part) || !seen.insert(part).second) {
            continue;
        }
        const TypeData& data = data_of(part);
        if (data.kind == TypeKind::generic_param) {
            at->second.push_back(part);
        }
        stack.insert(stack.end(), data.arguments.begin(), data.arguments.end());
    }
    std::ranges::sort(at->second);
    return at->second;
}

std::optional<std::reference_wrapper<const GenericSignature>>
Walker::generic_signature(names::SymbolId function) {
    const auto [at, added] = generics_.try_emplace(function);
    const auto found = [&at]() -> std::optional<std::reference_wrapper<const GenericSignature>> {
        if (!at->second) {
            return std::nullopt;
        }
        return *at->second;
    };
    Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, function);
    if (!added || !named.module ||
        (named.kind != SymbolKind::function && named.kind != SymbolKind::method)) {
        return found();
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    std::optional<FnId> fn;
    if (const auto* id = std::get_if<FnId>(&named.site)) {
        fn = *id;
    } else if (const auto* member = std::get_if<MemberId>(&named.site)) {
        if (const auto* method = std::get_if<MethodDecl>(&declaring.member(*member).data)) {
            fn = method->fn;
        }
    }
    const auto types = fn_types(context, function);
    if (!fn || !types) {
        return found();
    }
    const std::size_t count = declaring.list(declaring.fn(*fn).signature.generics).size();
    if (count == 0) {
        return found();
    }

    GenericSignature& signature = at->second.emplace();
    signature.symbol = function;
    for (std::uint32_t index = 0; index < count; ++index) {
        signature.own.push_back(context.result.types.intern(
            TypeData{.kind = TypeKind::generic_param,
                     .arguments = {},
                     .length = {},
                     .symbol = context.queries.declared(*named.module, SymbolKind::generic_param,
                                                        *fn, index)}));
    }
    std::ranges::sort(signature.own);

    std::map<TypeRef, std::vector<std::uint32_t>> positions;
    std::uint32_t position = 0;
    for (const TypeRef param : types->get().params) {
        bool generic = false;
        for (const TypeRef part : mentioned(param)) {
            if (is_own(signature, part)) {
                generic = true;
                positions[part].push_back(position);
            }
        }
        signature.generic.push_back(generic);
        ++position;
    }
    const FnTypes& declared = types->get();
    const TypeRef result =
        declared.throws ? result_type(declared.result, *declared.throws) : declared.result;
    std::set<std::vector<std::uint32_t>> groups;
    for (const TypeRef part : mentioned(result)) {
        if (!is_own(signature, part)) {
            continue;
        }
        signature.in_result.push_back(part);
        if (const auto group = positions.find(part); group != positions.end()) {
            groups.insert(group->second);
        } else {
            signature.result_unfixed = true;
        }
    }
    signature.groups.assign(groups.begin(), groups.end());
    return found();
}

// A parameter of the result that no argument mentions can only be fixed by the expected type.
void Walker::generic_shape(Shape& shape, names::SymbolId function, names::ModuleId module,
                           std::span<const ExprId> arguments) {
    const auto generic = generic_signature(function);
    if (!generic) {
        return;
    }
    const GenericSignature& signature = generic->get();
    if (arguments.size() != signature.generic.size() || signature.in_result.empty()) {
        return;
    }
    if (signature.result_unfixed) {
        shape.base = Source::context;
    }
    for (const std::vector<std::uint32_t>& group : signature.groups) {
        for (const std::uint32_t position : group) {
            shape.parts.push_back(ExprRef{.module = module, .expr = arguments[position]});
        }
        shape.groups.push_back(shape.parts.size());
    }
}

// An argument replaces what the expected result alone gave, and anything known replaces error and
// handed_off.
bool Walker::bind(Inference& into, TypeRef parameter, TypeRef value, Side side) {
    const Context& context = context_;
    const bool from_result = side == Side::result;
    const std::optional<Bound> bound = bound_to(into, parameter);
    if (!bound || (is_unknown(kind_of(bound->type)) && !is_unknown(kind_of(value)))) {
        into.added.insert_or_assign(parameter, Bound{.type = value, .tentative = from_result});
        return true;
    }
    if (from_result || is_unknown(kind_of(value))) {
        return true;
    }
    const bool fits = compatible(context.result.types, value, bound->type);
    if (bound->tentative) {
        into.added.insert_or_assign(parameter,
                                    Bound{.type = fits ? bound->type : value, .tentative = false});
        return true;
    }
    return fits;
}

bool Walker::unify(Inference& into, TypeRef pattern, TypeRef value, Side side) {
    Context& context = context_;
    const GenericSignature& signature = into.signature;
    std::vector<std::pair<TypeRef, TypeRef>> stack{{pattern, value}};
    // A parameter that is bound to a view already takes what may form that view, as a parameter
    // that is written as a view does.
    if (side == Side::argument && is_own(signature, pattern)) {
        const std::optional<Bound> bound = bound_to(into, pattern);
        if (bound && !bound->tentative) {
            const auto elements = view_elements(context.result.types, value, bound->type);
            if (elements && compatible(context.result.types, elements->first, elements->second)) {
                return true;
            }
        }
    }
    // A view that is formed where the whole argument or the whole result stands: the elements are
    // matched.
    if (side == Side::argument) {
        if (const auto elements = view_elements(context.result.types, value, pattern)) {
            stack = {{elements->second, elements->first}};
        }
    } else if (const auto elements = view_elements(context.result.types, pattern, value)) {
        stack = {{elements->first, elements->second}};
    }
    std::set<std::pair<TypeRef, TypeRef>> seen;
    bool fits = true;
    while (!stack.empty()) {
        const auto [wanted, found] = stack.back();
        stack.pop_back();
        if (!seen.emplace(wanted, found).second) {
            continue;
        }
        if (is_own(signature, wanted)) {
            fits = bind(into, wanted, found, side) && fits;
            continue;
        }
        const TypeData& expected = data_of(wanted);
        // A parameter of the receiver's type, which is not substituted here.
        if (expected.kind == TypeKind::generic_param && into.substituted) {
            continue;
        }
        const TypeData& actual = data_of(found);
        if (is_unknown(actual.kind)) {
            for (const TypeRef part : mentioned(wanted)) {
                if (is_own(signature, part)) {
                    fits = bind(into, part, found, side) && fits;
                }
            }
            continue;
        }
        if (expected.kind != actual.kind || expected.symbol != actual.symbol ||
            expected.length != actual.length ||
            expected.arguments.size() != actual.arguments.size()) {
            fits = fits && is_unknown(expected.kind);
            continue;
        }
        for (const auto& [part, against] : std::views::zip(expected.arguments, actual.arguments)) {
            stack.emplace_back(part, against);
        }
    }
    return fits;
}

TypeRef Walker::substitute(const Inference& from, TypeRef type, Unbound unbound) {
    Context& context = context_;
    std::map<TypeRef, TypeRef> done;  // a type shares its parts
    std::vector<TypeRef> stack{type};
    while (!stack.empty()) {
        const TypeRef at = stack.back();
        if (done.contains(at)) {
            stack.pop_back();
            continue;
        }
        const TypeData& data = data_of(at);
        TypeRef made = at;
        if (data.kind == TypeKind::generic_param) {
            if (const std::optional<Bound> bound = bound_to(from, at)) {
                made = bound->type;
            } else if (is_own(from.signature, at) ? unbound == Unbound::handed_off
                                                  : from.substituted) {
                made = of(TypeKind::handed_off);
            }
        } else if (mentions_generic(at)) {
            bool waits = false;
            for (const TypeRef part : data.arguments) {
                if (!done.contains(part)) {
                    stack.push_back(part);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
            TypeData substituted = data;
            for (TypeRef& part : substituted.arguments) {
                part = done.at(part);
            }
            made = context.result.types.intern(std::move(substituted));
        }
        done.emplace(at, made);
        stack.pop_back();
    }
    return done.at(type);
}

// The arguments that do not depend on what the others fix are typed together: one whose parameter
// mentions no type parameter against it, and one that has a type of its own as it is. The others
// follow, floats first and the integers beyond i64 before the rest, so that literals take one type
// together as the operands of an operator do (R1), and what only the context types comes last.
void Walker::begin_generic_call(const ExprWork& work, const Call& call, const Callee& callee) {
    const GenericSignature& signature = callee.generic->get();
    const auto arguments = syntax().list(call.args);
    Inference inference{.signature = signature,
                        .substituted = callee.substituted,
                        .pending = {},
                        .typed = 0,
                        .solution = std::nullopt,
                        .added = {},
                        .mismatched = false};
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at] && !synthesizes(arguments[at])) {
            inference.pending.push_back(at);
        }
    }
    std::ranges::stable_sort(inference.pending, {}, [this, arguments](std::uint32_t at) {
        const ExprRef argument{.module = body_.module, .expr = arguments[at]};
        const Source source = source_of(argument);
        if (source == Source::floats) {
            return Rank::floats;
        }
        if (source == Source::integers) {
            return sources_[argument.module.index][argument.expr.index].wide ? Rank::wide_integers
                                                                             : Rank::integers;
        }
        return Rank::context;
    });

    calls_.push_back(callee);
    resume(work);
    for (std::size_t at = arguments.size(); at-- > 0;) {
        if (!signature.generic[at]) {
            push(arguments[at], seen(callee.params[at], callee.substituted));
        } else if (synthesizes(arguments[at])) {
            push(arguments[at]);
        }
    }
    inferences_.push_back(std::move(inference));
}

void Walker::continue_generic_call(const ExprWork& work, const Call& call) {
    Inference& inference = inferences_.back();
    const Callee& callee = calls_.back();
    const auto arguments = syntax().list(call.args);
    if (!inference.solution) {
        solve(work, call, inference, callee);
    } else {
        const std::uint32_t last = inference.pending[inference.typed - 1];
        if (!unify(inference, callee.params[last], type_of(arguments[last]), Side::argument)) {
            inference.mismatched = true;
            report_argument(inference, callee.params[last], arguments[last]);
        }
    }
    if (inference.typed == inference.pending.size()) {
        finish_generic_call(work, call);
        return;
    }
    const std::uint32_t next = inference.pending[inference.typed++];
    const std::optional<TypeRef> expected =
        asked_of(inference, callee.params[next], arguments[next]);
    resume(work);
    push(arguments[next], expected);
}

// void is not taken from the expected type: a call that stands where nothing is returned says
// nothing about its parameters.
void Walker::solve(const ExprWork& work, const Call& call, Inference& inference,
                   const Callee& callee) {
    const GenericSignature& signature = inference.signature;
    const auto arguments = syntax().list(call.args);
    SolutionKey key{.callee = signature.symbol,
                    .substituted = inference.substituted,
                    .expected = work.expected,
                    .arguments = {}};
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at] && synthesizes(arguments[at])) {
            key.arguments.emplace_back(at, type_of(arguments[at]));
        }
    }
    const auto [found, added] = solutions_.try_emplace(std::move(key));
    Solution& solution = found->second;
    if (added) {
        for (const auto& [position, type] : found->first.arguments) {
            if (!unify(inference, callee.params[position], type, Side::argument)) {
                solution.mismatched.push_back(position);
            }
        }
        if (work.expected && kind_of(*work.expected) != TypeKind::void_type) {
            // A result that does not fit is reported by the place that expects the type.
            static_cast<void>(unify(inference, callee.result, *work.expected, Side::result));
        }
        solution.bindings = std::exchange(inference.added, {});
        solution.fixed = static_cast<std::size_t>(std::ranges::count_if(
            solution.bindings | std::views::values,
            [this](const Bound& bound) { return kind_of(bound.type) != TypeKind::handed_off; }));
    }
    inference.solution = solution;
    for (const std::uint32_t position : solution.mismatched) {
        report_argument(inference, callee.params[position], arguments[position]);
    }
}

// A literal is asked for the type only when all of it is fixed, and else it has its own (R1). A
// context case that is the whole parameter needs a type to name its enum, so an unfixed one gets
// none. Inside a type that has other parts, what is unfixed is left to slice 6.
std::optional<TypeRef> Walker::asked_of(const Inference& inference, TypeRef parameter,
                                        ExprId argument) {
    const bool fixed = std::ranges::all_of(mentioned(parameter), [&](TypeRef part) {
        return !is_own(inference.signature, part) || bound_to(inference, part).has_value();
    });
    if (!fixed) {
        const Source source = source_of(ExprRef{.module = body_.module, .expr = argument});
        if (source != Source::context || is_own(inference.signature, parameter)) {
            return std::nullopt;
        }
    }
    return substitute(inference, parameter, Unbound::handed_off);
}

void Walker::report_argument(const Inference& inference, TypeRef parameter, ExprId argument) {
    report(kTypeMismatch, span_of(argument),
           std::format("expected `{}`, found `{}`",
                       spell(substitute(inference, parameter, Unbound::kept)),
                       spell(type_of(argument))));
}

void Walker::finish_generic_call(const ExprWork& work, const Call& call) {
    Inference& inference = inferences_.back();
    const Callee& callee = calls_.back();
    const GenericSignature& signature = inference.signature;
    const auto arguments = syntax().list(call.args);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        if (!signature.generic[at]) {
            require(type_of(arguments[at]), seen(callee.params[at], callee.substituted),
                    span_of(arguments[at]), kTypeMismatch);
        }
    }
    TypeRef result = generic_result(inference, callee.result);
    // Name resolution cannot name a method of a receiver whose type it does not know, so nothing
    // takes a call of one for a literal. Where only literals fix its result and nothing expects a
    // type, their default is not set against an operand or given to a binding.
    // The search starts from what the literals bound: the parameters of the result are as many as
    // the signature is long, at every call.
    const bool by_literals =
        std::ranges::any_of(inference.added | std::views::keys, [&signature](TypeRef part) {
            return std::ranges::binary_search(signature.in_result, part);
        });
    if (!work.expected && by_literals && kind_of(result) != TypeKind::error &&
        source_of({.module = body_.module, .expr = work.expr}) == Source::itself) {
        hand_off(span_of(work.expr), HandoffReason::generic_literal);
        result = of(TypeKind::handed_off);
    }
    set_type(work.expr, result);

    const Solution& solution = inference.solution->get();
    std::size_t fixed = solution.fixed;
    for (const auto& [parameter, bound] : inference.added) {
        const auto solved = solution.bindings.find(parameter);
        const bool counted = solved != solution.bindings.end() &&
                             kind_of(solved->second.type) != TypeKind::handed_off;
        if (!counted && kind_of(bound.type) != TypeKind::handed_off) {
            ++fixed;
        }
    }
    if (fixed < signature.own.size()) {
        hand_off(span_of(work.expr), HandoffReason::unfixed_parameter);
    }
    calls_.pop_back();
    inferences_.pop_back();
}

// error where an argument does not fit, or has no type, and the result depends on it: then the
// mistake is reported already. A parameter that nothing fixed makes its part handed_off.
TypeRef Walker::generic_result(Inference& inference, TypeRef declared) {
    if (!mentions_generic(declared)) {
        return declared;
    }
    const GenericSignature& signature = inference.signature;
    Solution& solution = inference.solution->get();
    if (!signature.in_result.empty() && (inference.mismatched || !solution.mismatched.empty())) {
        return of(TypeKind::error);
    }
    std::vector<std::pair<TypeRef, TypeRef>> key;
    for (const auto& [parameter, bound] : inference.added) {
        key.emplace_back(parameter, bound.type);
    }
    const auto [at, added] = solution.results.try_emplace(std::move(key));
    if (added) {
        const bool failed = std::ranges::any_of(signature.in_result, [&](TypeRef part) {
            const std::optional<Bound> bound = bound_to(inference, part);
            return bound && kind_of(bound->type) == TypeKind::error;
        });
        at->second =
            failed ? of(TypeKind::error) : substitute(inference, declared, Unbound::handed_off);
    }
    return at->second;
}

}  // namespace nex::analysis::detail
