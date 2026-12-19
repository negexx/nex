// The walks of inference over the parts of types, which are types and the nodes of their argument
// lists. What is found for a part is kept, so instances that share parts cost once. A walk keeps
// its own stack: nothing recurses.
#include "analysis/analysis.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/walker.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>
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

}  // namespace

bool Walker::mentions_generic(Part part) const noexcept {
    return part.list ? type_table().mentions_generic(ListRef{.index = part.index})
                     : type_table().mentions_generic(TypeRef{.index = part.index});
}

// A list mentions what its items do, and names a parameter twice where one item does or two
// mention the same one.
Mentions Walker::mentions(const GenericSignature& signature, Part part) {
    // Most parts that are asked about are known.
    if (const auto found = mentions_.find({signature.symbol, part}); found != mentions_.end()) {
        return found->second;
    }
    const ArrayRef none = bindings_.filled(signature.own.size(), 0);
    // What is known of a part without a walk: that of a part with no generic parameter, and that
    // of one that has been looked at.
    const auto known = [this, &signature, none](Part at) -> std::optional<Mentions> {
        if (!mentions_generic(at)) {
            return Mentions{.positions = none, .linear = true};
        }
        const auto found = mentions_.find({signature.symbol, at});
        return found == mentions_.end() ? std::nullopt : std::optional{found->second};
    };
    std::vector<Part> stack{part};
    while (!stack.empty()) {
        const Part at = stack.back();
        if (known(at)) {
            stack.pop_back();
            continue;
        }
        std::optional<Mentions> made;
        if (!at.list) {
            const TypeRef type{.index = at.index};
            const TypeData& data = data_of(type);
            if (data.kind == TypeKind::generic_param) {
                made =
                    Mentions{.positions = is_own(signature, type)
                                              ? bindings_.set(none, position_of(signature, type), 1)
                                              : none,
                             .linear = true};
            } else if (made = known(part_of(data.arguments)); !made) {
                stack.push_back(part_of(data.arguments));
                continue;
            }
        } else {
            const ListNode node = type_table().list_node(ListRef{.index = at.index});
            std::vector<ArrayRef> items;
            std::size_t named = 0;  // the parameters of the items, each as often as an item has it
            bool linear = true;
            bool waits = false;
            for (std::size_t item = 0; item < node.count; ++item) {
                const Part under = part_at(node, item);
                if (const std::optional<Mentions> found = known(under)) {
                    items.push_back(found->positions);
                    named += bindings_.node(found->positions).nonzero;
                    linear = linear && found->linear;
                } else {
                    stack.push_back(under);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
            const ArrayRef positions =
                bindings_.merge(items, [](std::uint32_t, std::uint32_t) { return 1U; });
            made = Mentions{.positions = positions,
                            .linear = linear && bindings_.node(positions).nonzero == named};
        }
        mentions_.emplace(std::pair{signature.symbol, at}, *made);
        stack.pop_back();
    }
    return known(part).value_or(Mentions{.positions = none, .linear = true});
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

// Two types that are matched by their arguments give what their lists do, and two lists, of one
// shape, what their items do together: each parameter is named once, so no two items bind one.
Fragment Walker::fragment(const Inference& into, TypeRef pattern, TypeRef value, Side side) {
    struct Pair {
        Part wanted;
        Part found;
    };

    const GenericSignature& signature = into.signature;
    TypeTable& types = type_table();
    const ArrayRef none = bindings_.filled(signature.own.size(), 0);
    const auto key = [&signature, &into, side](const Pair& pair) {
        const std::uint32_t flags =
            flags_of(into.substituted, pair.wanted.list, pair.found.list, std::to_underlying(side));
        return std::array{signature.symbol.index, flags, pair.wanted.index, pair.found.index};
    };
    // What a pair gives where no walk is needed for it: a part with no generic parameter binds
    // nothing against itself and fits, and a pair that has been matched is not matched again.
    const auto known = [&](const Pair& pair) -> std::optional<Fragment> {
        if (pair.wanted == pair.found && !mentions_generic(pair.wanted)) {
            return Fragment{.bound = none, .fits = true};
        }
        return fragments_.find(key(pair));
    };

    const Pair root{.wanted = part_of(pattern), .found = part_of(value)};
    std::vector<Pair> stack{root};
    while (!stack.empty()) {
        const Pair pair = stack.back();
        if (known(pair)) {
            stack.pop_back();
            continue;
        }
        std::optional<Fragment> made;
        if (!pair.wanted.list) {
            const TypeRef wanted{.index = pair.wanted.index};
            const TypeRef found{.index = pair.found.index};
            made = type_fragment(into, wanted, found, side);
            if (!made) {
                const Pair lists{.wanted = part_of(data_of(wanted).arguments),
                                 .found = part_of(data_of(found).arguments)};
                made = known(lists);
                if (!made) {
                    stack.push_back(lists);
                    continue;
                }
            }
        } else {
            const ListNode wanted = types.list_node(ListRef{.index = pair.wanted.index});
            const ListNode found = types.list_node(ListRef{.index = pair.found.index});
            std::array<ArrayRef, kFanout> items{};
            std::size_t count = 0;
            bool fits = true;
            bool waits = false;
            for (std::size_t at = 0; at < wanted.count; ++at) {
                const Pair next{.wanted = part_at(wanted, at), .found = part_at(found, at)};
                if (const std::optional<Fragment> under = known(next)) {
                    std::span{items}[count++] = under->bound;
                    fits = fits && under->fits;
                } else {
                    stack.push_back(next);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
            const ArrayRef bound = bindings_.merge(
                std::span{items}.first(count),
                [](std::uint32_t first, std::uint32_t /*second*/) { return first; });
            made = Fragment{.bound = bound, .fits = fits};
        }
        fragments_.insert(key(pair), *made);
        stack.pop_back();
    }
    return known(root).value_or(Fragment{.bound = none, .fits = true});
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

TypeRef Walker::substitute(const Inference& from, TypeRef type, Unbound unbound) {
    // A part, and what the state binds of the parameters that it mentions.
    struct Item {
        Part part;
        ArrayRef bound;
    };

    const GenericSignature& signature = from.signature;
    TypeTable& types = type_table();
    const auto key = [&signature, &from, unbound](const Item& item) {
        const std::uint32_t flags =
            flags_of(from.substituted, item.part.list, false, std::to_underlying(unbound));
        return std::array{signature.symbol.index, flags, item.part.index, item.bound.index};
    };
    const auto parameter = [this](Part part) {
        return !part.list && kind_of(TypeRef{.index = part.index}) == TypeKind::generic_param;
    };
    const ArrayRef none = bindings_.filled(signature.own.size(), 0);
    // What stands for the part, where no walk is needed for it.
    const auto known = [&](const Item& item) -> std::optional<std::uint32_t> {
        if (!mentions_generic(item.part)) {
            return item.part.index;
        }
        if (parameter(item.part)) {
            return substituted_parameter(from, TypeRef{.index = item.part.index}, item.bound,
                                         unbound)
                .index;
        }
        return substitutions_.find(key(item));
    };
    // The item of a part under one whose bindings are bound. A parameter reads them as they are.
    const auto under = [&](Part part, ArrayRef bound) {
        if (parameter(part) || !mentions_generic(part)) {
            return Item{.part = part, .bound = bound};
        }
        return Item{.part = part,
                    .bound = bindings_.restrict(bound, mentions(signature, part).positions)};
    };

    const Item root{
        .part = part_of(type),
        .bound = bindings_.restrict(from.state, mentions(signature, part_of(type)).positions)};
    std::vector<Item> stack{root};
    while (!stack.empty()) {
        const Item item = stack.back();
        if (known(item)) {
            stack.pop_back();
            continue;
        }
        if (!item.part.list) {
            TypeData data = data_of(TypeRef{.index = item.part.index});
            const Item list = under(part_of(data.arguments), item.bound);
            const std::optional<std::uint32_t> made = known(list);
            if (!made) {
                stack.push_back(list);
                continue;
            }
            data.arguments = ListRef{.index = *made};
            substitutions_.insert(key(item), types.intern(data).index);
        } else {
            // An item that binds nothing gives what it gives where the whole list binds nothing,
            // which is found once: a list with few bindings is walked only where they are.
            std::optional<ListNode> unchanged;
            if (bindings_.node(item.bound).nonzero != 0) {
                const Item without{.part = item.part, .bound = none};
                const std::optional<std::uint32_t> made = known(without);
                if (!made) {
                    stack.push_back(without);
                    continue;
                }
                unchanged = types.list_node(ListRef{.index = *made});
            }
            const ListRef list{.index = item.part.index};
            const ListNode node = types.list_node(list);
            const std::vector<ArrayRef>& positions = item_positions(signature, list);
            std::array<std::uint32_t, kFanout> items = node.items;
            bool waits = false;
            for (std::size_t at = 0; at < node.count; ++at) {
                const Part part = part_at(node, at);
                if (!mentions_generic(part)) {
                    continue;
                }
                Item next{.part = part, .bound = item.bound};
                bool binds_nothing = false;
                if (parameter(part)) {
                    const TypeRef named{.index = part.index};
                    binds_nothing = !is_own(signature, named) ||
                                    bindings_.at(item.bound, position_of(signature, named)) == 0;
                } else {
                    next.bound = bindings_.restrict(item.bound, positions[at]);
                    binds_nothing = bindings_.node(next.bound).nonzero == 0;
                }
                if (unchanged && binds_nothing) {
                    items[at] = unchanged->items[at];
                } else if (const std::optional<std::uint32_t> made = known(next)) {
                    items[at] = *made;
                } else {
                    stack.push_back(next);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
            const std::uint32_t made =
                items == node.items ? item.part.index
                                    : types.rebuilt(node, std::span{items}.first(node.count)).index;
            substitutions_.insert(key(item), made);
        }
        stack.pop_back();
    }
    return TypeRef{.index = known(root).value_or(type.index)};
}

}  // namespace nex::analysis::detail
