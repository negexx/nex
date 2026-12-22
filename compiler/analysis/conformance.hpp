// Declared conformances (slice 6 spec, Conformance): which types declare which interfaces, and
// whether the methods of a type implement what the interface asks. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// One `: I` clause of a struct or an enum, or one `impl I for` declaration.
struct DeclaredConformance {
    names::ModuleId module;
    Span at;                               // the name of the interface, where it is reported
    std::optional<names::SymbolId> named;  // what the name resolved to; nullopt where it is none
    bool built_in{};                       // Copy or Ordered, which no type declares (NX0604)
    TypeRef type;     // the struct or enum in its own declaration, or the target of the impl
    bool exact{};     // an impl for one instance or one array type: it holds for that type only
    bool repeated{};  // an earlier declaration of this interface holds for the same type (NX0303)
    std::optional<ImplId> impl;  // the impl that declares it, which has methods of its own
};

// What is declared, found once when first asked, in the order of the declarations, and what has
// been answered since.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
struct Conformances {
    bool built{};
    std::vector<DeclaredConformance> declared;
    // The interface with the struct, the enum or the built-in type that declares it for all its
    // instances, and with the one type that an exact impl declares it for.
    std::map<std::pair<names::SymbolId, names::SymbolId>, std::uint32_t> whole;
    std::map<std::pair<names::SymbolId, TypeRef>, std::uint32_t> exact;
    // The interface with the type of every declaration, whole or exact, that has been noted.
    std::set<std::pair<names::SymbolId, names::SymbolId>> owners;
    // implementation(), by type and interface method.
    std::map<std::pair<TypeRef, names::SymbolId>, std::optional<Target>> implemented;
};

// Whether the type declares the interface: a generic parameter by its constraints, a struct or
// enum by its conformance clause or an impl for its symbol, an instance, array or built-in type by
// an impl for that exact type. A broken conformance still counts.
[[nodiscard]] bool conforms(Context& context, TypeRef type, names::SymbolId interface);
// The method that implements the interface method for the type: of its body, of an impl, or a
// built-in member (Target::builtin_member). nullopt where none matches.
[[nodiscard]] std::optional<Target> implementation(Context& context, TypeRef type,
                                                   names::SymbolId interface_method);
// Whether two signatures of interface methods are one: the same receiver, parameters, modes,
// result, `throws` and generic parameters, as a conformance compares them. One that is not known is
// the same as any.
[[nodiscard]] bool same_signature(Context& context, names::SymbolId first, names::SymbolId second);
// Checks every declared conformance: NX0603, NX0302, NX0303 (spec, Conformance), and NX0604 for a
// conformance to Copy or Ordered.
void check_conformances(Context& context);

}  // namespace nex::analysis::detail
