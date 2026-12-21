// The interner of types, their argument lists and their spelling.
#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/literals.hpp"
#include "analysis/persistent_arrays.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis {

namespace {

// The name of a kind whose spelling needs nothing but its arguments.
[[nodiscard]] std::string_view kind_name(TypeKind kind) noexcept {
    using enum TypeKind;
    switch (kind) {
        case error:
            return "<error>";
        case handed_off:
            return "<handed off>";
        case untyped_integer:
            return "untyped integer";
        case untyped_float:
            return "untyped float";
        default:
            break;
    }
    const auto found = std::ranges::find(detail::kBuiltinShapes, kind, &detail::BuiltinShape::kind);
    return found == detail::kBuiltinShapes.end() ? std::string_view{} : found->name;
}

}  // namespace

TypeRef TypeTable::intern(TypeData data) {
    const TypeRef next{.index = static_cast<std::uint32_t>(types_.size())};
    const auto [at, added] = refs_.try_emplace(data, next);
    if (!added) {
        return at->second;
    }
    types_.push_back(data);
    // An array or a view passes on what its element is. Another type with an array of any length
    // among its arguments is mixed.
    if (data.kind == TypeKind::array || data.kind == TypeKind::view ||
        data.kind == TypeKind::view_mut) {
        const Openness element = openness_[argument(next, 0).index];
        const bool any_length = data.kind == TypeKind::array && !data.length && !data.open_length;
        openness_.push_back(any_length && element == Openness::closed ? Openness::hint : element);
    } else {
        openness_.push_back(closed_lists_[data.arguments.index] != 0 ? Openness::closed
                                                                     : Openness::mixed);
    }
    // An option that names no argument, as a bare type name does, wraps nothing.
    const bool wraps = (data.kind == TypeKind::array || data.kind == TypeKind::option) &&
                       data.arguments != ListRef{};
    const bool untyped = data.kind == TypeKind::untyped_integer ||
                         data.kind == TypeKind::untyped_float ||
                         (wraps && is_untyped(argument(next, 0)));
    untyped_.push_back(static_cast<std::uint8_t>(untyped));
    const bool generic = data.kind == TypeKind::generic_param || mentions_generic(data.arguments);
    generic_types_.push_back(static_cast<std::uint8_t>(generic));
    const bool open = data.open_length || open_length_lists_[data.arguments.index] != 0;
    open_lengths_.push_back(static_cast<std::uint8_t>(open));
    const bool handed =
        data.kind == TypeKind::handed_off || handed_off_lists_[data.arguments.index] != 0;
    handed_off_types_.push_back(static_cast<std::uint8_t>(handed));
    const bool literal = data.kind == TypeKind::i64 || data.kind == TypeKind::u64 ||
                         data.kind == TypeKind::f64 || data.kind == TypeKind::untyped_integer ||
                         data.kind == TypeKind::untyped_float ||
                         literal_lists_[data.arguments.index] != 0;
    literal_types_.push_back(static_cast<std::uint8_t>(literal));
    const bool erroneous = data.kind == TypeKind::error || error_lists_[data.arguments.index] != 0;
    error_types_.push_back(static_cast<std::uint8_t>(erroneous));
    return next;
}

TypeRef TypeTable::of(TypeKind kind) {
    return intern(TypeData{.kind = kind, .arguments = {}, .length = {}, .symbol = {}});
}

const TypeData& TypeTable::get(TypeRef type) const noexcept { return types_[type.index]; }

ListRef TypeTable::list(std::span<const TypeRef> arguments) {
    std::vector<std::uint32_t> numbers;
    numbers.reserve(arguments.size());
    std::ranges::transform(arguments, std::back_inserter(numbers), &TypeRef::index);
    const ArrayRef made = arguments_.make(numbers);
    note_lists();
    return ListRef{.index = made.index};
}

ListRef TypeTable::rebuilt(const ListNode& like, std::span<const std::uint32_t> items) {
    const ArrayRef made = arguments_.stored(like.height, items);
    note_lists();
    return ListRef{.index = made.index};
}

