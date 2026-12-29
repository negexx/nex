// The binding states of the uses of generic declarations: how they are made, what a use binds and
// what it leaves unfixed.
#include "analysis/bindings.hpp"

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/signatures.hpp"
#include "analysis/work.hpp"
#include "names/resolution.hpp"
#include "support/compact_optional.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

// What unify matches first. A view that is formed where the whole argument or the whole result
// stands: the elements are matched. An argument forms one only at a site of a view.
[[nodiscard]] std::pair<TypeRef, TypeRef> match_start(TypeTable& types, TypeRef pattern,
                                                      TypeRef value, Side side, ViewSite site) {
    if (side == Side::argument) {
        if (may_form(site, types.get(pattern).kind)) {
            if (const auto elements = view_elements(types, value, pattern)) {
                return {elements->second, elements->first};
            }
        }
    } else {
        // The pattern is what the call gives here, and the value what is expected of it.
        const TypeRef given = pattern;
        const TypeRef expected = value;
        if (const auto elements = view_elements(types, given, expected)) {
            return *elements;
        }
    }
    return {pattern, value};
}

// A tally in one word, as there is one for each node of a state. A file is under 4 GiB and each
// parameter takes more than 2 bytes of it, so a signature has fewer than 2 to the 31 minus 1: no
// count is lost, and no word is that of an empty CompactOptional.
[[nodiscard]] constexpr std::uint32_t packed(const Tally& tally) noexcept {
    return (tally.fixed << 1U) | (tally.failed ? 1U : 0U);
}

[[nodiscard]] constexpr Tally unpacked(std::uint32_t word) noexcept {
    return Tally{.fixed = word >> 1U, .failed = (word & 1U) != 0};
}

}  // namespace

BindingEngine::BindingEngine(Context& context, Signatures& signatures)
    : types_{context.result.types}, signatures_{signatures} {}

ArrayRef BindingEngine::state_of(ListRef arguments) {
    if (const auto made = states_.find(arguments); made != states_.end()) {
        return made->second;
    }
    std::vector<ListRef> stack;
    stack.reserve(2 * kFanout);
    stack.push_back(arguments);
    while (!stack.empty()) {
        const ListRef list = stack.back();
        if (states_.contains(list)) {
            stack.pop_back();
            continue;
        }
        const ListNode node = types().list_node(list);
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

ArrayRef BindingEngine::empty_state(const GenericSignature& signature) {
    return bindings_.filled(parameters_of(signature), 0);
}

ArrayRef BindingEngine::receiver_state(const GenericSignature& signature, TypeRef receiver) {
    const std::size_t all = parameters_of(signature);
    if (types().arity(receiver) != signature.owner_count) {
        return empty_state(signature);  // no instance of the owner
    }
    return bindings_.resized(state_of(types().get(receiver).arguments), all);
}

std::optional<ArrayRef> BindingEngine::instance_state(const GenericSignature& signature,
                                                      const Instance& instance) {
    const std::size_t given = types().list_node(instance.type_arguments).size;
    const std::size_t own = types().list_node(instance.arguments).size;
    if (!signature.owner) {
        // A struct or an enum has its parameters as those of an owner, and a function its own.
        if (signature.owner_count > 0) {
            return given == signature.owner_count && own == 0
                       ? std::optional{state_of(instance.type_arguments)}
                       : std::nullopt;
        }
        return given == 0 && own == signature.own.size()
                   ? std::optional{state_of(instance.arguments)}
                   : std::nullopt;
    }
    if (given != signature.owner_count || own != signature.own.size()) {
        return std::nullopt;
    }
    ArrayRef state = bindings_.resized(state_of(instance.type_arguments), parameters_of(signature));
    for (std::size_t at = 0; at < own; ++at) {
        const Bound bound{.type = types().element(instance.arguments, at), .tentative = false};
        state = bindings_.set(state, signature.owner_count + at, element_of(bound));
    }
    return state;
}

std::optional<Bindings> BindingEngine::of_instance(TypeRef instance) {
    const std::optional<names::SymbolId> symbol = types().get(instance).symbol;
    const auto signature = symbol ? signatures_.get().of_nominal(*symbol) : std::nullopt;
    if (!signature) {
        return std::nullopt;
    }
    return Bindings{.signature = *signature, .state = receiver_state(signature->get(), instance)};
}

TypeRef BindingEngine::instantiated(const Bindings& from, TypeRef declared) {
    if (!types().mentions_generic(declared)) {
        return declared;
    }
    const ArrayRef relevant =
        bindings_.restrict(from.state, mentions(from.signature, part_of(declared)).positions);
    const bool unfixed =
        from.unbound == Unbound::failed &&
        bindings_.node(relevant).nonzero <
            bindings_.node(mentions(from.signature, part_of(declared)).positions).nonzero;
    return unfixed || tally(relevant).failed ? types().of(TypeKind::error)
                                             : substitute(from, declared, from.unbound);
}

std::uint32_t BindingEngine::element_of(Bound bound) {
    const auto next = static_cast<std::uint32_t>(bounds_.size() + 1);
    const auto [at, added] = bound_numbers_.try_emplace(bound, next);
    if (added) {
        bounds_.push_back(bound);
    }
    return at->second;
}

// A node is made after its children, but not all nodes are states, so only those of a state are
// looked at.
Tally BindingEngine::tally(ArrayRef state) {
    if (state.index < tallies_.size() && tallies_[state.index]) {
        return unpacked(*tallies_[state.index]);
    }
    std::vector<ArrayRef> stack;
    stack.reserve(2 * kFanout);
    stack.push_back(state);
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
            } else if (tallies_[item]) {
                const Tally child = unpacked(*tallies_[item]);
                found.fixed += child.fixed;
                found.failed = found.failed || child.failed;
            } else {
                stack.push_back(ArrayRef{.index = item});
                waits = true;
            }
        }
        if (!waits) {
            tallies_[at.index] = packed(found);
            stack.pop_back();
        }
    }
    return unpacked(tallies_[state.index].value_or(0));
}

