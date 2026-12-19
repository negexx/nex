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
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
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
enum class Rank : std::uint8_t { floats, wide_integers, integers, literal_context, context };

// Whether the parameter is one that the function declares.
[[nodiscard]] bool is_own(const GenericSignature& signature, TypeRef type) {
    return std::ranges::binary_search(signature.own, type);
}

// The declaration of a function or of a method.
[[nodiscard]] std::optional<FnId> declaring_fn(const SyntaxTree& syntax,
                                               const names::Symbol& named) {
    if (const auto* id = std::get_if<FnId>(&named.site)) {
        return *id;
    }
    if (const auto* member = std::get_if<MemberId>(&named.site)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(*member).data)) {
            return method->fn;
        }
    }
    return std::nullopt;
}

// Which child of a node of BindingVersions leads to the position, at a level counted from 0.
[[nodiscard]] std::size_t child_of(std::uint32_t position, int level) noexcept {
    return (position >> static_cast<std::uint32_t>(level)) & 1U;
}

// The levels of BindingVersions for so many parameters: none for one.
[[nodiscard]] int depth_of(std::size_t parameters) noexcept {
    return std::bit_width(parameters - 1);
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
        if (!type_table().mentions_generic(part) || !seen.insert(part).second) {
            continue;
        }
        const TypeData& data = data_of(part);
        if (data.kind == TypeKind::generic_param) {
            at->second.push_back(part);
        }
        const std::vector<TypeRef> arguments = type_table().arguments(part);
        stack.insert(stack.end(), arguments.begin(), arguments.end());
    }
    std::ranges::sort(at->second);
    return at->second;
}