// The nodes under a node are made before it, so what they hold is known.
void TypeTable::note_lists() {
    for (std::size_t at = closed_lists_.size(); at < arguments_.count(); ++at) {
        const PersistentArrays::Node& node =
            arguments_.node(ArrayRef{.index = static_cast<std::uint32_t>(at)});
        const std::span items = std::span{node.items}.first(node.count);
        const bool types = node.height == 0;
        const bool closed = std::ranges::all_of(items, [this, types](std::uint32_t item) {
            return types ? openness_[item] == Openness::closed : closed_lists_[item] != 0;
        });
        closed_lists_.push_back(static_cast<std::uint8_t>(closed));
        const bool generic = std::ranges::any_of(items, [this, types](std::uint32_t item) {
            return types ? generic_types_[item] != 0 : generic_lists_[item] != 0;
        });
        generic_lists_.push_back(static_cast<std::uint8_t>(generic));
        const bool open = std::ranges::any_of(items, [this, types](std::uint32_t item) {
            return types ? open_lengths_[item] != 0 : open_length_lists_[item] != 0;
        });
        open_length_lists_.push_back(static_cast<std::uint8_t>(open));
        const bool handed = std::ranges::any_of(items, [this, types](std::uint32_t item) {
            return types ? handed_off_types_[item] != 0 : handed_off_lists_[item] != 0;
        });
        handed_off_lists_.push_back(static_cast<std::uint8_t>(handed));
        const bool literal = std::ranges::any_of(items, [this, types](std::uint32_t item) {
            return types ? literal_types_[item] != 0 : literal_lists_[item] != 0;
        });
        literal_lists_.push_back(static_cast<std::uint8_t>(literal));
        const bool erroneous = std::ranges::any_of(items, [this, types](std::uint32_t item) {
            return types ? error_types_[item] != 0 : error_lists_[item] != 0;
        });
        error_lists_.push_back(static_cast<std::uint8_t>(erroneous));
    }
}

std::size_t TypeTable::arity(TypeRef type) const noexcept {
    return arguments_.node(ArrayRef{.index = types_[type.index].arguments.index}).size;
}

TypeRef TypeTable::argument(TypeRef type, std::size_t at) const noexcept {
    const ArrayRef list{.index = types_[type.index].arguments.index};
    return TypeRef{.index = arguments_.at(list, at)};
}

TypeRef TypeTable::element(ListRef list, std::size_t at) const noexcept {
    return TypeRef{.index = arguments_.at(ArrayRef{.index = list.index}, at)};
}

std::vector<TypeRef> TypeTable::arguments(TypeRef type) const {
    std::vector<TypeRef> found;
    found.reserve(arity(type));
    // The nodes that are left to read, the next one last.
    std::vector<ListRef> left{types_[type.index].arguments};
    while (!left.empty()) {
        const ListNode node = list_node(left.back());
        left.pop_back();
        if (node.height == 0) {
            for (std::size_t at = 0; at < node.count; ++at) {
                found.push_back(value_at(node, at));
            }
            continue;
        }
        for (std::size_t at = node.count; at-- > 0;) {
            left.push_back(child_at(node, at));
        }
    }
    return found;
}

ListNode TypeTable::list_node(ListRef list) const noexcept {
    const PersistentArrays::Node& node = arguments_.node(ArrayRef{.index = list.index});
    return ListNode{
        .size = node.size, .height = node.height, .count = node.count, .items = node.items};
}

// Walks the pairs of parts that are not equal, along a path of pairs of list nodes. The first
// pair that does not go together ends the walk, and then none of those on the path does.
bool TypeTable::compatible(TypeRef left, TypeRef right) {
    struct Pair {
        ListRef one;
        ListRef other;
        std::size_t next{};  // the items walked
    };

    std::vector<Pair> path;
    // False where the two are known not to go together; an unknown pair of lists is entered.
    const auto enter = [this, &path](ListRef one, ListRef other) {
        if (one == other) {
            return true;
        }
        if (const auto known = compatible_lists_.find({one, other});
            known != compatible_lists_.end()) {
            return known->second;
        }
        path.push_back(Pair{.one = one, .other = other});
        return true;
    };
    const auto meet = [this, &enter](TypeRef one, TypeRef other) {
        if (one == other) {
            return true;
        }
        const TypeData& first = get(one);
        const TypeData& second = get(other);
        if (detail::is_unknown(first.kind) || detail::is_unknown(second.kind)) {
            return true;
        }
        // A length that is left to slice 6 may be any.
        const bool open = first.open_length || second.open_length;
        return first.kind == second.kind && first.symbol == second.symbol &&
               (open || first.length == second.length) && arity(one) == arity(other) &&
               enter(first.arguments, second.arguments);
    };
    bool fits = meet(left, right);
    while (fits && !path.empty()) {
        Pair& pair = path.back();
        // The two are of one size, and so of one shape.
        const ListNode one = list_node(pair.one);
        const ListNode other = list_node(pair.other);
        if (pair.next == one.count) {
            compatible_lists_.emplace(std::pair{pair.one, pair.other}, true);
            path.pop_back();
            continue;
        }
        const std::size_t at = pair.next++;  // the last use of pair, which the walk may move
        fits = one.height == 0 ? meet(value_at(one, at), value_at(other, at))
                               : enter(child_at(one, at), child_at(other, at));
    }
    for (const Pair& pair : path) {
        compatible_lists_.emplace(std::pair{pair.one, pair.other}, false);
    }
    return fits;
}

