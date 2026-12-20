// The walks of inference over the parts of types, which are types and the nodes of their argument
// lists. What is found for a part is kept, so instances that share parts cost once. A walk keeps
// its own stack: nothing recurses.
#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/walker.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

// What tells apart the keys of a memo beside their parts: whether the callee is substituted, which
// of the parts are lists, and the value of the enum that the memo is by.
[[nodiscard]] constexpr std::uint32_t flags_of(bool substituted, bool first_list, bool second_list,
                                               std::uint32_t rest) noexcept {
    return static_cast<std::uint32_t>(substituted) |
           (static_cast<std::uint32_t>(first_list) << 1U) |
           (static_cast<std::uint32_t>(second_list) << 2U) | (rest << 3U);
}

// The keys of the two memos.
[[nodiscard]] std::array<std::uint32_t, 4> fragment_key(const Inference& into, const PartPair& pair,
                                                        Side side) {
    const std::uint32_t flags =
        flags_of(into.substituted, pair.wanted.list, pair.found.list, std::to_underlying(side));
    return {into.signature.get().symbol.index, flags, pair.wanted.index, pair.found.index};
}

[[nodiscard]] std::array<std::uint32_t, 4> substitution_key(const Substitution& by,
                                                            const BoundPart& item) {
    const std::uint32_t flags =
        flags_of(by.from.get().substituted, item.part.list, false, std::to_underlying(by.unbound));
    return {by.from.get().signature.get().symbol.index, flags, item.part.index, item.bound.index};
}

}  // namespace

bool Walker::mentions_generic(Part part) const noexcept {
    return part.list ? type_table().mentions_generic(ListRef{.index = part.index})
                     : type_table().mentions_generic(TypeRef{.index = part.index});
}

std::optional<Mentions> Walker::known_mentions(const GenericSignature& signature, Part part) {
    if (!mentions_generic(part)) {
        return Mentions{.positions = bindings_.filled(signature.own.size(), 0), .linear = true};
    }
    const auto found = mentions_.find({signature.symbol, part});
    return found == mentions_.end() ? std::nullopt : std::optional{found->second};
}

std::optional<Mentions> Walker::type_mentions(const GenericSignature& signature, TypeRef type,
                                              std::vector<Part>& waiting) {
    const TypeData& data = data_of(type);
    if (data.kind == TypeKind::generic_param) {
        const ArrayRef none = bindings_.filled(signature.own.size(), 0);
        return Mentions{.positions = is_own(signature, type)
                                         ? bindings_.set(none, position_of(signature, type), 1)
                                         : none,
                        .linear = true};
    }
    const Part list = part_of(data.arguments);
    const std::optional<Mentions> found = known_mentions(signature, list);
    if (!found) {
        waiting.push_back(list);
    }
    return found;
}

// A list mentions what its items do, and names a parameter twice where one item does or two
// mention the same one.
std::optional<Mentions> Walker::list_mentions(const GenericSignature& signature, ListRef list,
                                              std::vector<Part>& waiting) {
    const ListNode node = type_table().list_node(list);
    std::array<ArrayRef, kFanout> items{};
    std::size_t count = 0;
    std::size_t named = 0;  // the parameters of the items, each as often as an item has it
    bool linear = true;
    bool waits = false;
    for (std::size_t item = 0; item < node.count; ++item) {
        const Part under = part_at(node, item);
        if (const std::optional<Mentions> found = known_mentions(signature, under)) {
            std::span{items}[count++] = found->positions;
            named += bindings_.node(found->positions).nonzero;
            linear = linear && found->linear;
        } else {
            waiting.push_back(under);
            waits = true;
        }
    }
    if (waits) {
        return std::nullopt;
    }
    const ArrayRef positions = bindings_.merge(std::span{items}.first(count),
                                               [](std::uint32_t, std::uint32_t) { return 1U; });
    return Mentions{.positions = positions,
                    .linear = linear && bindings_.node(positions).nonzero == named};
}