std::optional<std::reference_wrapper<const GenericSignature>>
Walker::generic_signature(names::SymbolId function) {
    const auto [at, added] = generics_.try_emplace(function);
    const auto found = [&at] -> std::optional<std::reference_wrapper<const GenericSignature>> {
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
    const std::optional<FnId> fn = declaring_fn(declaring, named);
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
    signature.wraps = !is_own(signature, result);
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
    shape.wraps = signature.wraps;
    for (const std::vector<std::uint32_t>& group : signature.groups) {
        for (const std::uint32_t position : group) {
            shape.parts.push_back(ExprRef{.module = module, .expr = arguments[position]});
        }
        shape.groups.push_back(shape.parts.size());
    }
}

std::optional<Bound> BindingVersions::find(std::uint32_t version, std::uint32_t position,
                                           int depth) const {
    std::uint32_t at = version;
    for (int level = depth; at != 0 && level-- > 0;) {
        at = nodes_[at].at(child_of(position, level));
    }
    if (at == 0) {
        return std::nullopt;
    }
    return bounds_[at - 1];
}

// The path to the position is copied, from the leaf up.
std::uint32_t BindingVersions::insert(std::uint32_t version, std::uint32_t position, int depth,
                                      Bound bound) {
    std::vector<std::uint32_t> path;  // the nodes of the version that are copied, the root first
    std::uint32_t at = version;
    for (int level = depth; level-- > 0;) {
        path.push_back(at);
        at = nodes_[at].at(child_of(position, level));
    }
    bounds_.push_back(bound);
    auto child = static_cast<std::uint32_t>(bounds_.size());
    for (int level = 0; level < depth; ++level) {
        std::array<std::uint32_t, 2> node =
            nodes_[path[static_cast<std::size_t>(depth - 1 - level)]];
        node.at(child_of(position, level)) = child;
        child = static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back(node);
    }
    return child;
}

std::optional<Bound> Walker::bound_to(const Inference& inference, TypeRef parameter) const {
    if (const auto found = inference.added.find(parameter); found != inference.added.end()) {
        return found->second;
    }
    const std::vector<TypeRef>& own = inference.signature.get().own;
    const auto found = std::ranges::lower_bound(own, parameter);
    if (found == own.end() || *found != parameter) {
        return std::nullopt;
    }
    return versions_.find(states_[inference.state].version,
                          static_cast<std::uint32_t>(found - own.begin()), depth_of(own.size()));
}

// Only the parameters of the function are bound, so each that is added has a position.
void Walker::commit(Inference& inference) {
    const std::vector<TypeRef>& own = inference.signature.get().own;
    const int depth = depth_of(own.size());
    const auto known = [this](const Bound& bound) {
        return kind_of(bound.type) != TypeKind::handed_off && !is_open(bound.type);
    };
    BindingState next = states_[inference.state];
    const std::vector<TypeRef>& in_result = mentioned(calls_.back().result);
    for (const auto& [parameter, bound] : inference.added) {
        const auto position =
            static_cast<std::uint32_t>(std::ranges::lower_bound(own, parameter) - own.begin());
        const std::optional<Bound> before = versions_.find(next.version, position, depth);
        next.fixed -= before && known(*before) ? 1U : 0U;
        next.fixed += known(bound) ? 1U : 0U;
        next.version = versions_.insert(next.version, position, depth, bound);
        if (std::ranges::binary_search(in_result, parameter)) {
            const auto number = static_cast<std::uint32_t>(result_states_.size() + 1);
            next.result = result_states_.try_emplace({next.result, parameter, bound.type}, number)
                              .first->second;
        }
    }
    inference.added.clear();
    inference.state = static_cast<std::uint32_t>(states_.size());
    states_.push_back(next);
}

// An argument replaces what the expected result alone gave, and anything known replaces error and
// handed_off.
bool Walker::bind(Inference& into, TypeRef parameter, TypeRef value, Side side) {
    const Context& context = context_;
    const bool from_result = side == Side::result;
    const std::optional<Bound> bound = bound_to(into, parameter);
    // An argument also replaces an array of any length, even with what is not known.
    if (!bound || (is_unknown(kind_of(bound->type)) && !is_unknown(kind_of(value))) ||
        (!from_result && is_open(bound->type))) {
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

std::pair<TypeRef, TypeRef> Walker::match_start(TypeRef pattern, TypeRef value, Side side,
                                                ViewSite site) {
    Context& context = context_;
    TypeTable& types = context.result.types;
    if (side == Side::argument) {
        if (may_form(site, kind_of(pattern))) {
            if (const auto elements = view_elements(types, value, pattern)) {
                return {elements->second, elements->first};
            }
        }
    } else {
        // The pattern is what the call gives here, and the value what is expected of it.
        const TypeRef given = pattern;
        const TypeRef expected = value;
        if (const auto elements = view_elements(types, given, expected)) {
            return {elements->first, elements->second};
        }
    }
    return {pattern, value};
}

bool Walker::bind_mentioned(Inference& into, TypeRef wanted, TypeRef value, Side side) {
    bool fits = true;
    for (const TypeRef part : mentioned(wanted)) {
        if (is_own(into.signature, part)) {
            fits = bind(into, part, value, side) && fits;
        }
    }
    return fits;
}

bool Walker::unify(Inference& into, TypeRef pattern, TypeRef value, Side side, ViewSite site) {
    const GenericSignature& signature = into.signature;
    std::vector<std::pair<TypeRef, TypeRef>> stack{match_start(pattern, value, side, site)};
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
            fits = bind_mentioned(into, wanted, found, side) && fits;
            continue;
        }
        if (expected.kind != actual.kind || expected.symbol != actual.symbol ||
            (expected.length != actual.length && actual.length && !expected.open_length) ||
            type_table().arity(wanted) != type_table().arity(found)) {
            fits = fits && is_unknown(expected.kind);
            continue;
        }
        const std::vector<TypeRef> parts = type_table().arguments(wanted);
        const std::vector<TypeRef> against = type_table().arguments(found);
        for (const auto& [part, with] : std::views::zip(parts, against)) {
            stack.emplace_back(part, with);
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
            const std::optional<Bound> bound = bound_to(from, at);
            if (bound && (unbound == Unbound::hinted || !is_open(bound->type))) {
                made = bound->type;
            } else if (is_own(from.signature, at) ? unbound != Unbound::kept : from.substituted) {
                made = of(TypeKind::handed_off);
            }
        } else if (type_table().mentions_generic(at)) {
            bool waits = false;
            std::vector<TypeRef> parts = type_table().arguments(at);
            for (const TypeRef part : parts) {
                if (!done.contains(part)) {
                    stack.push_back(part);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
            for (TypeRef& part : parts) {
                part = done.at(part);
            }
            TypeData substituted = data;
            substituted.arguments = context.result.types.list(parts);
            made = context.result.types.intern(substituted);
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
void Walker::begin_generic_call(const ExprWork& work, const Call& call, const Callee& callee,
                                const GenericSignature& signature) {
    const auto arguments = syntax().list(call.args);
    std::vector<ExprId> generic;
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at]) {
            generic.push_back(arguments[at]);
        }
    }
    calls_.push_back(callee);
    inferences_.push_back(Inference{.signature = signature,
                                    .substituted = callee.substituted,
                                    .arranged = false,
                                    .pending = {},
                                    .typed = 0,
                                    .solution = std::nullopt,
                                    .state = 0,
                                    .added = {},
                                    .mismatched = false});
    resume(work);
    push_sources(generic);
}

void Walker::arrange_generic_call(const ExprWork& work, const Call& call, Inference& inference,
                                  const Callee& callee) {
    const GenericSignature& signature = inference.signature;
    const auto arguments = syntax().list(call.args);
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
        return sources_[argument.module.index][argument.expr.index].literals ? Rank::literal_context
                                                                             : Rank::context;
    });
    inference.arranged = true;

    resume(work);
    for (std::size_t at = arguments.size(); at-- > 0;) {
        if (!signature.generic[at]) {
            push(arguments[at], seen(callee.params[at], callee.substituted),
                 parameter_site(callee.modes, at));
        } else if (synthesizes(arguments[at])) {
            push(arguments[at], std::nullopt, view_parameter_site(callee, at));
        }
    }
}

// The site of an argument of a generic function, where its parameter is written as a view: a match
// that is such an argument forms the view in its arms even where nothing is expected of it.
ViewSite Walker::view_parameter_site(const Callee& callee, std::size_t at) const noexcept {
    const ViewSite site = parameter_site(callee.modes, at);
    return may_form(site, kind_of(callee.params[at])) ? site : ViewSite::none;
}

// What a value gives for a parameter type is found once for each state.
void Walker::continue_generic_call(const ExprWork& work, const Call& call) {
    Inference& inference = inferences_.back();
    const Callee& callee = calls_.back();
    if (!inference.arranged) {
        arrange_generic_call(work, call, inference, callee);
        return;
    }
    const auto arguments = syntax().list(call.args);
    if (!inference.solution) {
        solve(work, call, inference, callee);
    } else {
        const std::uint32_t last = inference.pending[inference.typed - 1];
        const TypeRef parameter = callee.params[last];
        const TypeRef value = type_of(arguments[last]);
        const ViewSite site = parameter_site(callee.modes, last);
        const auto [found, added] = matched_.try_emplace({inference.state, parameter, value, site});
        if (added) {
            const bool fits = unify(inference, parameter, value, Side::argument, site);
            if (!inference.added.empty()) {
                commit(inference);
            }
            found->second = Matched{.state = inference.state, .fits = fits};
        }
        inference.state = found->second.state;
        if (!found->second.fits) {
            inference.mismatched = true;
            report_argument(inference, parameter, arguments[last]);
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
    push(arguments[next], expected, view_parameter_site(callee, next));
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
            if (!unify(inference, callee.params[position], type, Side::argument,
                       parameter_site(callee.modes, position))) {
                solution.mismatched.push_back(position);
            }
        }
        if (work.expected && kind_of(*work.expected) != TypeKind::void_type) {
            // A result that does not fit is reported by the place that expects the type.
            static_cast<void>(unify(inference, callee.result, *work.expected, Side::result));
        }
        // A state of its own even where nothing is bound: what follows from a state is found for
        // one function, with its parameters of the receiver substituted or not.
        commit(inference);
        solution.state = inference.state;
    }
    inference.state = solution.state;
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
    const auto [found, added] = asked_.try_emplace({inference.state, parameter});
    if (added) {
        const bool fixed = std::ranges::all_of(mentioned(parameter), [&](TypeRef part) {
            return !is_own(inference.signature, part) || bound_to(inference, part).has_value();
        });
        // An array of any length is asked for only where arrays and views lead to it.
        TypeRef type = substitute(inference, parameter, Unbound::hinted);
        const bool misplaced = context_.get().result.types.openness(type) == Openness::mixed;
        if (misplaced) {
            type = substitute(inference, parameter, Unbound::handed_off);
        }
        found->second = Asked{.fixed = fixed && !misplaced, .type = type};
    }
    if (!found->second.fixed) {
        const Source source = source_of(ExprRef{.module = body_.module, .expr = argument});
        if (source != Source::context || literals_give(argument) ||
            is_own(inference.signature, parameter)) {
            return std::nullopt;
        }
    }
    return found->second.type;
}

TypeRef Walker::with_bound(const Inference& inference, TypeRef parameter) {
    const auto [found, added] = substituted_.try_emplace({inference.state, parameter});
    if (added) {
        found->second = substitute(inference, parameter, Unbound::kept);
    }
    return found->second;
}

void Walker::report_argument(const Inference& inference, TypeRef parameter, ExprId argument) {
    report_mismatch(kTypeMismatch, span_of(argument), with_bound(inference, parameter),
                    type_of(argument));
}

// A parameter that is written as a view has its elements matched already, so here the view that the
// argument forms is only recorded.
void Walker::finish_generic_call(const ExprWork& work, const Call& call) {
    Inference& inference = inferences_.back();
    const Callee& callee = calls_.back();
    const GenericSignature& signature = inference.signature;
    const auto arguments = syntax().list(call.args);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        const ExprId argument = arguments[at];
        const ViewSite site = parameter_site(callee.modes, at);
        if (!signature.generic[at]) {
            require_at(argument, seen(callee.params[at], callee.substituted), site,
                       span_of(argument), kTypeMismatch);
        } else if (may_form(site, kind_of(callee.params[at]))) {
            form_view(argument, with_bound(inference, callee.params[at]), site);
        }
    }
    set_type(work.expr, generic_result(inference, callee.result));
    if (states_[inference.state].fixed < signature.own.size()) {
        hand_off(span_of(work.expr), HandoffReason::unfixed_parameter);
    }
    calls_.pop_back();
    inferences_.pop_back();
}

// error where an argument does not fit, or has no type, and the result depends on it: then the
// mistake is reported already. A parameter that nothing fixed makes its part handed_off.
TypeRef Walker::generic_result(Inference& inference, TypeRef declared) {
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    const GenericSignature& signature = inference.signature;
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    const bool refused = inference.mismatched || (solution && !solution->get().mismatched.empty());
    if (!signature.in_result.empty() && refused) {
        return of(TypeKind::error);
    }
    const auto [found, added] = results_.try_emplace(
        {signature.symbol, declared, inference.substituted, states_[inference.state].result});
    if (added) {
        const bool failed = std::ranges::any_of(signature.in_result, [&](TypeRef part) {
            const std::optional<Bound> bound = bound_to(inference, part);
            return bound && kind_of(bound->type) == TypeKind::error;
        });
        found->second =
            failed ? of(TypeKind::error) : substitute(inference, declared, Unbound::handed_off);
    }
    return found->second;
}

}  // namespace nex::analysis::detail
