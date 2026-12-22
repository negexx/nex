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

// What a function, a method or the method signature of an interface writes: its types, the site of
// its declaration, and the number of generic parameters of its own.
struct WrittenFunction {
    const FnTypes* types;
    names::SymbolSite site;
    std::size_t count;
};

// nullopt for one whose types are not known. A signature of an interface has no body, so its types
// are kept apart from those of the functions that a call names.
[[nodiscard]] std::optional<WrittenFunction>
written_function(const Context& context, const names::Symbol& named, names::SymbolId declared) {
    if (!named.module) {
        return std::nullopt;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    if (const auto* sig = std::get_if<SigId>(&named.site)) {
        const auto held = context.declared.interface_methods.find(declared);
        if (held == context.declared.interface_methods.end()) {
            return std::nullopt;
        }
        return WrittenFunction{
            .types = &held->second,
            .site = *sig,
            .count = declaring.list(declaring.sig(*sig).data.signature.generics).size()};
    }
    const std::optional<FnId> fn = declaring_fn(declaring, named);
    const auto types = fn_types(context, declared);
    if (!fn || !types) {
        return std::nullopt;
    }
    return WrittenFunction{.types = &types->get(),
                           .site = *fn,
                           .count = declaring.list(declaring.fn(*fn).signature.generics).size()};
}

// The signature that a table holds, or nothing where the declaration has none.
[[nodiscard]] std::optional<std::reference_wrapper<const GenericSignature>>
held_signature(const std::optional<GenericSignature>& held) {
    if (!held) {
        return std::nullopt;
    }
    return *held;
}

// Whether the arguments of the owner are given, by a receiver or an alias, and not inferred. A
// method with a receiver is only called on one.
[[nodiscard]] bool owner_given(const names::Symbol& named, bool is_case, bool owner_fixed) {
    if (is_case) {
        return owner_fixed;
    }
    return named.kind == SymbolKind::method && (owner_fixed || !named.is_static);
}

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
    const auto found = [&at] { return held_signature(at->second); };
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
    const bool is_case = named.kind == SymbolKind::enum_case && named.parent;
    if (!named.module ||
        (named.kind != SymbolKind::function && named.kind != SymbolKind::method && !is_case)) {
        return std::nullopt;
    }
    const bool fixed = owner_given(named, is_case, owner_fixed);
    const auto [at, added] = generics_.try_emplace({declared, fixed});
    const auto found = [&at] { return held_signature(at->second); };
    if (!added) {
        return found();
    }
    // A case takes its payload and makes its enum, whose parameters are all that it has.
    std::span<const TypeRef> params;
    TypeRef result{};
    std::optional<names::SymbolId> parent;
    std::optional<names::SymbolSite> site;  // of the function, where it has generics of its own
    std::size_t count = 0;
    if (is_case) {
        parent = named.parent;
        params = payload_types(context, declared);
        result = declared_type(context, *named.parent).value_or(of(TypeKind::error));
    } else {
        const std::optional<WrittenFunction> function = written_function(context, named, declared);
        if (!function) {
            return found();
        }
        site = function->site;
        count = function->count;
        const FnTypes& written = *function->types;
        parent = written.owner;
        params = written.params;
        result = written.throws ? result_type(written.result, *written.throws) : written.result;
    }
    const auto owner = parent ? nominal_signature(*parent) : std::nullopt;
    if (count == 0 && !owner) {
        return found();
    }

    GenericSignature& signature = at->second.emplace();
    signature.symbol = declared;
    signature.of_type = is_case;
    signature.declared_owner = context.result.types.list({});
    signature.declared = signature.declared_owner;
    if (owner) {
        signature.owner = owner;
        signature.owner_count = owner->get().owner_count;
        signature.declared_owner = owner->get().declared_owner;
    }
    if (site) {
        declare_parameters(signature, *named.module, *site, count);
    }

    classify_parameters(signature, params, result, fixed);
    return found();
}