bool BindingEngine::is_fixed(const Bound& bound) const noexcept {
    return !types().has_handed_off(bound.type) && !is_open(types(), bound.type);
}

// An argument replaces what the expected result alone gave, and anything known replaces error and
// handed_off.
Combined BindingEngine::combine(std::uint32_t bound, std::uint32_t added, Side side) {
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
        (!from_result && is_open(types(), old.type)) ||
        (from_result && kind_of(old.type) == TypeKind::handed_off &&
         kind_of(value.type) == TypeKind::error)) {
        return Combined{.element = added, .fits = true};
    }
    const bool holed = types().has_handed_off(old.type);
    if (is_unknown(kind_of(value.type)) || (from_result && !holed)) {
        return Combined{.element = bound, .fits = true};
    }
    const bool fits = types().compatible(value.type, old.type);
    // The expected result only says what is not solved yet.
    if (from_result) {
        if (!fits) {
            return Combined{.element = bound, .fits = true};
        }
        const Bound made{.type = types().solved(old.type, value.type), .tentative = old.tentative};
        return Combined{.element = element_of(made), .fits = true};
    }
    // The bound of those that fit knows each length and each part that one of them knows.
    TypeRef joined = fits ? types().with_lengths(old.type, value.type) : old.type;
    if (fits && holed) {
        joined = types().filled(joined, value.type);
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

bool BindingEngine::bind(Bindings& into, TypeRef parameter, TypeRef value, Side side) {
    const std::size_t position = position_of(into.signature, parameter);
    const std::uint32_t bound = bindings_.at(into.state, position);
    const std::uint32_t added = element_of(Bound{.type = value, .tentative = side == Side::result});
    const Combined made = combine(bound, added, side);
    if (made.element != bound) {
        into.state = bindings_.set(into.state, position, made.element);
    }
    return made.fits;
}

bool BindingEngine::bind_mentioned(Bindings& into, TypeRef wanted, TypeRef value, Side side) {
    bool fits = true;
    for (const TypeRef part : signatures_.get().mentioned(wanted)) {
        if (is_own(into.signature, part)) {
            fits = bind(into, part, value, side) && fits;
        }
    }
    return fits;
}

bool BindingEngine::unify(Bindings& into, TypeRef pattern, TypeRef value, Side side,
                          ViewSite site) {
    const auto [wanted, found] = match_start(types(), pattern, value, side, site);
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

bool BindingEngine::unify_leaves(Bindings& into, TypeRef pattern, TypeRef value, Side side) {
    const GenericSignature& signature = into.signature;
    std::vector<std::pair<TypeRef, TypeRef>> stack{{pattern, value}};
    std::set<std::pair<TypeRef, TypeRef>> seen;
    bool fits = true;
    while (!stack.empty()) {
        const auto [wanted, found] = stack.back();
        stack.pop_back();
        // A type with no generic parameter binds nothing against itself and fits.
        if ((wanted == found && !types().mentions_generic(wanted)) ||
            !seen.emplace(wanted, found).second) {
            continue;
        }
        if (is_own(signature, wanted)) {
            fits = bind(into, wanted, found, side) && fits;
            continue;
        }
        const TypeData& expected = types().get(wanted);
        const TypeData& actual = types().get(found);
        if (is_unknown(actual.kind)) {
            fits = bind_mentioned(into, wanted, found, side) && fits;
            continue;
        }
        if (expected.kind != actual.kind || expected.symbol != actual.symbol ||
            (expected.length != actual.length && actual.length && !expected.open_length) ||
            types().arity(wanted) != types().arity(found)) {
            fits = fits && is_unknown(expected.kind);
            continue;
        }
        const std::vector<TypeRef> parts = types().arguments(wanted);
        const std::vector<TypeRef> against = types().arguments(found);
        for (const auto& [part, with] : std::views::zip(parts, against)) {
            stack.emplace_back(part, with);
        }
    }
    return fits;
}

bool BindingEngine::unify_argument(Bindings& into, TypeRef parameter, TypeRef value,
                                   ViewSite site) {
    const GenericSignature& signature = into.signature;
    const auto [found, added] =
        matched_.try_emplace({signature.symbol, into.state, parameter, value, site});
    if (added) {
        const bool fits = unify(into, parameter, value, Side::argument, site);
        found->second = Matched{.state = into.state, .fits = fits};
    }
    into.state = found->second.state;
    return found->second.fits;
}

Asked BindingEngine::asked(const Bindings& from, TypeRef parameter) {
    const GenericSignature& signature = from.signature;
    const auto [found, added] = asked_.try_emplace({signature.symbol, from.state, parameter});
    if (added) {
        // Whether every parameter that the type mentions is bound.
        const ArrayRef positions = mentions(signature, part_of(parameter)).positions;
        const ArrayRef bound = bindings_.restrict(from.state, positions);
        const bool fixed = bindings_.node(bound).nonzero == bindings_.node(positions).nonzero;
        // An array of any length is asked for only where arrays and views lead to it.
        TypeRef type = substitute(from, parameter, Unbound::hinted);
        const bool misplaced = types().openness(type) == Openness::mixed;
        if (misplaced) {
            type = substitute(from, parameter, Unbound::handed_off);
        }
        found->second = Asked{.fixed = fixed && !misplaced, .type = type};
    }
    return found->second;
}

ListRef BindingEngine::owner_arguments(const Bindings& from) {
    const GenericSignature& signature = from.signature;
    if (!signature.owner) {
        return signature.declared_owner;
    }
    const Bindings of_owner{.signature = *signature.owner,
                            .state = bindings_.resized(from.state, signature.owner_count)};
    return substitute(of_owner, signature.declared_owner, from.unbound);
}

BindingEngine::Needed BindingEngine::needed(const Bindings& from, bool owner_given) {
    const GenericSignature& signature = from.signature;
    const std::uint32_t error =
        element_of(Bound{.type = types().of(TypeKind::error), .tentative = false});
    const ArrayRef all = bindings_.filled(parameters_of(signature), error);
    if (!owner_given) {
        return Needed{.wanted = all, .held = from.state};
    }
    const ArrayRef own =
        bindings_.restrict(all, mentions(signature, part_of(signature.declared)).positions);
    return Needed{.wanted = own, .held = bindings_.restrict(from.state, own)};
}

std::size_t BindingEngine::fixed_in(ArrayRef held, bool deferred) {
    return deferred ? bindings_.node(held).nonzero : tally(held).fixed;
}

// Down the path to the first position that is wanted and not fixed. O(kFanout * height).
std::optional<std::size_t> BindingEngine::first_unfixed(const Bindings& from, bool owner_given,
                                                        bool deferred) {
    auto [wanted, held] = needed(from, owner_given);
    if (fixed_in(held, deferred) >= bindings_.node(wanted).nonzero) {
        return std::nullopt;
    }
    std::size_t before = 0;
    while (bindings_.node(wanted).height > 0) {
        std::size_t at = 0;
        ArrayRef one{.index = bindings_.node(held).items.front()};
        ArrayRef other{.index = bindings_.node(wanted).items.front()};
        while (fixed_in(one, deferred) >= bindings_.node(other).nonzero) {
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
        const std::optional<Bound> bound = bound_of(bindings_.node(held).items.at(at));
        const bool unfixed = !bound || (!deferred && !is_fixed(*bound));
        if (bindings_.node(wanted).items.at(at) != 0 && unfixed) {
            return before + at;
        }
        ++at;
    }
}

// What nothing has bound stays out of the state, and is written as failed.
void BindingEngine::close_unfixed(Bindings& into, bool owner_given, bool deferred) {
    into.unbound = Unbound::failed;
    const auto [wanted, held] = needed(into, owner_given);
    if (deferred || tally(held).fixed >= bindings_.node(held).nonzero) {
        return;
    }
    // What an argument left open or unsolved, and nothing else fixed, is error too. Only what is
    // bound is looked at.
    into.state =
        bindings_
            .merge(into.state, bindings_.restrict(wanted, into.state), closing_,
                   [this](std::uint32_t bound, std::uint32_t added) {
                       const Bound old = bounds_[bound - 1];
                       if (is_fixed(old)) {
                           return Combined{.element = bound, .fits = true};
                       }
                       // Its other parts stay, so that what is filled from it has none open.
                       if (types().has_handed_off(old.type)) {
                           const Bound made{.type = types().closed(old.type), .tentative = false};
                           return Combined{.element = element_of(made), .fits = true};
                       }
                       return Combined{.element = added, .fits = true};
                   })
            .array;
}

}  // namespace nex::analysis::detail
