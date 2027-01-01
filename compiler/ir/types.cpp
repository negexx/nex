// The interner, the types of places and what needs cleanup.
#include "ir/ir.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir {
namespace {

// The types that a value of a type holds by value. A view and a reference own nothing.
[[nodiscard]] std::vector<TypeId> held_by(const Module& module, const Type& type) {
    std::vector<TypeId> parts;
    if (type.kind == TypeKind::array) {
        parts.push_back(type.element);
    } else if (type.kind == TypeKind::structure) {
        for (const Field& field : module.structs[type.structure.index].fields) {
            parts.push_back(field.type);
        }
    } else if (type.kind == TypeKind::enumeration) {
        for (const Case& one : module.enums[type.enumeration.index].cases) {
            parts.append_range(one.payloads);
        }
    }
    return parts;
}

[[nodiscard]] constexpr bool is_owner(TypeKind kind) noexcept {
    return kind == TypeKind::vec || kind == TypeKind::string || kind == TypeKind::file;
}

[[nodiscard]] bool has_drop_function(const Module& module, const Type& type) {
    return type.kind == TypeKind::structure &&
           module.structs[type.structure.index].drop.has_value();
}

[[nodiscard]] std::expected<TypeId, std::string> no(std::string why) {
    return std::unexpected{std::move(why)};
}

[[nodiscard]] std::expected<TypeId, std::string> slot_type(const Function& function, SlotId slot) {
    if (slot.index >= function.slots.size()) {
        return no("there is no such slot");
    }
    return function.slots[slot.index].type;
}

}  // namespace

TypeId TypeTable::intern(const Type& type) {
    const auto [found, added] =
        ids_.try_emplace(type, TypeId{static_cast<std::uint32_t>(types_.size())});
    const auto [key, id] = *found;
    if (added) {
        types_.push_back(key);
    }
    return id;
}

// A walk in depth over what the type holds, with its own stack. A type of a module that verifies
// does not hold itself by value, so a type that is met again while it is open adds nothing.
bool CleanupMemo::needs(TypeId type) {
    struct Open {
        TypeId type{};
        std::vector<TypeId> parts;
        std::size_t next{};
    };

    std::vector<Open> open;
    std::set<TypeId> entered;
    // The answer where it is at hand; else the type is opened.
    const auto ask = [&](TypeId asked) {
        if (const auto known = answers_.find(asked); known != answers_.end()) {
            const auto [id, answer] = *known;
            return answer;
        }
        const Type& data = module_->types.get(asked);
        if (is_owner(data.kind) || has_drop_function(*module_, data)) {
            answers_.emplace(asked, true);
            return true;
        }
        if (entered.insert(asked).second) {
            open.push_back({.type = asked, .parts = held_by(*module_, data), .next = 0});
        }
        return false;
    };
    bool found = ask(type);
    while (!found && !open.empty()) {
        Open& top = open.back();
        if (top.next == top.parts.size()) {
            answers_.emplace(top.type, false);
            open.pop_back();
        } else {
            const TypeId part = top.parts[top.next++];
            found = ask(part);
        }
    }
    // Every open type holds the one that was found.
    for (const Open& holder : open) {
        answers_.emplace(holder.type, true);
    }
    return found;
}

bool needs_cleanup(const Module& module, TypeId type) { return CleanupMemo{module}.needs(type); }

std::expected<TypeId, std::string> type_of_step(const Module& module, const Function& function,
                                                TypeId base, const Step& step) {
    const Type& type = module.types.get(base);
    switch (step.kind) {
        case StepKind::deref:
            if (type.kind != TypeKind::reference) {
                return no("deref of what is no reference");
            }
            return type.element;
        case StepKind::field: {
            if (type.kind != TypeKind::structure) {
                return no("field of what is no struct");
            }
            const Struct& of = module.structs[type.structure.index];
            if (step.index >= of.fields.size()) {
                return no("there is no such field");
            }
            return of.fields[step.index].type;
        }
        case StepKind::element: {
            if (type.kind != TypeKind::array && type.kind != TypeKind::view &&
                type.kind != TypeKind::view_mut && type.kind != TypeKind::vec) {
                return no("element of what has none");
            }
            const std::expected<TypeId, std::string> subscript =
                slot_type(function, step.subscript);
            if (!subscript) {
                return subscript;
            }
            if (module.types.get(*subscript).kind != TypeKind::usize) {
                return no("the subscript is not a usize");
            }
            return type.element;
        }
        case StepKind::payload: {
            if (type.kind != TypeKind::enumeration) {
                return no("payload of what is no enum");
            }
            const Enum& of = module.enums[type.enumeration.index];
            if (step.index >= of.cases.size() ||
                step.position >= of.cases[step.index].payloads.size()) {
                return no("there is no such payload");
            }
            return of.cases[step.index].payloads[step.position];
        }
    }
    std::unreachable();
}

std::expected<TypeId, std::string> type_of(const Module& module, const Function& function,
                                           const Place& place) {
    std::expected<TypeId, std::string> type = no("there is no such global");
    if (const auto* slot = std::get_if<SlotId>(&place.root)) {
        type = slot_type(function, *slot);
    } else if (const GlobalId global = std::get<GlobalId>(place.root);
               global.index < module.globals.size()) {
        type = module.globals[global.index].type;
    }
    for (const Step& step : place.steps) {
        if (!type) {
            break;
        }
        type = type_of_step(module, function, *type, step);
    }
    return type;
}

}  // namespace nex::ir