std::optional<TypeRef> TypeTable::lengthened(TypeRef type, TypeRef known, Takes takes) const {
    const bool fills = takes != Takes::lengths && has_handed_off(type);
    if (takes == Takes::closed ? !fills : (!has_open_length(type) && !fills) || type == known) {
        return type;
    }
    const TypeData& data = get(type);
    const TypeData& other = get(known);
    if (fills && data.kind == TypeKind::handed_off) {
        if (takes == Takes::closed) {
            return error_;
        }
        return other.kind == TypeKind::error && takes != Takes::solved ? type : known;
    }
    // Where one of them is error or handed_off, or a view is formed, there is nothing to take.
    if (data.kind != other.kind || data.symbol != other.symbol || arity(type) != arity(known)) {
        return type;
    }
    const auto found = lengthened_types_.find({type, known, takes});
    return found == lengthened_types_.end() ? std::nullopt : std::optional{found->second};
}

std::optional<ListRef> TypeTable::lengthened(ListRef list, ListRef known, Takes takes) const {
    const bool fills = takes != Takes::lengths && handed_off_lists_[list.index] != 0;
    if (takes == Takes::closed ? !fills
                               : (open_length_lists_[list.index] == 0 && !fills) || list == known) {
        return list;
    }
    const auto found = lengthened_lists_.find({list, known, takes});
    return found == lengthened_lists_.end() ? std::nullopt : std::optional{found->second};
}

void TypeTable::lengthen_type(TypeRef type, TypeRef known, Takes takes,
                              std::vector<Lengthening>& waiting) {
    TypeData data = get(type);
    const TypeData& other = get(known);
    const std::optional<ListRef> arguments = lengthened(data.arguments, other.arguments, takes);
    if (!arguments) {
        waiting.push_back(
            {.type = data.arguments.index, .known = other.arguments.index, .list = true});
        return;
    }
    data.arguments = *arguments;
    if (data.open_length && !other.open_length && other.length) {
        data.length = other.length;
        data.open_length = false;
    }
    lengthened_types_.emplace(std::tuple{type, known, takes}, intern(data));
}

void TypeTable::lengthen_list(ListRef list, ListRef known, Takes takes,
                              std::vector<Lengthening>& waiting) {
    // The two are of one size, and so of one shape.
    const ListNode node = list_node(list);
    const ListNode other = list_node(known);
    std::array<std::uint32_t, kFanout> items = node.items;
    bool waits = false;
    for (std::size_t at = 0; at < node.count; ++at) {
        std::optional<std::uint32_t> joined;
        if (node.height == 0) {
            if (const auto type = lengthened(value_at(node, at), value_at(other, at), takes)) {
                joined = type->index;
            }
        } else if (const auto under = lengthened(child_at(node, at), child_at(other, at), takes)) {
            joined = under->index;
        }
        if (joined) {
            items.at(at) = *joined;
        } else {
            waiting.push_back({.type = std::span{node.items}[at],
                               .known = std::span{other.items}[at],
                               .list = node.height != 0});
            waits = true;
        }
    }
    if (waits) {
        return;
    }
    const ListRef made =
        items == node.items ? list : rebuilt(node, std::span{items}.first(node.count));
    lengthened_lists_.emplace(std::tuple{list, known, takes}, made);
}

