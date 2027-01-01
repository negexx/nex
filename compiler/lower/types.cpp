// The IR type of each type of the checker. Every walk is iterative.
#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "ir/ir.hpp"
#include "lower/lowerer.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nex::lower::detail {
namespace {

using analysis::TypeKind;
using analysis::TypeRef;

// The kind that a type has in the IR; none for a struct or an enum, which is named, and for one
// that has no IR yet, such as a float.
[[nodiscard]] constexpr std::optional<ir::TypeKind> ir_kind(TypeKind kind) noexcept {
    switch (kind) {
        case TypeKind::void_type:
            return ir::TypeKind::void_type;
        case TypeKind::boolean:
            return ir::TypeKind::boolean;
        case TypeKind::i8:
            return ir::TypeKind::i8;
        case TypeKind::i16:
            return ir::TypeKind::i16;
        case TypeKind::i32:
            return ir::TypeKind::i32;
        case TypeKind::i64:
            return ir::TypeKind::i64;
        case TypeKind::u8:
            return ir::TypeKind::u8;
        case TypeKind::u16:
            return ir::TypeKind::u16;
        case TypeKind::u32:
            return ir::TypeKind::u32;
        case TypeKind::u64:
            return ir::TypeKind::u64;
        case TypeKind::isize:
            return ir::TypeKind::isize;
        case TypeKind::usize:
            return ir::TypeKind::usize;
        case TypeKind::str:
            return ir::TypeKind::str;
        case TypeKind::string:
            return ir::TypeKind::string;
        case TypeKind::file:
            return ir::TypeKind::file;
        case TypeKind::allocator:
            return ir::TypeKind::allocator;
        case TypeKind::view:
            return ir::TypeKind::view;
        case TypeKind::view_mut:
            return ir::TypeKind::view_mut;
        case TypeKind::vec:
            return ir::TypeKind::vec;
        case TypeKind::array:
            return ir::TypeKind::array;
        default:
            return std::nullopt;
    }
}

// What is a struct or an enum in the IR.
[[nodiscard]] constexpr bool is_named(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == structure || kind == enumeration || kind == option || kind == result ||
           kind == io_error || kind == alloc_error;
}

[[nodiscard]] constexpr bool holds_element(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == array || kind == view || kind == view_mut || kind == vec;
}

[[nodiscard]] constexpr bool is_view(ir::TypeKind kind) noexcept {
    return kind == ir::TypeKind::view || kind == ir::TypeKind::view_mut ||
           kind == ir::TypeKind::str;
}

}  // namespace

TypeKind Lowerer::kind_of(TypeRef type) const { return analysis_.get().types.get(type).kind; }

void Lowerer::declare_types() {
    const std::vector<names::Symbol>& symbols = resolution_.get().symbols;
    std::vector<TypeRef> declared;
    for (std::size_t at = 0; at < symbols.size(); ++at) {
        const bool type = symbols[at].kind == names::SymbolKind::struct_type ||
                          symbols[at].kind == names::SymbolKind::enum_type;
        if (const std::optional<TypeRef>& of = analysis_.get().declared[at]; type && of) {
            declared.push_back(*of);
        }
    }
    find_types(declared);
}

std::optional<ir::TypeId> Lowerer::type_of(TypeRef type) {
    if (!types_.contains(type)) {
        find_types({type});
    }
    return types_.at(type);
}

