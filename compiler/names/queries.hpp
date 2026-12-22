// Read-only questions about a finished resolution, which the checker of slice 5 asks instead of
// repeating the resolver's rules. Each answer comes from the tables that the resolver used.
#pragma once

#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace nex::names {

// A function, or a method that has a body.
struct Signature {
    SymbolId symbol;
    std::vector<SymbolId> params;        // in the order written
    std::optional<SymbolId> self_type;   // the struct of the body, or the target of the impl
    std::optional<SymbolId> self_value;  // set for a method with a receiver
};

// What a chain of aliases comes to: the type, the last written type of the chain and its module,
// and whether any written type of the chain has type arguments. An array type ends a chain at the
// built-in array type.
struct AliasTarget {
    SymbolId type;
    ModuleId module;
    TypeId node;
    bool takes_arguments{};
};

// Read-only questions about a finished resolution. It refers to all three, which must outlive it.
// The resolution is one that resolve made from that map and that package, and every ID given here
// is one of them.
class Queries {
public:
    Queries(const SourceMap& map, const Package& package, const Resolution& resolution) noexcept;

    // The member of that name that the declaration of a type holds: a field, a method or a case.
    [[nodiscard]] std::optional<SymbolId> member_of(SymbolId type, std::string_view name) const;
    // Built-ins, the same module, or pub.
    [[nodiscard]] bool is_visible(SymbolId symbol, ModuleId from) const noexcept;
    // The symbol itself, or the end of its chain for a type alias; nullopt for a chain with no end.
    [[nodiscard]] std::optional<SymbolId> unaliased(SymbolId type) const;
    // nullopt for a symbol that is no alias, and for a chain with no end.
    [[nodiscard]] std::optional<AliasTarget> alias_target(SymbolId alias) const;
    // The symbol that the path of a named type resolved to: an import is followed, an alias is not.
    // nullopt for an array type and for an unresolved path.
    [[nodiscard]] std::optional<SymbolId> written_type(ModuleId module, TypeId type) const noexcept;
    // nullopt for a duplicate method, which is not resolved.
    [[nodiscard]] std::optional<Signature> function(ModuleId module, FnId fn) const;
    // The symbol that the module declares at that site, with the position in its list as index.
    [[nodiscard]] std::optional<SymbolId> declared(ModuleId module, SymbolKind kind,
                                                   SymbolSite site, std::uint32_t index = 0) const;
    // The base type of the target of an impl, aliases followed.
    [[nodiscard]] std::optional<SymbolId> impl_target(ModuleId module, ImplId impl) const noexcept;
    // Whether only impls with type arguments, or of an array type, supply a method of that name for
    // a base type.
    [[nodiscard]] bool generic_impl_supplies(SymbolId type, std::string_view name) const;
    // Any built-in type, hidden ones included.
    [[nodiscard]] std::optional<SymbolId> builtin(std::string_view name) const;
    // The constraints written on a generic parameter, in order: each an interface or a built-in
    // constraint (Copy, Ordered). A path that resolved to neither is left out.
    [[nodiscard]] std::vector<SymbolId> constraints_of(SymbolId generic_param) const;
    // The method signatures of an interface, in the order written. A signature that repeats the
    // name of an earlier one is not resolved, and is left out.
    [[nodiscard]] std::vector<SymbolId> interface_methods(SymbolId interface) const;

private:
    std::reference_wrapper<const SourceMap> map_;
    std::reference_wrapper<const Package> package_;
    std::reference_wrapper<const Resolution> resolution_;
};

}  // namespace nex::names
