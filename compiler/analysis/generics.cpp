// The calls of generic functions and methods (slice 5 spec, Handoffs to slice 6). A type parameter
// is fixed by the arguments that have a type of their own, then by the expected result, then by the
// literals, and one that nothing fixes is handed off. Constraints are checked by slice 6.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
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

// Fills the lists, and the parameters in their sorted order, of a signature whose declaration has
// these parameters of its own, in the order declared.
void Walker::declare_parameters(GenericSignature& signature, names::ModuleId module,
                                names::SymbolSite site, std::size_t count) {
    Context& context = context_;
    std::vector<TypeRef> by_position;
    std::vector<std::pair<TypeRef, std::uint32_t>> declared_at;
    by_position.reserve(count);
    declared_at.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        by_position.push_back(context.result.types.intern(TypeData{
            .kind = TypeKind::generic_param,
            .arguments = {},
            .length = {},
            .symbol = context.queries.declared(module, SymbolKind::generic_param, site, index)}));
        declared_at.emplace_back(by_position.back(), index);
    }
    signature.declared = context.result.types.list(by_position);
    std::ranges::sort(declared_at);
    for (const auto& [parameter, index] : declared_at) {
        signature.own.push_back(parameter);
        signature.index.push_back(index);
    }
}

std::optional<std::reference_wrapper<const GenericSignature>>
Walker::nominal_signature(names::SymbolId nominal) {
    const auto [at, added] = generics_.try_emplace({nominal, false});
    const auto found = [&at] -> std::optional<std::reference_wrapper<const GenericSignature>> {
        if (!at->second) {
            return std::nullopt;
        }
        return *at->second;
    };
    Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, nominal);
    if (!added || !named.module) {
        return found();
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    std::size_t count = 0;
    if (const auto* structure = std::get_if<StructId>(&named.site)) {
        count = declaring.list(declaring.struct_decl(*structure).generics).size();
    } else if (const auto* enumeration = std::get_if<EnumId>(&named.site)) {
        count = declaring.list(declaring.enum_decl(*enumeration).generics).size();
    }
    if (count == 0) {
        return found();
    }
    GenericSignature& signature = at->second.emplace();
    signature.symbol = nominal;
    declare_parameters(signature, *named.module, named.site, count);
    // The parameters of a struct or enum are those of an owner, also for its own members.
    signature.owner_count = static_cast<std::uint32_t>(count);
    signature.declared_owner = signature.declared;
    signature.declared = context.result.types.list({});
    return found();
}