void Walker::classify_parameters(GenericSignature& signature, std::span<const TypeRef> params,
                                 TypeRef result, bool fixed) {
    // Whether a use infers the parameter: one of the owner is not where its arguments are given.
    const auto inferred = [&signature, fixed](TypeRef part) {
        return fixed ? std::ranges::binary_search(signature.own, part) : is_own(signature, part);
    };
    std::map<TypeRef, std::vector<std::uint32_t>> positions;
    std::uint32_t position = 0;
    for (const TypeRef param : params) {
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
    signature.wraps = !inferred(result);
    std::set<std::vector<std::uint32_t>> groups;
    for (const TypeRef part : mentioned(result)) {
        if (!inferred(part)) {
            continue;
        }
        signature.in_result = true;
        if (const auto group = positions.find(part); group != positions.end()) {
            groups.insert(group->second);
        } else {
            signature.result_unfixed = true;
        }
    }
    signature.groups.assign(groups.begin(), groups.end());
}

// The result mentions every parameter of the struct, so what is found here costs what the fields
// mention, and not the arity of the struct.
const Constructor& Walker::constructor(names::SymbolId structure,
                                       std::span<const names::SymbolId> fields) {
    const auto [at, added] = constructors_.try_emplace(
        std::pair{structure, std::vector<names::SymbolId>(fields.begin(), fields.end())});
    Constructor& made = at->second;
    if (!added) {
        return made;
    }
    Context& context = context_;
    const auto found = nominal_signature(structure);
    if (!found) {
        return made;  // not reached: only a generic struct has a literal that is inferred
    }
    const GenericSignature& nominal = found->get();
    GenericSignature& signature = made.signature;
    signature.symbol = structure;
    signature.owner = nominal;
    signature.owner_count = nominal.owner_count;
    signature.declared_owner = nominal.declared_owner;
    signature.declared = context.result.types.list({});
    signature.in_result = true;
    signature.wraps = true;
    signature.of_type = true;
    signature.variant = static_cast<std::uint32_t>(constructors_.size());
    std::map<TypeRef, std::vector<std::uint32_t>> positions;
    for (const names::SymbolId field : fields) {
        const TypeRef param = declared_type(context, field).value_or(of(TypeKind::error));
        bool generic = false;
        for (const TypeRef part : mentioned(param)) {
            if (is_own(signature, part)) {
                generic = true;
                positions[part].push_back(static_cast<std::uint32_t>(made.params.size()));
            }
        }
        made.params.push_back(param);
        signature.generic.push_back(generic);
    }
    signature.result_unfixed = positions.size() < signature.owner_count;
    std::set<std::vector<std::uint32_t>> groups;
    for (const auto& [parameter, group] : positions) {
        groups.insert(group);
    }
    signature.groups.assign(groups.begin(), groups.end());
    made.result = declared_type(context, structure).value_or(of(TypeKind::error));
    return made;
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
    const bool unfixed =
        from.unbound == Unbound::failed &&
        bindings_.node(relevant).nonzero <
            bindings_.node(mentions(from.signature, part_of(declared)).positions).nonzero;
    return unfixed || tally(relevant).failed ? of(TypeKind::error)
                                             : substitute(from, declared, from.unbound);
}

TypeRef Walker::parameter_type(const Inference& from, TypeRef parameter) {
    return type_table().mentions_generic(parameter) ? substitute(from, parameter, from.unbound)
                                                    : parameter;
}

// A parameter of the result that no argument mentions can only be fixed by the expected type.
void Walker::generic_shape(Shape& shape, const GenericSignature& signature, names::ModuleId module,
                           std::span<const ExprId> arguments) {
    if (arguments.size() != signature.generic.size() || !signature.in_result) {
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
                    found.fixed += is_fixed(*bound) ? 1U : 0U;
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

bool Walker::is_fixed(const Bound& bound) const noexcept {
    return !type_table().has_handed_off(bound.type) && !is_open(bound.type);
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
    // An argument also replaces an array of any length, even with what is not known. Where the
    // result gives error, what is not solved is so: its mistake is reported already.
    if ((is_unknown(kind_of(old.type)) && !is_unknown(kind_of(value.type))) ||
        (!from_result && is_open(old.type)) ||
        (from_result && kind_of(old.type) == TypeKind::handed_off &&
         kind_of(value.type) == TypeKind::error)) {
        return Combined{.element = added, .fits = true};
    }
    const bool holed = type_table().has_handed_off(old.type);
    if (is_unknown(kind_of(value.type)) || (from_result && !holed)) {
        return Combined{.element = bound, .fits = true};
    }
    const bool fits = type_table().compatible(value.type, old.type);
    // The expected result only says what is not solved yet.
    if (from_result) {
        if (!fits) {
            return Combined{.element = bound, .fits = true};
        }
        const Bound made{.type = type_table().solved(old.type, value.type),
                         .tentative = old.tentative};
        return Combined{.element = element_of(made), .fits = true};
    }
    // The bound of those that fit knows each length and each part that one of them knows.
    TypeRef joined = fits ? type_table().with_lengths(old.type, value.type) : old.type;
    if (fits && holed) {
        joined = type_table().filled(joined, value.type);
    }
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
void Walker::begin_generic_call(const ExprWork& work, std::span<const ExprId> arguments,
                                const Callee& callee, const GenericSignature& signature) {
    std::vector<ExprId> generic;
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at]) {
            generic.push_back(arguments[at]);
        }
    }
    calls_.push_back(callee);
    const Context& context = context_;
    Inference inference{.signature = signature};
    inference.reports = context.reports.size();
    inference.records = context.written.expressions.size();
    inference.constrained = callee.constrained;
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

void Walker::arrange_generic_call(const ExprWork& work, std::span<const ExprId> arguments,
                                  Inference& inference, const Callee& callee) {
    const GenericSignature& signature = inference.signature;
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

TypeRef Walker::given_by(ExprId argument) {
    const TypeRef typed = type_of(argument);
    return type_table().has_handed_off(typed) ? type_table().filled(typed, said_of(argument))
                                              : typed;
}

// What a value gives for a parameter type is found once for each state.
void Walker::continue_generic_call(const ExprWork& work, std::span<const ExprId> arguments) {
    Inference& inference = inferences_.back();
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
        const TypeRef value = given_by(arguments[last]);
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
        finish_generic_call(work, arguments);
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
void Walker::solve(const ExprWork& work, std::span<const ExprId> arguments, Inference& inference,
                   const Callee& callee) {
    const GenericSignature& signature = inference.signature;
    SolutionKey key{.callee = signature.symbol,
                    .variant = signature.variant,
                    .state = inference.state,
                    .expected = work.expected,
                    .arguments = {}};
    for (std::uint32_t at = 0; at < arguments.size(); ++at) {
        if (signature.generic[at] && synthesizes(arguments[at])) {
            key.arguments.emplace_back(at, given_by(arguments[at]));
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
            signature.in_result) {
            // A result that does not fit is reported by the place that expects the type.
            solution.expected_refused =
                !unify(inference, callee.result, *work.expected, Side::result);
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
// none. Inside a type that has other parts, what is unfixed is solved by the fill pass at the end
// of the use.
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

// A use inside another whose expected type is not solved waits for it. Else it is concluded, and
// what it has solved is taken to its arguments.
void Walker::finish_generic_call(const ExprWork& work, std::span<const ExprId> arguments) {
    Inference& inference = inferences_.back();
    const bool inside = inferences_.size() > 1;
    if (inside && may_be_solved(work.expected)) {
        const bool poisoned = std::ranges::any_of(arguments, [this](ExprId argument) {
            return kind_of(type_of(argument)) == TypeKind::error;
        });
        suspend(work, arguments, poisoned);
    } else {
        std::vector<Filling> parts;
        conclude(work, calls_.back(), inference, arguments, parts);
        if (inside) {
            concluded_.insert(work.expr.index);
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
    calls_.pop_back();
    inferences_.pop_back();
}

// Its type has what is not solved as handed_off, which the use around it solves.
void Walker::suspend(const ExprWork& work, std::span<const ExprId> arguments, bool poisoned) {
    Inference& inference = inferences_.back();
    const Callee& callee = calls_.back();
    set_type(work.expr, generic_result(inference, callee.result, poisoned));
    suspended_.insert_or_assign(
        work.expr.index, Suspended{.inference = std::move(inference),
                                   .callee = callee,
                                   .arguments = arguments,
                                   .expected = work.expected.value_or(of(TypeKind::handed_off))});
}

// A parameter that is written as a view has its elements matched already, so here the view that the
// argument forms is only recorded.
void Walker::conclude(const ExprWork& use, const Callee& callee, Inference& inference,
                      std::span<const ExprId> arguments, std::vector<Filling>& parts) {
    const Context& context = context_;
    const GenericSignature& signature = inference.signature;
    const auto is_error = [this](TypeRef type) { return kind_of(type) == TypeKind::error; };
    bool poisoned = use.expected && is_error(*use.expected);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        poisoned = poisoned || (signature.generic[at] && is_error(given_by(arguments[at])));
    }
    close_unfixed(use, arguments, inference);
    for (std::size_t at = 0; at < arguments.size(); ++at) {
        const ExprId argument = arguments[at];
        const ViewSite site = parameter_site(callee.modes, at);
        if (!signature.generic[at]) {
            require_at(argument, parameter_type(inference, callee.params[at]), site,
                       span_of(argument), kTypeMismatch);
        } else if (may_form(site, kind_of(callee.params[at]))) {
            const Unbound unbound =
                inference.unbound == Unbound::failed ? Unbound::failed : Unbound::kept;
            form_view(argument, substitute(inference, callee.params[at], unbound), site);
        }
    }
    // An argument that is reported does not have them compared again.
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    if (!inference.mismatched && (!solution || solution->get().mismatched.empty())) {
        agree_arguments(callee, signature, arguments);
    }
    retype(use.expr, generic_result(inference, callee.result, poisoned));
    const std::optional<GenericUse> recorded = record_use(use.expr, inference);
    // What is wrong is reported already where there is a report, so nothing more is compared.
    const bool quiet = context.reports.size() != inference.reports;
    if (recorded && !quiet && !poisoned) {
        (void)check_use(context_.get(), body_.module, span_of(use.expr), *recorded,
                        owner_is_given(use, inference, *recorded), Placement::other);
    }
    const bool waiting = !suspended_.empty() || !unnamed_.empty();
    for (std::size_t at = arguments.size(); at-- > 0;) {
        const std::optional<ExprInfo>& info = tables().expressions[arguments[at].index];
        const bool holed =
            info && (type_table().has_handed_off(info->type) ||
                     (info->converted && type_table().has_handed_off(*info->converted)));
        if (holed || waiting) {
            parts.push_back(Filling{.expr = arguments[at],
                                    .target = parameter_type(inference, callee.params[at]),
                                    .site = parameter_site(callee.modes, at),
                                    .check = holed,
                                    .quiet = quiet});
        }
    }
}

// The type that is now expected of it may bind what nothing else did.
void Walker::resume_use(Suspended& use, const Filling& part, std::vector<Filling>& parts) {
    Inference& inference = use.inference;
    const GenericSignature& signature = inference.signature;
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
               !unify(inference, use.callee.result, part.target, Side::result)) {
        inference.incomplete = true;  // whoever expects the type reports that it is not one of it
    }
    conclude(ExprWork{.expr = part.expr, .step = 0, .expected = wanted, .site = part.site},
             use.callee, inference, use.arguments, parts);
    // The callee of a case has the type of the case.
    const std::optional<Target>& target = tables().targets[part.expr.index];
    if (const auto* call = std::get_if<Call>(&syntax().expr(part.expr).data);
        call != nullptr && target && target->kind == TargetKind::enum_case) {
        set_callee_type(call->callee, type_of(part.expr));
    } else if (const auto found = tables().paths.find(part.expr.index);
               found != tables().paths.end()) {
        found->second.back().type = type_of(part.expr);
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
    inferences_.push_back(Inference{.signature = signature,
                                    .arranged = true,
                                    .state = bindings_.filled(parameters_of(signature), 0)});
    const Context& context = context_;
    inferences_.back().reports = context.reports.size();
    inferences_.back().records = context.written.expressions.size();
    solve(work, {}, inferences_.back(), calls_.back());
    finish_generic_call(work, {});
}

// What nothing fixes is deferred where the type that is expected of the use, or an argument with a
// type of its own, is deferred: the end of the use reports what is still open then. A test and a
// catch expect a Result of any error, which fixes nothing and defers nothing.
void Walker::close_unfixed(const ExprWork& work, std::span<const ExprId> arguments,
                           Inference& inference) {
    const GenericSignature& signature = inference.signature;
    const std::uint32_t error = element_of(Bound{.type = of(TypeKind::error), .tentative = false});
    // What a receiver gives is not for the use to fix.
    ArrayRef wanted = bindings_.filled(parameters_of(signature), error);
    if (inference.receiver) {
        wanted =
            bindings_.restrict(wanted, mentions(signature, part_of(signature.declared)).positions);
    }

    bool deferred = may_be_solved(work.expected);
    for (std::size_t at = 0; at < arguments.size() && !deferred; ++at) {
        deferred = signature.generic[at] && synthesizes(arguments[at]) &&
                   type_table().has_handed_off(given_by(arguments[at]));
    }

    const ArrayRef held =
        inference.receiver ? bindings_.restrict(inference.state, wanted) : inference.state;
    const std::size_t counted = deferred ? bindings_.node(held).nonzero : tally(held).fixed;
    if (counted >= bindings_.node(wanted).nonzero) {
        return;
    }
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    const bool refused =
        inference.mismatched || inference.incomplete ||
        (solution && (!solution->get().mismatched.empty() || solution->get().expected_refused));
    if (!refused) {
        report_unfixed(work, signature, held, wanted, deferred);
    }
    inference.unbound = Unbound::failed;
    // What an argument left open or unsolved, and nothing else fixed, is error too. Only what is
    // bound is looked at.
    if (!deferred && tally(held).fixed < bindings_.node(held).nonzero) {
        inference.state =
            bindings_
                .merge(inference.state, bindings_.restrict(wanted, inference.state), closing_,
                       [this](std::uint32_t bound, std::uint32_t added) {
                           const Bound& old = bounds_[bound - 1];
                           if (is_fixed(old)) {
                               return Combined{.element = bound, .fits = true};
                           }
                           // Its other parts stay, so that what is filled from it has none open.
                           if (type_table().has_handed_off(old.type)) {
                               const Bound made{.type = type_table().closed(old.type),
                                                .tentative = false};
                               return Combined{.element = element_of(made), .fits = true};
                           }
                           return Combined{.element = added, .fits = true};
                       })
                .array;
    }
}

void Walker::report_unfixed(const ExprWork& work, const GenericSignature& signature, ArrayRef held,
                            ArrayRef wanted, bool deferred) {
    const std::size_t position = first_unfixed(held, wanted, deferred);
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

std::size_t Walker::first_unfixed(ArrayRef held, ArrayRef wanted, bool deferred) {
    const auto counted = [this, deferred](ArrayRef part) -> std::size_t {
        return deferred ? bindings_.node(part).nonzero : tally(part).fixed;
    };
    std::size_t before = 0;
    while (bindings_.node(wanted).height > 0) {
        std::size_t at = 0;
        ArrayRef one{.index = bindings_.node(held).items.front()};
        ArrayRef other{.index = bindings_.node(wanted).items.front()};
        while (counted(one) >= bindings_.node(other).nonzero) {
            before += bindings_.node(other).size;
            ++at;
            one = ArrayRef{.index = bindings_.node(held).items.at(at)};
            other = ArrayRef{.index = bindings_.node(wanted).items.at(at)};
        }
        held = one;
        wanted = other;
    }
    std::size_t at = 0;
    while (true) {
        const std::uint32_t bound = bindings_.node(held).items.at(at);
        const bool found = bound == 0 || (!deferred && !is_fixed(bounds_[bound - 1]));
        if (bindings_.node(wanted).items.at(at) != 0 && found) {
            return before + at;
        }
        ++at;
    }
}

// What nothing has bound is handed off. The type arguments of the owner are those of the receiver
// where there is one. Else they are written by the signature of the owner, whose positions are the
// first of the state: what is made for them is then shared by every method of the struct.
std::optional<GenericUse> Walker::record_use(ExprId at, const Inference& inference) {
    const GenericSignature& signature = inference.signature;
    ListRef type_arguments = signature.declared_owner;
    if (inference.constrained) {
        // Through a constraint, the one receiver type: the instance step finds the method (S12).
        type_arguments = type_table().list(std::array{*inference.constrained});
    } else if (inference.receiver) {
        type_arguments = *inference.receiver;
    } else if (signature.owner) {
        const Inference of_owner{.signature = *signature.owner,
                                 .state =
                                     bindings_.resized(inference.state, signature.owner_count)};
        type_arguments = substitute(of_owner, type_arguments, inference.unbound);
    }
    const GenericUse use{.declaration = signature.of_type && signature.owner
                                            ? signature.owner->get().symbol
                                            : signature.symbol,
                         .type_arguments = type_arguments,
                         .arguments = substitute(inference, signature.declared, inference.unbound)};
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
// mistake is reported already. A parameter that nothing fixed makes its own part error, and the
// rest of the type is what the others fix.
TypeRef Walker::generic_result(Inference& inference, TypeRef declared, bool poisoned) {
    if (!type_table().mentions_generic(declared)) {
        return declared;
    }
    const GenericSignature& signature = inference.signature;
    const std::optional<std::reference_wrapper<Solution>>& solution = inference.solution;
    const bool refused = inference.mismatched || (solution && !solution->get().mismatched.empty());
    if (signature.in_result && refused) {
        return of(TypeKind::error);
    }
    return poisoned ? instantiated(inference, declared)
                    : substitute(inference, declared, inference.unbound);
}

void Walker::fill(std::vector<Filling>& parts) {
    while (!parts.empty()) {
        const Filling part = parts.back();
        parts.pop_back();
        if (unnamed_.erase(part.expr.index) != 0) {
            type_again(part);
        } else if (const auto use = suspended_.extract(part.expr.index)) {
            resume_use(use.mapped(), part, parts);
            check_filled(part);
        } else if (concluded_.contains(part.expr.index)) {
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
    if (kind != TypeKind::view && kind != TypeKind::view_mut && kind != TypeKind::buffer) {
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
            add_part(parts, part, holed, arm.body, type, part.site);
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
        if (const auto found = tables().paths.find(part.expr.index);
            holed && found != tables().paths.end()) {
            found->second.back().type = type;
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
        !catches_.contains(part.expr.index)) {
        add_part(parts, part, holed, caught.handler, type, part.site);
    }
}

// A range has the elements of its base, and an index gives one of them.
void Walker::fill_indexed(const Filling& part, const Index& index, TypeRef type, bool holed,
                          std::vector<Filling>& parts) {
    const TypeKind kind = kind_of(type);
    const TypeRef base = type_of(index.base);
    const bool ranged = kind == TypeKind::array || kind == TypeKind::view ||
                        kind == TypeKind::view_mut || kind == TypeKind::buffer;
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
        parts.push_back(Filling{.expr = arguments[at],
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
        tables().targets[expr.index].reset();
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
            for (const ExprId argument : syntax().list(call->args)) {
                parts.push_back(Filling{.expr = argument, .target = of(TypeKind::error)});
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
    if (!catches_.empty() && retype_catches(work)) {
        return;
    }
    if (suspended_.empty() && unnamed_.empty()) {
        concluded_.clear();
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
    const std::uint32_t index = suspended_.empty() ? *unnamed_.begin() : suspended_.begin()->first;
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
                close(*info->converted);
            }
        }
        if (const auto path = records.paths.find(expr.index); path != records.paths.end()) {
            for (SegmentInfo& segment : path->second) {
                close(segment.type);
            }
        }
        if (const auto use = records.generic_uses.find(expr.index);
            use != records.generic_uses.end()) {
            close_list(use->second.type_arguments);
            close_list(use->second.arguments);
        }
    }
}

}  // namespace nex::analysis::detail
