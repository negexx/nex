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

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::names {

namespace {

// The generic parameters that the declaration of a symbol writes, which a parameter is one of.
[[nodiscard]] std::optional<GenericListId> generics_of(const SyntaxTree& syntax,
                                                       const SymbolSite& site) {
    if (const auto* fn = std::get_if<FnId>(&site)) {
        return syntax.fn(*fn).signature.generics;
    }
    if (const auto* structure = std::get_if<StructId>(&site)) {
        return syntax.struct_decl(*structure).generics;
    }
    if (const auto* enumeration = std::get_if<EnumId>(&site)) {
        return syntax.enum_decl(*enumeration).generics;
    }
    if (const auto* sig = std::get_if<SigId>(&site)) {
        return syntax.sig(*sig).data.signature.generics;
    }
    return std::nullopt;
}

}  // namespace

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

std::vector<SymbolId> Queries::constraints_of(SymbolId generic_param) const {
    const Resolution& resolution = resolution_.get();
    const Symbol& param = symbol(resolution, generic_param);
    if (param.kind != SymbolKind::generic_param || !param.module) {
        return {};
    }
    const SyntaxTree& syntax = package_.get().modules[param.module->index].tree;
    const std::optional<GenericListId> generics = generics_of(syntax, param.site);
    if (!generics || param.index >= syntax.list(*generics).size()) {
        return {};
    }
    const std::span<const NameUse> uses = resolution.modules[param.module->index].uses;
    std::vector<SymbolId> found;
    for (const Path& path : syntax.list(syntax.list(*generics)[param.index].constraints)) {
        const std::uint32_t at = syntax.list(path.segments).back().begin;
        const auto use = std::ranges::lower_bound(
            uses, at, {}, [](const NameUse& each) noexcept { return each.name.begin; });
        if (use == uses.end() || use->name.begin != at || use->kind != UseKind::constraint) {
            continue;
        }
        if (const auto* resolved = std::get_if<Resolved>(&use->outcome)) {
            found.push_back(resolved->symbol);
        }
    }
    return found;
}

std::vector<SymbolId> Queries::interface_methods(SymbolId interface) const {
    const Resolution& resolution = resolution_.get();
    const Symbol& declaration = symbol(resolution, interface);
    const auto* id = std::get_if<InterfaceId>(&declaration.site);
    if (declaration.kind != SymbolKind::interface || !declaration.module || id == nullptr) {
        return {};
    }
    const detail::Tables& tables = *resolution.tables;
    const SyntaxTree& syntax = package_.get().modules[declaration.module->index].tree;
    std::vector<SymbolId> methods;
    for (const SigId sig : syntax.list(syntax.interface_decl(*id).sigs)) {
        // A signature that repeats a name is a symbol, but not a member, and is not resolved.
        const std::optional<SymbolId> own =
            detail::declared_symbol(tables, *declaration.module, SymbolKind::method, sig);
        if (own && detail::member_of(tables, interface, symbol(resolution, *own).name) == own) {
            methods.push_back(*own);
        }
    }
    return methods;
}

}  // namespace nex::names
