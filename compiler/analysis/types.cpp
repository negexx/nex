// The interner of types and their spelling.
#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/literals.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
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

// An array or a view passes on what its element is. Another type with an array of any length among
// its arguments is mixed.
[[nodiscard]] Openness openness_of(const TypeData& data, std::span<const Openness> known) {
    const auto of = [known](TypeRef part) { return known[part.index]; };
    if (data.kind == TypeKind::array || data.kind == TypeKind::view ||
        data.kind == TypeKind::view_mut) {
        const Openness element = of(data.arguments.front());
        const bool any_length = data.kind == TypeKind::array && !data.length && !data.open_length;
        return any_length && element == Openness::closed ? Openness::hint : element;
    }
    return std::ranges::all_of(data.arguments,
                               [&of](TypeRef part) { return of(part) == Openness::closed; })
               ? Openness::closed
               : Openness::mixed;
}

}  // namespace

TypeRef TypeTable::intern(TypeData data) {
    const TypeRef next{.index = static_cast<std::uint32_t>(types_.size())};
    const auto [at, added] = refs_.try_emplace(data, next);
    if (added) {
        openness_.push_back(openness_of(data, openness_));
        // An option that names no argument, as a bare type name does, wraps nothing.
        const bool wraps = (data.kind == TypeKind::array || data.kind == TypeKind::option) &&
                           !data.arguments.empty();
        untyped_.push_back(data.kind == TypeKind::untyped_integer ||
                           data.kind == TypeKind::untyped_float ||
                           (wraps && untyped_[data.arguments.front().index]));
        types_.push_back(std::move(data));
    }
    return at->second;
}

TypeRef TypeTable::of(TypeKind kind) {
    return intern(TypeData{.kind = kind, .arguments = {}, .length = {}, .symbol = {}});
}

const TypeData& TypeTable::get(TypeRef type) const noexcept { return types_[type.index]; }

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
        const TypeData& data = get(*std::get_if<TypeRef>(&next));
        if (data.kind == TypeKind::array) {
            // The closing part first, then the element.
            work.emplace_back(data.length ? std::format("; {}]", *data.length)
                                          : std::string{"; _]"});
            work.emplace_back(data.arguments.front());
            spelled += '[';
            continue;
        }
        const std::string_view name =
            data.symbol ? std::string_view{names::symbol(resolution, *data.symbol).name}
                        : kind_name(data.kind);
        spelled += name;
        if (data.arguments.empty()) {
            continue;
        }
        spelled += '<';
        work.emplace_back(std::string{">"});
        for (const TypeRef argument : data.arguments | std::views::reverse) {
            work.emplace_back(argument);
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
            (!open && first.length != second.length) ||
            first.arguments.size() != second.arguments.size()) {
            return false;
        }
        for (const auto& [part, against] : std::views::zip(first.arguments, second.arguments)) {
            stack.emplace_back(part, against);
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
        return std::pair{types.of(TypeKind::u8), formed.arguments.front()};
    }
    const bool is_owner = owner.kind == TypeKind::array || owner.kind == TypeKind::buffer;
    const bool is_reborrow = formed.kind == TypeKind::view_mut && owner.kind == TypeKind::view;
    if (!is_owner && !is_reborrow) {
        return std::nullopt;
    }
    return std::pair{owner.arguments.front(), formed.arguments.front()};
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
                !asked.arguments.empty() &&
                (data.kind == TypeKind::option ? asked.kind == TypeKind::option : is_elements);
            wanted = matches ? std::optional{asked.arguments.front()} : std::nullopt;
        }
        leaf = data.arguments.front();
    }
    if (!typed) {
        typed = typed_leaf(types, leaf, wanted, wide);
    }
    for (const auto& [layer, asked] : layers | std::views::reverse) {
        TypeData data = types.get(layer);  // a copy: interning moves the types
        data.arguments = {*typed};
        typed = types.intern(std::move(data));
        found.emplace(std::tuple{layer, asked, wide}, *typed);
    }
    return *typed;
}

}  // namespace detail

}  // namespace nex::analysis
