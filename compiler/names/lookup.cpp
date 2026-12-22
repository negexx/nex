#include "names/lookup.hpp"

#include "names/context.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <optional>
#include <string_view>

namespace nex::names::detail {

namespace {

// What std.fs holds: the built-in types whose parent it is.
[[nodiscard]] std::optional<SymbolId> standard_member(const Context& context, SymbolId module,
                                                      std::string_view name) {
    const std::optional<SymbolId> type = builtin(context, name);
    if (!type || symbol(context.result, *type).parent != module) {
        return std::nullopt;
    }
    return type;
}

}  // namespace

std::optional<SymbolId> bound_declaration(const Context& context, SymbolId binding) {
    const Symbol& bound = symbol(context.result, binding);
    return bound.kind == SymbolKind::import_binding ? bound.target : binding;
}

bool is_visible(const Context& context, SymbolId symbol_id, ModuleId from) noexcept {
    return is_visible(context.result, symbol_id, from);
}

bool is_visible(const Resolution& resolution, SymbolId symbol_id, ModuleId from) noexcept {
    const Symbol& named = symbol(resolution, symbol_id);
    return named.is_pub || !named.module || named.module == from;
}

Outcome visible_member(Context& context, ModuleId module, SymbolId member, Span name,
                       Placement placement) {
    if (is_visible(context, member, module)) {
        return Resolved{member};
    }
    report(context, module,
           Pending{.kind = PendingKind::private_member,
                   .primary = name,
                   .owner = member,
                   .subject = {},
                   .text = {}},
           placement);
    return Failed{};
}

ModuleMember module_member(const Context& context, SymbolId module, std::string_view name,
                           ModuleId from) {
    const Symbol& owner = symbol(context.result, module);
    const std::optional<SymbolId> binding = owner.module
                                                ? module_binding(context, *owner.module, name)
                                                : standard_member(context, module, name);
    if (!binding) {
        return ModuleMember{};
    }
    return ModuleMember{
        .access = is_visible(context, *binding, from) ? Access::found : Access::private_item,
        .binding = binding,
        .target = bound_declaration(context, *binding),
    };
}

}  // namespace nex::names::detail
