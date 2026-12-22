// Visibility, the lookup of a name in a module, and the use of a member that has been found (slice
// 4 spec, Visibility and Dot lookup). Internal to nex_names.
#pragma once

#include "names/context.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace nex::names::detail {

// The symbols that a type position may name.
[[nodiscard]] constexpr bool is_type(SymbolKind kind) noexcept {
    using enum SymbolKind;
    return kind == struct_type || kind == enum_type || kind == interface || kind == type_alias ||
           kind == builtin_type || kind == generic_param;
}

static_assert(is_type(SymbolKind::type_alias) && !is_type(SymbolKind::module) &&
              !is_type(SymbolKind::constraint));

// What a binding of a module's namespace stands for: itself, or what an import binding leads to;
// nullopt when that import failed.
[[nodiscard]] std::optional<SymbolId> bound_declaration(const Context& context, SymbolId binding);

// A symbol seen from a module: built-ins, the same module, or pub.
[[nodiscard]] bool is_visible(const Context& context, SymbolId symbol, ModuleId from) noexcept;
[[nodiscard]] bool is_visible(const Resolution& resolution, SymbolId symbol,
                              ModuleId from) noexcept;

// The member as a use of it at name, from a module: resolved, or NX0302, which this reports with
// the placement, when the module may not see it.
[[nodiscard]] Outcome visible_member(Context& context, ModuleId module, SymbolId member, Span name,
                                     Placement placement);

enum class Access : std::uint8_t { found, private_item, absent };

struct ModuleMember {
    Access access{Access::absent};
    std::optional<SymbolId> binding;  // what the module's namespace holds (a declaration or an
                                      // import binding)
    std::optional<SymbolId> target;   // the declaration, chains followed; nullopt when poisoned
};

// Looks name up in a module symbol (package module or std.fs) as seen from `from`. Never reports.
[[nodiscard]] ModuleMember module_member(const Context& context, SymbolId module,
                                         std::string_view name, ModuleId from);

}  // namespace nex::names::detail