TypeRef TypeTable::with_lengths(TypeRef type, TypeRef known) {
    return join(type, known, Takes::lengths);
}

TypeRef TypeTable::filled(TypeRef type, TypeRef known) {
    return join(type, known, Takes::handed_off);
}

TypeRef TypeTable::solved(TypeRef type, TypeRef known) { return join(type, known, Takes::solved); }

// The type is its own known one: the walk then takes nothing from it, and only closes.
TypeRef TypeTable::closed(TypeRef type) {
    error_ = of(TypeKind::error);
    return join(type, type, Takes::closed);
}

TypeRef TypeTable::join(TypeRef type, TypeRef known, Takes takes) {
    if (const std::optional<TypeRef> found = lengthened(type, known, takes)) {
        return *found;
    }
    std::vector<Lengthening> stack{{.type = type.index, .known = known.index, .list = false}};
    while (!stack.empty()) {
        const Lengthening next = stack.back();
        const std::size_t before = stack.size();
        if (next.list) {
            const ListRef list{.index = next.type};
            const ListRef with{.index = next.known};
            if (!lengthened(list, with, takes)) {
                lengthen_list(list, with, takes, stack);
            }
        } else {
            const TypeRef one{.index = next.type};
            const TypeRef with{.index = next.known};
            if (!lengthened(one, with, takes)) {
                lengthen_type(one, with, takes, stack);
            }
        }
        // Nothing was added, so the pair is joined.
        if (stack.size() == before) {
            stack.pop_back();
        }
    }
    return lengthened(type, known, takes).value_or(type);
}

namespace {

// The types of a list node that are left to spell, from one item on.
struct SpellRest {
    ListRef list;
    std::size_t at{};
};

// A type to spell, text to add, or what is left of a list.
using SpellWork = std::variant<TypeRef, std::string, SpellRest>;

// The name of a struct or enum, after the path of its module where it is qualified; of any other
// type, its kind's name.
[[nodiscard]] std::string spelled_name(const names::Resolution& resolution, const TypeData& data,
                                       bool qualified) {
    if (!data.symbol) {
        return std::string{kind_name(data.kind)};
    }
    const names::Symbol& named = names::symbol(resolution, *data.symbol);
    if (!qualified || !named.module) {
        return named.name;
    }
    return std::format("{}.{}", resolution.modules[named.module->index].path, named.name);
}

// What the work spells, cut at kMaxSpelledLength. What is pushed last is taken first, so the parts
// of a type are pushed from the end. A list is read a node at a time, so that the types that a cut
// text does not reach cost nothing.
[[nodiscard]] std::string spell_work(const TypeTable& types, std::vector<SpellWork> work,
                                     const names::Resolution& resolution, bool qualified) {
    std::string spelled;
    while (!work.empty() && spelled.size() <= kMaxSpelledLength) {
        const SpellWork next = std::move(work.back());
        work.pop_back();
        if (const auto* text = std::get_if<std::string>(&next)) {
            spelled += *text;
            continue;
        }
        if (const auto* rest = std::get_if<SpellRest>(&next)) {
            const ListNode node = types.list_node(rest->list);
            if (rest->at + 1 < node.count) {
                work.emplace_back(SpellRest{.list = rest->list, .at = rest->at + 1});
            }
            if (node.height > 0) {
                work.emplace_back(SpellRest{.list = child_at(node, rest->at)});
                continue;
            }
            if (!spelled.ends_with('<')) {
                spelled += ", ";
            }
            work.emplace_back(value_at(node, rest->at));
            continue;
        }
        const TypeRef at = *std::get_if<TypeRef>(&next);
        const TypeData& data = types.get(at);
        if (data.kind == TypeKind::array) {
            // The closing part first, then the element.
            work.emplace_back(data.length ? std::format("; {}]", *data.length)
                                          : std::string{"; _]"});
            work.emplace_back(types.argument(at, 0));
            spelled += '[';
            continue;
        }
        spelled += spelled_name(resolution, data, qualified);
        if (data.arguments == ListRef{}) {
            continue;
        }
        spelled += '<';
        work.emplace_back(std::string{">"});
        work.emplace_back(SpellRest{.list = data.arguments});
    }
    if (spelled.size() > kMaxSpelledLength) {
        constexpr std::string_view kCut{"..."};
        spelled.resize(kMaxSpelledLength - kCut.size());
        spelled += kCut;
    }
    return spelled;
}

}  // namespace

