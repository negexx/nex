// Names in type positions (slice 4 spec, Name lookup): written types, the paths of constraints and
// interfaces, and the chains of type aliases. A type position is read as generic parameters, then
// the module namespace, then the prelude. Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/alias_chain.hpp"
#include "names/generic_scope.hpp"
#include "names/local_scopes.hpp"
#include "names/pending.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace nex::names::detail {

struct Context;
struct Tables;
enum class Placement : std::uint8_t;

// The built-in type of every "[T; n]".
inline constexpr std::string_view kArrayTypeName{"[T; n]"};

// The values that a body has in scope where it writes a type: its locals and parameters, and the
// fields of its type in a method with a receiver. A value is no type, but its name is declared.
struct ValueScope {
    std::reference_wrapper<const LocalScopes> locals;
    std::optional<SymbolId> self_type;  // of a method with a receiver, when it is known
};

// What one segment of a path names. The error is what to report, and there is nothing for a
// poisoned binding.
using Step = std::expected<SymbolId, std::optional<Pending>>;

// A further segment of a path: a member of the module that the segment before it names.
[[nodiscard]] Step module_step(const Context& context, ModuleId module, SymbolId before, Span name);

// What the last segment looked up names, and that segment.
struct PathEnd {
    SymbolId symbol;
    Span name;
};

// Looks the first length segments of a path up from left to right, the first one in a type position
// and the others as members of modules. Each one before the last is a path use. A segment that
// fails is reported and recorded, the last one with last_kind, and ends the lookup. The use of the
// last one is the caller's. A first segment that names one of the values, and no type or module, is
// not a type.
[[nodiscard]] std::optional<PathEnd>
look_up_path(Context& context, ModuleId module, const Path& path, std::size_t length,
             const TypeScope& scope, UseKind last_kind, Placement placement,
             const std::optional<ValueScope>& values = std::nullopt);

// Resolves every named type under root, with an explicit stack. Each segment of its path is a use;
// NX0301 and NX0302 are reported with the placement. Returns the length expressions of the array
// types, in source order, unresolved.
[[nodiscard]] std::vector<ExprId>
resolve_type(Context& context, ModuleId module, TypeId root, const TypeScope& scope,
             Placement placement, const std::optional<ValueScope>& values = std::nullopt);

// The path of a constraint, a conformance or the interface of an impl. An interface or a built-in
// constraint resolves, another kind of name is deferred as wrong_kind, and a name that does not
// exist is NX0301.
[[nodiscard]] Outcome resolve_constraint(Context& context, ModuleId module, const Path& path,
                                         const TypeScope& scope);

// The symbol that the path of a named type resolved to, an alias not followed; nullopt for an array
// type, an unresolved path or a type node that was never resolved.
[[nodiscard]] std::optional<SymbolId> named_type_symbol(const Context& context, ModuleId module,
                                                        TypeId type) noexcept;
[[nodiscard]] std::optional<SymbolId> named_type_symbol(const Tables& tables, ModuleId module,
                                                        TypeId type) noexcept;

// Whether the written type is a named type with type arguments.
[[nodiscard]] bool has_type_arguments(const Context& context, ModuleId module, TypeId type);

// The end of a chain of aliases, which is also what Queries::alias_target gives (queries.hpp).
using AliasEnd = AliasTarget;

// What a written type comes to as one link of a chain: the alias that it names, or the end that it
// is, or neither when it does not resolve. An array type ends a chain at the built-in array type.
[[nodiscard]] ChainStep<std::optional<AliasEnd>> written_step(const Context& context,
                                                              ModuleId module, TypeId written);

// Follows the chain of every type alias of the package once, with a loop, and keeps each end. It
// comes after the alias targets are resolved.
void cache_alias_ends(Context& context);

// The end of the chain of a type alias, as cache_alias_ends found it; nullopt for a cycle, an
// unresolved target or a symbol that is no alias. An array type ends a chain at the built-in array
// type.
[[nodiscard]] std::optional<AliasEnd> follow_aliases(const Context& context, SymbolId alias);
[[nodiscard]] std::optional<AliasEnd> follow_aliases(const Tables& tables, SymbolId alias);

// The symbol itself, or the end of its chain for a type alias; nullopt for a chain with no end.
[[nodiscard]] std::optional<SymbolId> unaliased(const Context& context, SymbolId type);
[[nodiscard]] std::optional<SymbolId> unaliased(const Tables& tables, const Resolution& resolution,
                                                SymbolId type);

// The numeric built-in type that the symbol names, aliases followed: a call of it is a conversion
// whose type is known.
[[nodiscard]] std::optional<SymbolId> numeric_type_of(const Context& context, SymbolId type);

// Whether the symbol names a scalar, a numeric type or bool: each one can be called, as the
// conversion T(x).
[[nodiscard]] bool names_scalar_type(const Context& context, SymbolId type);

}  // namespace nex::names::detail