std::optional<std::reference_wrapper<const GenericSignature>>
Walker::generic_signature(names::SymbolId declared, bool owner_fixed) {
    Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, declared);
    if (named.kind == SymbolKind::struct_type || named.kind == SymbolKind::enum_type) {
        return nominal_signature(declared);
    }
    if (!named.module || (named.kind != SymbolKind::function && named.kind != SymbolKind::method)) {
        return std::nullopt;
    }
    // A method with a receiver is only called on one.
    const bool fixed = named.kind == SymbolKind::method && (owner_fixed || !named.is_static);
    const auto [at, added] = generics_.try_emplace({declared, fixed});
    const auto found = [&at] -> std::optional<std::reference_wrapper<const GenericSignature>> {
        if (!at->second) {
            return std::nullopt;
        }
        return *at->second;
    };
    if (!added) {
        return found();
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    const std::optional<FnId> fn = declaring_fn(declaring, named);
    const auto types = fn_types(context, declared);
    if (!fn || !types) {
        return found();
    }
    const std::size_t count = declaring.list(declaring.fn(*fn).signature.generics).size();
    const FnTypes& written = types->get();
    const auto owner = written.owner ? nominal_signature(*written.owner) : std::nullopt;
    if (count == 0 && !owner) {
        return found();
    }

    GenericSignature& signature = at->second.emplace();
    signature.symbol = declared;
    signature.declared_owner = context.result.types.list({});
    if (owner) {
        signature.owner = owner;
        signature.owner_count = owner->get().owner_count;
        signature.declared_owner = owner->get().declared_owner;
    }
    declare_parameters(signature, *named.module, *fn, count);

    // Whether a use infers the parameter: one of the owner is not where its arguments are given.
    const auto inferred = [&signature, fixed](TypeRef part) {
        return fixed ? std::ranges::binary_search(signature.own, part) : is_own(signature, part);
    };
    std::map<TypeRef, std::vector<std::uint32_t>> positions;
    std::uint32_t position = 0;
    for (const TypeRef param : written.params) {
        bool generic = false;
        for (const TypeRef part : mentioned(param)) {
            if (inferred(part)) {
                generic = true;
                positions[part].push_back(position);
            }
        }
        signature.generic.push_back(generic);
        ++position;
    }
    const TypeRef result =
        written.throws ? result_type(written.result, *written.throws) : written.result;
    signature.wraps = !inferred(result);
    std::set<std::vector<std::uint32_t>> groups;
    for (const TypeRef part : mentioned(result)) {
        if (!inferred(part)) {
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

ArrayRef Walker::state_of(ListRef arguments) {
    std::vector<ListRef> stack{arguments};
    while (!stack.empty()) {
        const ListRef list = stack.back();
        if (states_.contains(list)) {
            stack.pop_back();
            continue;
        }
        const ListNode node = type_table().list_node(list);
        std::array<std::uint32_t, kFanout> items{};
        bool waits = false;
        for (std::size_t at = 0; at < node.count; ++at) {
            if (node.height == 0) {
                items.at(at) = element_of(Bound{.type = value_at(node, at), .tentative = false});
            } else if (const auto made = states_.find(child_at(node, at)); made != states_.end()) {
                items.at(at) = made->second.index;
            } else {
                stack.push_back(child_at(node, at));
                waits = true;
            }
        }
        if (!waits) {
            states_.emplace(list,
                            bindings_.stored(node.height, std::span{items}.first(node.count)));
            stack.pop_back();
        }
    }
    return states_.at(arguments);
}

ArrayRef Walker::receiver_state(const GenericSignature& signature, TypeRef receiver) {
    const std::size_t all = parameters_of(signature);
    if (type_table().arity(receiver) != signature.owner_count) {
        return bindings_.filled(all, 0);  // no instance of the owner
    }
    return bindings_.resized(state_of(data_of(receiver).arguments), all);
}

std::optional<Inference> Walker::of_instance(TypeRef instance) {
    const std::optional<names::SymbolId> symbol = data_of(instance).symbol;
    const auto signature = symbol ? nominal_signature(*symbol) : std::nullopt;
    if (!signature) {
        return std::nullopt;
    }
    return Inference{.signature = *signature, .state = receiver_state(signature->get(), instance)};
}

TypeRef Walker::member_type(TypeRef receiver, names::SymbolId field) {
    const TypeRef declared = declared_type(context_, field).value_or(of(TypeKind::error));
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    const std::optional<Inference> from = of_instance(receiver);
    return from ? instantiated(*from, declared) : of(TypeKind::error);
}

TypeRef Walker::instantiated(const Inference& from, TypeRef declared) {
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    const ArrayRef relevant =
        bindings_.restrict(from.state, mentions(from.signature, part_of(declared)).positions);
    return tally(relevant).failed ? of(TypeKind::error)
                                  : substitute(from, declared, Unbound::handed_off);
}

TypeRef Walker::parameter_type(const Inference& from, TypeRef parameter) {
    return type_table().mentions_generic(parameter)
               ? substitute(from, parameter, Unbound::handed_off)
               : parameter;
}

// A parameter of the result that no argument mentions can only be fixed by the expected type.
void Walker::generic_shape(Shape& shape, names::SymbolId function, names::ModuleId module,
                           std::span<const ExprId> arguments, bool owner_fixed) {
    const auto generic = generic_signature(function, owner_fixed);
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

std::uint32_t Walker::element_of(Bound bound) {
    const auto next = static_cast<std::uint32_t>(bounds_.size() + 1);
    const auto [at, added] = bound_numbers_.try_emplace(bound, next);
    if (added) {
        bounds_.push_back(bound);
    }
    return at->second;
}

std::optional<Bound> Walker::bound_of(std::uint32_t element) const {
    if (element == 0) {
        return std::nullopt;
    }
    return bounds_[element - 1];
}

// Only the parameters of the function are bound.
std::optional<Bound> Walker::bound_to(const Inference& inference, TypeRef parameter) const {
    const GenericSignature& signature = inference.signature;
    if (!is_own(signature, parameter)) {
        return std::nullopt;
    }
    return bound_of(bindings_.at(inference.state, position_of(signature, parameter)));
}

// A node is made after its children, but not all nodes are states, so only those of a state are
// looked at.
Tally Walker::tally(ArrayRef state) {
    std::vector<ArrayRef> stack{state};
    while (!stack.empty()) {
        const ArrayRef at = stack.back();
        tallies_.resize(std::max(tallies_.size(), bindings_.count()));
        if (tallies_[at.index]) {
            stack.pop_back();
            continue;
        }
        const PersistentArrays::Node& node = bindings_.node(at);
        Tally found{};
        bool waits = false;
        for (const std::uint32_t item : std::span{node.items}.first(node.count)) {
            if (node.height == 0) {
                if (const std::optional<Bound> bound = bound_of(item)) {
                    const bool known =
                        kind_of(bound->type) != TypeKind::handed_off && !is_open(bound->type);
                    found.fixed += known ? 1U : 0U;
                    found.failed = found.failed || kind_of(bound->type) == TypeKind::error;
                }
            } else if (const std::optional<Tally>& child = tallies_[item]) {
                found.fixed += child->fixed;
                found.failed = found.failed || child->failed;
            } else {
                stack.push_back(ArrayRef{.index = item});
                waits = true;
            }
        }
        if (!waits) {
            tallies_[at.index] = found;
            stack.pop_back();
        }
    }
    return tallies_[state.index].value_or(Tally{});
}

// An argument replaces what the expected result alone gave, and anything known replaces error and
// handed_off.
Combined Walker::combine(std::uint32_t bound, std::uint32_t added, Side side) {
    if (bound == 0) {
        return Combined{.element = added, .fits = true};
    }
    // Copies: a bound that is numbered here may move the others.
    const Bound old = bounds_[bound - 1];
    const Bound value = bounds_[added - 1];
    const bool from_result = side == Side::result;
    // An argument also replaces an array of any length, even with what is not known.
    if ((is_unknown(kind_of(old.type)) && !is_unknown(kind_of(value.type))) ||
        (!from_result && is_open(old.type))) {
        return Combined{.element = added, .fits = true};
    }
    if (from_result || is_unknown(kind_of(value.type))) {
        return Combined{.element = bound, .fits = true};
    }
    const bool fits = type_table().compatible(value.type, old.type);
    // The bound of those that fit knows each length that one of them knows.
    const TypeRef joined = fits ? type_table().with_lengths(old.type, value.type) : old.type;
    if (old.tentative) {
        const Bound made{.type = fits ? joined : value.type, .tentative = false};
        return Combined{.element = element_of(made), .fits = true};
    }
    if (joined != old.type) {
        return Combined{.element = element_of(Bound{.type = joined, .tentative = false}),
                        .fits = true};
    }
    return Combined{.element = bound, .fits = fits};
}

bool Walker::bind(Inference& into, TypeRef parameter, TypeRef value, Side side) {
    const std::size_t position = position_of(into.signature, parameter);
    const std::uint32_t bound = bindings_.at(into.state, position);
    const std::uint32_t added = element_of(Bound{.type = value, .tentative = side == Side::result});
    const Combined made = combine(bound, added, side);
    if (made.element != bound) {
        into.state = bindings_.set(into.state, position, made.element);
    }
    return made.fits;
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
    const auto [wanted, found] = match_start(pattern, value, side, site);
    if (!mentions(into.signature, part_of(wanted)).linear) {
        return unify_leaves(into, wanted, found, side);
    }
    const Fragment added = fragment(into, wanted, found, side);
    const Merged merged =
        bindings_.merge(into.state, added.bound, merged_.at(std::to_underlying(side)),
                        [this, side](std::uint32_t bound, std::uint32_t given) {
                            return combine(bound, given, side);
                        });
    into.state = merged.array;
    return added.fits && merged.fits;
}

bool Walker::unify_leaves(Inference& into, TypeRef pattern, TypeRef value, Side side) {
    const GenericSignature& signature = into.signature;
    std::vector<std::pair<TypeRef, TypeRef>> stack{{pattern, value}};
    std::set<std::pair<TypeRef, TypeRef>> seen;
    bool fits = true;
    while (!stack.empty()) {
        const auto [wanted, found] = stack.back();
        stack.pop_back();
        // A type with no generic parameter binds nothing against itself and fits.
        if ((wanted == found && !type_table().mentions_generic(wanted)) ||
            !seen.emplace(wanted, found).second) {
            continue;
        }
        if (is_own(signature, wanted)) {
            fits = bind(into, wanted, found, side) && fits;
            continue;
        }
        const TypeData& expected = data_of(wanted);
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
    Inference inference{.signature = signature};
    if (callee.receiver) {
        inference.receiver = data_of(*callee.receiver).arguments;
        inference.state = receiver_state(signature, *callee.receiver);
    } else {
        inference.state = bindings_.filled(parameters_of(signature), 0);
    }
    inferences_.push_back(std::move(inference));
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
            push(arguments[at], parameter_type(inference, callee.params[at]),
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
        const GenericSignature& signature = inference.signature;
        const auto [found, added] =
            matched_.try_emplace({signature.symbol, inference.state, parameter, value, site});
        if (added) {
            const bool fits = unify(inference, parameter, value, Side::argument, site);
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
                    .state = inference.state,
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
        if (work.expected && kind_of(*work.expected) != TypeKind::void_type &&
            !signature.in_result.empty()) {
            // A result that does not fit is reported by the place that expects the type.
            static_cast<void>(unify(inference, callee.result, *work.expected, Side::result));
        }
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
    const GenericSignature& signature = inference.signature;
    const auto [found, added] = asked_.try_emplace({signature.symbol, inference.state, parameter});
    if (added) {
        // Whether every parameter that the type mentions is bound.
        const ArrayRef positions = mentions(signature, part_of(parameter)).positions;
        const ArrayRef bound = bindings_.restrict(inference.state, positions);
        const bool fixed = bindings_.node(bound).nonzero == bindings_.node(positions).nonzero;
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
        if (source != Source::context || literals_give(argument) || is_own(signature, parameter)) {
            return std::nullopt;
        }
    }
    return found->second.type;
}

void Walker::report_argument(const Inference& inference, TypeRef parameter, ExprId argument) {
    report_mismatch(kTypeMismatch, span_of(argument),
                    substitute(inference, parameter, Unbound::kept), type_of(argument));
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
            require_at(argument, parameter_type(inference, callee.params[at]), site,
                       span_of(argument), kTypeMismatch);
        } else if (may_form(site, kind_of(callee.params[at]))) {
            form_view(argument, substitute(inference, callee.params[at], Unbound::kept), site);
        }
    }
    // An argument that is reported does not have them compared again.
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    if (!inference.mismatched && (!solution || solution->get().mismatched.empty())) {
        agree_arguments(callee, signature, arguments);
    }
    set_type(work.expr, generic_result(inference, callee.result));
    record_use(work.expr, inference);
    // What a receiver gives is not for the call to fix.
    const bool fixed =
        inference.receiver
            ? tally(bindings_.restrict(inference.state,
                                       mentions(signature, part_of(signature.declared)).positions))
                      .fixed == signature.own.size()
            : tally(inference.state).fixed == parameters_of(signature);
    if (!fixed) {
        hand_off(span_of(work.expr), HandoffReason::unfixed_parameter);
    }
    calls_.pop_back();
    inferences_.pop_back();
}

// What nothing fixes is handed off. The type arguments of the owner are those of the receiver where
// there is one. Else they are written by the signature of the owner, whose positions are the first
// of the state: what is made for them is then shared by every method of the struct.
void Walker::record_use(ExprId at, const Inference& inference) {
    const GenericSignature& signature = inference.signature;
    ListRef type_arguments = signature.declared_owner;
    if (inference.receiver) {
        type_arguments = *inference.receiver;
    } else if (signature.owner) {
        const Inference of_owner{.signature = *signature.owner,
                                 .state =
                                     bindings_.resized(inference.state, signature.owner_count)};
        type_arguments = substitute(of_owner, type_arguments, Unbound::handed_off);
    }
    const GenericUse use{.declaration = signature.symbol,
                         .type_arguments = type_arguments,
                         .arguments =
                             substitute(inference, signature.declared, Unbound::handed_off)};
    tables().generic_uses.insert_or_assign(at.index, use);
}

// The arguments of parameters that are declared with one type are of one type, unless views of
// them are formed. What a type parameter is bound to holds handed_off only where one of them does.
void Walker::agree_arguments(const Callee& callee, const GenericSignature& signature,
                             std::span<const ExprId> arguments) {
    const auto partly = [this, &signature, &arguments](std::size_t at) {
        return signature.generic[at] && type_table().has_handed_off(type_of(arguments[at]));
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
        agree(entry->second, arguments[at], said_of(arguments[at]), false);
    }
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
    return instantiated(inference, declared);
}

}  // namespace nex::analysis::detail
