// Names in type positions (slice 4 spec, Name lookup): written types, the paths of constraints and
// interfaces, and the chains of type aliases. A type position is read as generic parameters, then
// the module namespace, then the prelude. Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace nex::names::detail {

struct Context;
enum class Placement : std::uint8_t;

// The built-in type of every "[T; n]".
inline constexpr std::string_view kArrayTypeName{"[T; n]"};

struct TypeScope {
    std::vector<SymbolId> generics;  // searched last to first
};

// Resolves every named type under root, with an explicit stack. Each segment of its path is a use;
// NX0301 and NX0302 are reported with the placement. Returns the length expressions of the array
// types, in source order, unresolved.
[[nodiscard]] std::vector<ExprId> resolve_type(Context& context, ModuleId module, TypeId root,
                                               const TypeScope& scope, Placement placement);

// The path of a constraint, a conformance or the interface of an impl. An interface or a built-in
// constraint resolves, another kind of name is deferred as wrong_kind, and a name that does not
// exist is NX0301.
[[nodiscard]] Outcome resolve_constraint(Context& context, ModuleId module, const Path& path,
                                         const TypeScope& scope);

// The symbol that the path of a named type resolved to, an alias not followed; nullopt for an array
// type, an unresolved path or a type node that was never resolved.
[[nodiscard]] std::optional<SymbolId> named_type_symbol(const Context& context, ModuleId module,
                                                        TypeId type) noexcept;

// What a chain of aliases comes to: the type, and the last written type of the chain.
struct AliasEnd {
    SymbolId type;
    ModuleId module;
    TypeId node;
};

// Follows the chain of every type alias of the package once, with a loop, and keeps each end. It
// comes after the alias targets are resolved.
void cache_alias_ends(Context& context);

// The end of the chain of a type alias, as cache_alias_ends found it; nullopt for a cycle, an
// unresolved target or a symbol that is no alias. An array type ends a chain at the built-in array
// type.
[[nodiscard]] std::optional<AliasEnd> follow_aliases(const Context& context, SymbolId alias);

}  // namespace nex::names::detail