Mentions Walker::mentions(const GenericSignature& signature, Part part) {
    // Most parts that are asked about are known.
    if (const std::optional<Mentions> found = known_mentions(signature, part)) {
        return *found;
    }
    std::vector<Part> stack{part};
    while (!stack.empty()) {
        const Part at = stack.back();
        if (known_mentions(signature, at)) {
            stack.pop_back();
            continue;
        }
        const std::optional<Mentions> made =
            at.list ? list_mentions(signature, ListRef{.index = at.index}, stack)
                    : type_mentions(signature, TypeRef{.index = at.index}, stack);
        if (made) {
            mentions_.emplace(std::pair{signature.symbol, at}, *made);
            stack.pop_back();
        }
    }
    return known_mentions(signature, part).value_or(Mentions{});
}

std::optional<Fragment> Walker::type_fragment(const Inference& into, TypeRef pattern, TypeRef value,
                                              Side side) {
    const GenericSignature& signature = into.signature;
    const ArrayRef none = bindings_.filled(signature.own.size(), 0);
    const auto bound = [this, side](TypeRef type) {
        return element_of(Bound{.type = type, .tentative = side == Side::result});
    };
    if (is_own(signature, pattern)) {
        return Fragment{.bound = bindings_.set(none, position_of(signature, pattern), bound(value)),
                        .fits = true};
    }
    const TypeData& expected = data_of(pattern);
    // A parameter of the receiver's type, which is not substituted here.
    if (expected.kind == TypeKind::generic_param && into.substituted) {
        return Fragment{.bound = none, .fits = true};
    }
    const TypeData& actual = data_of(value);
    if (is_unknown(actual.kind)) {
        // Every parameter that the pattern mentions is bound to what is not known.
        const ArrayRef positions = mentions(signature, part_of(pattern)).positions;
        const ArrayRef all = bindings_.filled(signature.own.size(), bound(value));
        return Fragment{.bound = bindings_.restrict(all, positions), .fits = true};
    }
    if (expected.kind != actual.kind || expected.symbol != actual.symbol ||
        (expected.length != actual.length && actual.length && !expected.open_length) ||
        type_table().arity(pattern) != type_table().arity(value)) {
        return Fragment{.bound = none, .fits = is_unknown(expected.kind)};
    }
    if (expected.arguments == ListRef{}) {
        return Fragment{.bound = none, .fits = true};
    }
    return std::nullopt;
}

// What a pair gives where no walk is needed for it: a part with no generic parameter binds
// nothing against itself and fits, and a pair that has been matched is not matched again.
std::optional<Fragment> Walker::known_fragment(const Inference& into, const PartPair& pair,
                                               Side side) {
    if (pair.wanted == pair.found && !mentions_generic(pair.wanted)) {
        const GenericSignature& signature = into.signature;
        return Fragment{.bound = bindings_.filled(signature.own.size(), 0), .fits = true};
    }
    return fragments_.find(fragment_key(into, pair, side));
}

// Two types that are matched by their arguments give what their lists do.
std::optional<Fragment> Walker::pair_fragment(const Inference& into, const PartPair& pair,
                                              Side side, std::vector<PartPair>& waiting) {
    const TypeRef wanted{.index = pair.wanted.index};
    const TypeRef found{.index = pair.found.index};
    std::optional<Fragment> made = type_fragment(into, wanted, found, side);
    if (!made) {
        const PartPair lists{.wanted = part_of(data_of(wanted).arguments),
                             .found = part_of(data_of(found).arguments)};
        made = known_fragment(into, lists, side);
        if (!made) {
            waiting.push_back(lists);
        }
    }
    return made;
}