// First what the roots lead to, then which of it has no IR, as a part of it has none. A type leads
// to itself only through a struct or an enum, so those are named before the others are made, and
// filled after them.
void Lowerer::find_types(const std::vector<TypeRef>& roots) {
    std::vector<TypeRef> found;
    std::map<TypeRef, std::vector<TypeRef>> holders;
    std::vector<TypeRef> without;
    std::set<TypeRef> seen;
    auto waiting = roots | std::views::reverse | std::ranges::to<std::vector>();
    while (!waiting.empty()) {
        const TypeRef next = waiting.back();
        waiting.pop_back();
        if (!seen.insert(next).second) {
            continue;
        }
        if (const auto known = types_.find(next); known != types_.end()) {
            if (!known->second) {
                without.push_back(next);
            }
            continue;
        }
        found.push_back(next);
        if (!may_have_ir(next)) {
            without.push_back(next);
            continue;
        }
        for (const TypeRef part : parts_of(next)) {
            holders[part].push_back(next);
            waiting.push_back(part);
        }
    }
    std::set<TypeRef> lacking;
    while (!without.empty()) {
        const TypeRef next = without.back();
        without.pop_back();
        if (lacking.insert(next).second) {
            without.append_range(holders[next]);
            types_.emplace(next, std::nullopt);
        }
    }
    std::erase_if(found, [&lacking](TypeRef type) { return lacking.contains(type); });
    std::vector<TypeRef> named;
    std::ranges::copy_if(found, std::back_inserter(named),
                         [this](TypeRef type) { return is_named(kind_of(type)); });
    // Those of the package come first, as declared, and the built-in ones as they were found.
    std::ranges::stable_sort(named, {}, [this](TypeRef type) {
        const std::optional<names::SymbolId>& symbol = analysis_.get().types.get(type).symbol;
        return std::pair{!symbol, symbol.value_or(names::SymbolId{})};
    });
    for (const TypeRef type : named) {
        name_type(type);
    }
    for (const TypeRef type : found) {
        make_type(type);
    }
    for (const TypeRef type : named) {
        fill_type(type);
    }
}

bool Lowerer::may_have_ir(TypeRef type) const {
    const analysis::TypeTable& types = analysis_.get().types;
    const TypeKind kind = kind_of(type);
    if (holds_element(kind)) {
        // An element of void has no value, and so no place.
        return kind_of(types.argument(type, 0)) != TypeKind::void_type;
    }
    if (kind == TypeKind::structure || kind == TypeKind::enumeration) {
        // nex build does not accept a drop block yet (ADR 0057), so its struct, and all that holds
        // one, has no IR but in the tests that ask for it. Slice 12, task 6.7, takes this out.
        return types.arity(type) == 0 &&
               (drop_blocks_ || !std::ranges::binary_search(analysis_.get().with_drop_block, type));
    }
    return is_named(kind) || ir_kind(kind).has_value();
}

std::vector<TypeRef> Lowerer::parts_of(TypeRef type) const {
    const analysis::TypeData& data = analysis_.get().types.get(type);
    std::vector<TypeRef> parts = analysis_.get().types.arguments(type);
    const auto members = data.symbol ? members_.find(*data.symbol) : members_.end();
    if (members == members_.end()) {
        return parts;
    }
    for (const names::SymbolId member : members->second) {
        if (data.kind == TypeKind::structure) {
            if (const std::optional<TypeRef>& field = analysis_.get().declared[member.index]) {
                parts.push_back(*field);
            }
        } else if (const auto payload = analysis_.get().payloads.find(member);
                   payload != analysis_.get().payloads.end()) {
            parts.append_range(payload->second);
        }
    }
    return parts;
}

// Each holds at most one other, and what is named is found already.
void Lowerer::make_type(TypeRef type) {
    std::vector<TypeRef> chain;
    while (!types_.contains(type)) {
        chain.push_back(type);
        if (!holds_element(kind_of(type))) {
            break;
        }
        type = analysis_.get().types.argument(type, 0);
    }
    for (const TypeRef next : chain | std::views::reverse) {
        const analysis::TypeData& data = analysis_.get().types.get(next);
        ir::Type made{.kind = ir_kind(data.kind).value_or(ir::TypeKind::void_type),
                      .length = data.length.value_or(0)};
        if (holds_element(data.kind)) {
            made.element = valued({analysis_.get().types.argument(next, 0)}).front();
        }
        types_.emplace(next, module_.types.intern(made));
    }
}

// ----- Structs and enums -----

void Lowerer::name_type(TypeRef type) {
    const analysis::TypeData& data = analysis_.get().types.get(type);
    std::string name;
    if (data.symbol) {
        const names::Symbol& named = names::symbol(resolution_.get(), *data.symbol);
        name = named.module ? qualified(*named.module, *data.symbol) : named.name;
    } else {
        // A long name is cut, and so may repeat.
        name = analysis_.get().types.spell(type, resolution_.get(), true);
        if (const std::size_t count = ++type_names_[name]; count > 1) {
            name += std::format("#{}", count);
        }
    }
    ir::Type made;
    if (data.kind == TypeKind::structure) {
        made = {.kind = ir::TypeKind::structure,
                .structure = {static_cast<std::uint32_t>(module_.structs.size())}};
        module_.structs.push_back({.name = std::move(name), .fields = {}});
        struct_fields_.emplace_back();
    } else {
        made = {.kind = ir::TypeKind::enumeration,
                .enumeration = {static_cast<std::uint32_t>(module_.enums.size())}};
        module_.enums.push_back({.name = std::move(name), .cases = {}});
    }
    types_.emplace(type, module_.types.intern(made));
}

