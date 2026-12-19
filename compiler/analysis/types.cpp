// The interner of types, their argument lists and their spelling.
#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/literals.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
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
        openness_.push_back(closed_lists_[data.arguments.index] ? Openness::closed
                                                                : Openness::mixed);
    }
    // An option that names no argument, as a bare type name does, wraps nothing.
    const bool wraps = (data.kind == TypeKind::array || data.kind == TypeKind::option) &&
                       data.arguments != ListRef{};
    untyped_.push_back(data.kind == TypeKind::untyped_integer ||
                       data.kind == TypeKind::untyped_float ||
                       (wraps && untyped_[argument(next, 0).index]));
    generic_types_.push_back(data.kind == TypeKind::generic_param ||
                             generic_lists_[data.arguments.index]);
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
        closed_lists_.push_back(std::ranges::all_of(items, [this, types](std::uint32_t item) {
            return types ? openness_[item] == Openness::closed : closed_lists_[item];
        }));
        generic_lists_.push_back(std::ranges::any_of(items, [this, types](std::uint32_t item) {
            return types ? generic_types_[item] : generic_lists_[item];
        }));
    }
}

std::size_t TypeTable::arity(TypeRef type) const noexcept {
    return arguments_.node(ArrayRef{.index = types_[type.index].arguments.index}).size;
}

TypeRef TypeTable::argument(TypeRef type, std::size_t at) const noexcept {
    const ArrayRef list{.index = types_[type.index].arguments.index};
    return TypeRef{.index = arguments_.at(list, at)};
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
                found.push_back(node.value(at));
            }
            continue;
        }
        for (std::size_t at = node.count; at-- > 0;) {
            left.push_back(node.child(at));
        }
    }
    return found;
}

ListNode TypeTable::list_node(ListRef list) const noexcept {
    const PersistentArrays::Node& node = arguments_.node(ArrayRef{.index = list.index});
    return ListNode{
        .size = node.size, .height = node.height, .count = node.count, .items = node.items};
}

std::string TypeTable::spell(TypeRef type, const names::Resolution& resolution) const {
    std::string spelled;
    // A type to spell, or text to add. What is pushed last is taken first, so the parts of a type
    // are pushed from the end.
    std::vector<std::variant<TypeRef, std::string>> work{type};
    while (!work.empty() && spelled.size() <= kMaxSpelledLength) {
        const std::variant<TypeRef, std::string> next = std::move(work.back());
        work.pop_back();
        if (const auto* text = std::get_if<std::string>(&next)) {
            spelled += *text;
            continue;
        }
        const TypeRef at = *std::get_if<TypeRef>(&next);
        const TypeData& data = get(at);
        if (data.kind == TypeKind::array) {
            // The closing part first, then the element.
            work.emplace_back(data.length ? std::format("; {}]", *data.length)
                                          : std::string{"; _]"});
            work.emplace_back(argument(at, 0));
            spelled += '[';
            continue;
        }
        const std::string_view name =
            data.symbol ? std::string_view{names::symbol(resolution, *data.symbol).name}
                        : kind_name(data.kind);
        spelled += name;
        if (data.arguments == ListRef{}) {
            continue;
        }
        spelled += '<';
        work.emplace_back(std::string{">"});
        const std::vector<TypeRef> parts = arguments(at);
        for (const TypeRef part : parts | std::views::reverse) {
            work.emplace_back(part);
            work.emplace_back(std::string{", "});
        }
        work.pop_back();  // no separator before the first argument
    }
    if (spelled.size() > kMaxSpelledLength) {
        constexpr std::string_view kCut{"..."};
        spelled.resize(kMaxSpelledLength - kCut.size());
        spelled += kCut;
    }
    return spelled;
}

namespace detail {

bool compatible(const TypeTable& types, TypeRef left, TypeRef right) {
    if (left == right) {
        return true;  // before the stack, which allocates
    }
    std::vector<std::pair<TypeRef, TypeRef>> stack{{left, right}};
    std::set<std::pair<TypeRef, TypeRef>> seen;
    while (!stack.empty()) {
        const auto [one, other] = stack.back();
        stack.pop_back();
        if (one == other || !seen.emplace(one, other).second) {
            continue;
        }
        const TypeData& first = types.get(one);
        const TypeData& second = types.get(other);
        if (is_unknown(first.kind) || is_unknown(second.kind)) {
            continue;
        }
        // A length that is left to slice 6 may be any.
        const bool open = first.open_length || second.open_length;
        if (first.kind != second.kind || first.symbol != second.symbol ||
            (!open && first.length != second.length) || types.arity(one) != types.arity(other)) {
            return false;
        }
        const std::vector<TypeRef> parts = types.arguments(one);
        const std::vector<TypeRef> against = types.arguments(other);
        for (const auto& [part, with] : std::views::zip(parts, against)) {
            stack.emplace_back(part, with);
        }
    }
    return true;
}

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