// Two lists, of one shape, give what their items do together: each parameter is named once, so no
// two items bind one.
std::optional<Fragment> Walker::list_fragment(const Inference& into, const PartPair& pair,
                                              Side side, std::vector<PartPair>& waiting) {
    const TypeTable& types = type_table();
    const ListNode wanted = types.list_node(ListRef{.index = pair.wanted.index});
    const ListNode found = types.list_node(ListRef{.index = pair.found.index});
    std::array<ArrayRef, kFanout> items{};
    std::size_t count = 0;
    bool fits = true;
    bool waits = false;
    for (std::size_t at = 0; at < wanted.count; ++at) {
        const PartPair next{.wanted = part_at(wanted, at), .found = part_at(found, at)};
        if (const std::optional<Fragment> under = known_fragment(into, next, side)) {
            std::span{items}[count++] = under->bound;
            fits = fits && under->fits;
        } else {
            waiting.push_back(next);
            waits = true;
        }
    }
    if (waits) {
        return std::nullopt;
    }
    const ArrayRef bound =
        bindings_.merge(std::span{items}.first(count),
                        [](std::uint32_t first, std::uint32_t /*second*/) { return first; });
    return Fragment{.bound = bound, .fits = fits};
}

Fragment Walker::fragment(const Inference& into, TypeRef pattern, TypeRef value, Side side) {
    const PartPair root{.wanted = part_of(pattern), .found = part_of(value)};
    std::vector<PartPair> stack{root};
    while (!stack.empty()) {
        const PartPair pair = stack.back();
        if (known_fragment(into, pair, side)) {
            stack.pop_back();
            continue;
        }
        const std::optional<Fragment> made = pair.wanted.list
                                                 ? list_fragment(into, pair, side, stack)
                                                 : pair_fragment(into, pair, side, stack);
        if (made) {
            fragments_.insert(fragment_key(into, pair, side), *made);
            stack.pop_back();
        }
    }
    return known_fragment(into, root, side).value_or(Fragment{});
}

const std::vector<ArrayRef>& Walker::item_positions(const GenericSignature& signature,
                                                    ListRef list) {
    const auto [at, added] = item_positions_.try_emplace({signature.symbol, list});
    if (added) {
        const ListNode node = type_table().list_node(list);
        for (std::size_t item = 0; item < node.count; ++item) {
            at->second.push_back(mentions(signature, part_at(node, item)).positions);
        }
    }
    return at->second;
}

TypeRef Walker::substituted_parameter(const Inference& from, TypeRef parameter, ArrayRef bound,
                                      Unbound unbound) {
    const GenericSignature& signature = from.signature;
    const bool own = is_own(signature, parameter);
    const std::optional<Bound> to =
        own ? bound_of(bindings_.at(bound, position_of(signature, parameter))) : std::nullopt;
    if (to && (unbound == Unbound::hinted || !is_open(to->type))) {
        return to->type;
    }
    const bool hand_off = own ? unbound != Unbound::kept : from.substituted;
    return hand_off ? of(TypeKind::handed_off) : parameter;
}

bool Walker::is_parameter(Part part) const noexcept {
    return !part.list && kind_of(TypeRef{.index = part.index}) == TypeKind::generic_param;
}

BoundPart Walker::bound_under(const Substitution& by, Part part, ArrayRef bound) {
    if (is_parameter(part) || !mentions_generic(part)) {
        return BoundPart{.part = part, .bound = bound};
    }
    return BoundPart{
        .part = part,
        .bound = bindings_.restrict(bound, mentions(by.from.get().signature, part).positions)};
}

std::optional<std::uint32_t> Walker::known_substitution(const Substitution& by,
                                                        const BoundPart& item) {
    if (!mentions_generic(item.part)) {
        return item.part.index;
    }
    if (is_parameter(item.part)) {
        return substituted_parameter(by.from, TypeRef{.index = item.part.index}, item.bound,
                                     by.unbound)
            .index;
    }
    return substitutions_.find(substitution_key(by, item));
}

