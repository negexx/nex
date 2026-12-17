#include "names/lookup.hpp"

#include "names/context.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <format>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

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

bool is_visible(const Context& context, SymbolId symbol_id, ModuleId from) noexcept {
    const Symbol& named = symbol(context.result, symbol_id);
    return named.is_pub || !named.module || named.module == from;
}

Outcome visible_member(Context& context, ModuleId module, SymbolId member, Span name,
                       Placement placement) {
    if (is_visible(context, member, module)) {
        return Resolved{member};
    }
    const Symbol& hidden = symbol(context.result, member);
    std::vector<RelatedLocation> related;
    if (hidden.name_span) {
        related.push_back(
            RelatedLocation{.span = *hidden.name_span, .message = "declared here without pub"});
    }
    report(context, module,
           error(kPrivateItem, std::format("`{}` is private to its module", hidden.name), name,
                 std::move(related)),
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
    const Symbol& bound = symbol(context.result, *binding);
    return ModuleMember{
        .access = is_visible(context, *binding, from) ? Access::found : Access::private_item,
        .binding = binding,
        .target = bound.kind == SymbolKind::import_binding ? bound.target : binding,
    };
}

}  // namespace nex::names::detail
