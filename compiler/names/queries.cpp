// Each question goes to the function that the resolver itself uses, with the tables of the result.
#include "names/queries.hpp"

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/lookup.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace nex::names {

Queries::Queries(const SourceMap& map, const Package& package,
                 const Resolution& resolution) noexcept
    : map_{map}, package_{package}, resolution_{resolution} {}

std::optional<SymbolId> Queries::member_of(SymbolId type, std::string_view name) const {
    return detail::member_of(*resolution_.get().tables, type, name);
}

bool Queries::is_visible(SymbolId symbol, ModuleId from) const noexcept {
    return detail::is_visible(resolution_.get(), symbol, from);
}

std::optional<SymbolId> Queries::unaliased(SymbolId type) const {
    return detail::unaliased(*resolution_.get().tables, resolution_.get(), type);
}

std::optional<AliasTarget> Queries::alias_target(SymbolId alias) const {
    return detail::follow_aliases(*resolution_.get().tables, alias);
}

std::optional<SymbolId> Queries::written_type(ModuleId module, TypeId type) const noexcept {
    return detail::named_type_symbol(*resolution_.get().tables, module, type);
}

std::optional<Signature> Queries::function(ModuleId module, FnId fn) const {
    return detail::fn_info(*resolution_.get().tables, module, fn)
        .transform([](const detail::FnInfo& info) {
            return Signature{.symbol = info.symbol,
                             .params = info.params,
                             .self_type = info.self_type,
                             .self_value = info.self_value};
        });
}

std::optional<SymbolId> Queries::declared(ModuleId module, SymbolKind kind, SymbolSite site,
                                          std::uint32_t index) const {
    return detail::declared_symbol(*resolution_.get().tables, module, kind, site, index);
}

std::optional<SymbolId> Queries::impl_target(ModuleId module, ImplId impl) const noexcept {
    return detail::impl_target(*resolution_.get().tables, module, impl);
}

bool Queries::generic_impl_supplies(SymbolId type, std::string_view name) const {
    return detail::generic_impl_supplies(*resolution_.get().tables, type, name);
}

std::optional<SymbolId> Queries::builtin(std::string_view name) const {
    return detail::builtin(*resolution_.get().tables, name);
}

}  // namespace nex::names