std::optional<std::uint32_t> Walker::substitute_type(const Substitution& by, const BoundPart& item,
                                                     std::vector<BoundPart>& waiting) {
    TypeData data = data_of(TypeRef{.index = item.part.index});
    const BoundPart list = bound_under(by, part_of(data.arguments), item.bound);
    const std::optional<std::uint32_t> made = known_substitution(by, list);
    if (!made) {
        waiting.push_back(list);
        return std::nullopt;
    }
    data.arguments = ListRef{.index = *made};
    return type_table().intern(data).index;
}

bool Walker::binds_nothing(const Substitution& by, const BoundPart& item) const {
    if (!is_parameter(item.part)) {
        return bindings_.node(item.bound).nonzero == 0;
    }
    const GenericSignature& signature = by.from.get().signature;
    const TypeRef named{.index = item.part.index};
    return !is_own(signature, named) ||
           bindings_.at(item.bound, position_of(signature, named)) == 0;
}

std::optional<std::uint32_t> Walker::substitute_list(const Substitution& by, const BoundPart& item,
                                                     std::vector<BoundPart>& waiting) {
    TypeTable& types = type_table();
    // An item that binds nothing gives what it gives where the whole list binds nothing, which is
    // found once: a list with few bindings is walked only where they are.
    std::optional<ListNode> unchanged;
    if (bindings_.node(item.bound).nonzero != 0) {
        const BoundPart without{.part = item.part, .bound = by.none};
        const std::optional<std::uint32_t> made = known_substitution(by, without);
        if (!made) {
            waiting.push_back(without);
            return std::nullopt;
        }
        unchanged = types.list_node(ListRef{.index = *made});
    }
    const ListRef list{.index = item.part.index};
    const ListNode node = types.list_node(list);
    const std::vector<ArrayRef>& positions = item_positions(by.from.get().signature, list);
    std::array<std::uint32_t, kFanout> items = node.items;
    bool waits = false;
    for (std::size_t at = 0; at < node.count; ++at) {
        const Part part = part_at(node, at);
        if (!mentions_generic(part)) {
            continue;
        }
        const BoundPart next{.part = part,
                             .bound = is_parameter(part)
                                          ? item.bound
                                          : bindings_.restrict(item.bound, positions[at])};
        if (unchanged && binds_nothing(by, next)) {
            items.at(at) = unchanged->items.at(at);
        } else if (const std::optional<std::uint32_t> made = known_substitution(by, next)) {
            items.at(at) = *made;
        } else {
            waiting.push_back(next);
            waits = true;
        }
    }
    if (waits) {
        return std::nullopt;
    }
    return items == node.items ? item.part.index
                               : types.rebuilt(node, std::span{items}.first(node.count)).index;
}

TypeRef Walker::substitute(const Inference& from, TypeRef type, Unbound unbound) {
    return TypeRef{.index = substitute_part(from, part_of(type), unbound)};
}

ListRef Walker::substitute(const Inference& from, ListRef list, Unbound unbound) {
    return ListRef{.index = substitute_part(from, part_of(list), unbound)};
}

std::uint32_t Walker::substitute_part(const Inference& from, Part part, Unbound unbound) {
    const GenericSignature& signature = from.signature;
    const Substitution by{
        .from = from, .unbound = unbound, .none = bindings_.filled(signature.own.size(), 0)};
    const BoundPart root{
        .part = part, .bound = bindings_.restrict(from.state, mentions(signature, part).positions)};
    std::vector<BoundPart> stack{root};
    while (!stack.empty()) {
        const BoundPart item = stack.back();
        if (known_substitution(by, item)) {
            stack.pop_back();
            continue;
        }
        const std::optional<std::uint32_t> made =
            item.part.list ? substitute_list(by, item, stack) : substitute_type(by, item, stack);
        if (made) {
            substitutions_.insert(substitution_key(by, item), *made);
            stack.pop_back();
        }
    }
    return known_substitution(by, root).value_or(part.index);
}

}  // namespace nex::analysis::detail