void Lowerer::fill_type(TypeRef type) {
    const ir::Type made = module_.types.get(types_.at(type).value_or(ir::TypeId{}));
    if (made.kind == ir::TypeKind::structure) {
        fill_struct(type, made.structure);
    } else {
        module_.enums[made.enumeration.index].cases = cases_of(type);
    }
}

void Lowerer::fill_struct(TypeRef type, ir::StructId id) {
    const std::optional<names::SymbolId>& symbol = analysis_.get().types.get(type).symbol;
    const auto members = symbol ? members_.find(*symbol) : members_.end();
    if (members == members_.end()) {
        return;
    }
    struct_fields_[id.index] = members->second;
    std::vector<ir::Field>& fields = module_.structs[id.index].fields;
    for (const names::SymbolId field : members->second) {
        const std::optional<TypeRef>& declared = analysis_.get().declared[field.index];
        if (!declared || kind_of(*declared) == TypeKind::void_type) {
            continue;
        }
        fields_.emplace(field, static_cast<std::uint32_t>(fields.size()));
        fields.push_back({.name = names::symbol(resolution_.get(), field).name,
                          .type = valued({*declared}).front()});
    }
}

std::vector<ir::Case> Lowerer::cases_of(TypeRef type) {
    const analysis::TypeData& data = analysis_.get().types.get(type);
    const std::vector<TypeRef> arguments = analysis_.get().types.arguments(type);
    switch (data.kind) {
        case TypeKind::option:
            return {{.name = "some", .payloads = valued(arguments)},
                    {.name = "none", .payloads = {}}};
        case TypeKind::result:
            return {{.name = "ok", .payloads = valued({arguments[0]})},
                    {.name = "err", .payloads = valued({arguments[1]})}};
        case TypeKind::io_error:
        case TypeKind::alloc_error:
            // No program names a case of these.
            return {{.name = "failed", .payloads = {}}};
        default:
            break;
    }
    std::vector<ir::Case> cases;
    const auto members = data.symbol ? members_.find(*data.symbol) : members_.end();
    if (members == members_.end()) {
        return cases;
    }
    for (const names::SymbolId member : members->second) {
        ir::Case made{.name = names::symbol(resolution_.get(), member).name, .payloads = {}};
        if (const auto payload = analysis_.get().payloads.find(member);
            payload != analysis_.get().payloads.end()) {
            std::vector<std::uint32_t>& places = payloads_[member];
            std::uint32_t next = 0;
            for (const TypeRef of : payload->second) {
                places.push_back(next);
                next += kind_of(of) == TypeKind::void_type ? 0 : 1;
            }
            made.payloads = valued(payload->second);
        }
        cases.push_back(std::move(made));
    }
    return cases;
}

std::vector<ir::TypeId> Lowerer::valued(const std::vector<TypeRef>& types) const {
    std::vector<ir::TypeId> found;
    for (const TypeRef type : types) {
        if (kind_of(type) != TypeKind::void_type) {
            found.push_back(types_.at(type).value_or(ir::TypeId{}));
        }
    }
    return found;
}

// ----- How a value is lent -----

ir::TypeId Lowerer::lent(ir::TypeId type) {
    return is_view(module_.types.get(type).kind)
               ? type
               : module_.types.intern({.kind = ir::TypeKind::reference, .element = type});
}

ir::TypeId Lowerer::parameter_type(ir::TypeId type, AccessMode mode) {
    const ir::TypeKind kind = module_.types.get(type).kind;
    const bool scalar = ir::is_integer(kind) || kind == ir::TypeKind::boolean;
    if (mode == AccessMode::take || (scalar && mode != AccessMode::edit)) {
        return type;
    }
    return lent(type);
}

}  // namespace nex::lower::detail