std::string TypeTable::spell(TypeRef type, const names::Resolution& resolution,
                             bool qualified) const {
    return spell_work(*this, std::vector<SpellWork>{type}, resolution, qualified);
}

std::string TypeTable::spell_arguments(ListRef list, const names::Resolution& resolution,
                                       bool qualified) const {
    if (list == ListRef{}) {
        return {};
    }
    std::vector<SpellWork> work;
    work.emplace_back(std::string{">"});
    work.emplace_back(SpellRest{.list = list});
    work.emplace_back(std::string{"<"});
    return spell_work(*this, std::move(work), resolution, qualified);
}

namespace detail {

std::optional<std::pair<TypeRef, TypeRef>> view_elements(TypeTable& types, TypeRef value,
                                                         TypeRef view) {
    const TypeData& owner = types.get(value);
    const TypeData& formed = types.get(view);
    if (formed.kind != TypeKind::view && formed.kind != TypeKind::view_mut) {
        return std::nullopt;
    }
    if (formed.kind == TypeKind::view_mut && owner.kind == TypeKind::str) {
        return std::pair{types.of(TypeKind::u8), types.argument(view, 0)};
    }
    const bool is_owner = owner.kind == TypeKind::array || owner.kind == TypeKind::buffer;
    const bool is_reborrow = formed.kind == TypeKind::view_mut && owner.kind == TypeKind::view;
    if (!is_owner && !is_reborrow) {
        return std::nullopt;
    }
    return std::pair{types.argument(value, 0), types.argument(view, 0)};
}

namespace {

// What a part of a constant that is no array and no option becomes: what is asked of it where it
// takes that, and else its fallback.
[[nodiscard]] TypeRef typed_leaf(TypeTable& types, TypeRef leaf, std::optional<TypeRef> wanted,
                                 bool wide) {
    const bool floating = types.get(leaf).kind == TypeKind::untyped_float;
    if (wanted) {
        const TypeKind kind = types.get(*wanted).kind;
        if (is_unknown(kind) ||
            (floating ? kind == TypeKind::f32 || kind == TypeKind::f64 : is_integer(kind))) {
            return *wanted;
        }
    }
    if (floating) {
        return types.of(TypeKind::f64);
    }
    return types.of(wide ? TypeKind::u64 : TypeKind::i64);
}

}  // namespace

TypeRef typed_as(TypeTable& types, TypedParts& found, TypeRef constant,
                 std::optional<TypeRef> expected, bool wide) {
    if (expected && types.is_untyped(*expected)) {
        return constant;  // in the initializer of another constant of literals
    }
    // Of the arrays and options, the outermost first, each with what is asked of it.
    std::vector<std::pair<TypeRef, std::optional<TypeRef>>> layers;
    TypeRef leaf = constant;
    std::optional<TypeRef> wanted = expected;
    std::optional<TypeRef> typed;
    while (types.get(leaf).kind == TypeKind::array || types.get(leaf).kind == TypeKind::option) {
        if (const auto known = found.find({leaf, wanted, wide}); known != found.end()) {
            typed = known->second;
            break;
        }
        layers.emplace_back(leaf, wanted);
        const TypeData& data = types.get(leaf);
        if (wanted && !is_unknown(types.get(*wanted).kind)) {
            const TypeData& asked = types.get(*wanted);
            const bool is_elements = asked.kind == TypeKind::array ||
                                     asked.kind == TypeKind::view ||
                                     asked.kind == TypeKind::view_mut;
            const bool matches =
                asked.arguments != ListRef{} &&
                (data.kind == TypeKind::option ? asked.kind == TypeKind::option : is_elements);
            wanted = matches ? std::optional{types.argument(*wanted, 0)} : std::nullopt;
        }
        leaf = types.argument(leaf, 0);
    }
    if (!typed) {
        typed = typed_leaf(types, leaf, wanted, wide);
    }
    for (const auto& [layer, asked] : layers | std::views::reverse) {
        TypeData data = types.get(layer);
        data.arguments = types.list(std::array{*typed});
        typed = types.intern(data);
        found.emplace(std::tuple{layer, asked, wide}, *typed);
    }
    return *typed;
}

}  // namespace detail

}  // namespace nex::analysis
