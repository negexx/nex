// The types of declarations: every written type, the signatures of functions and methods, the
// fields, payloads and alias targets, and the cycles of containment and of aliases (slice 5 spec,
// R8, R14 and E4a). Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;
struct LengthUnit;
enum class Placement : std::uint8_t;

// The signature of a function or method that has a body.
struct FnTypes {
    std::vector<TypeRef> params;    // in the order written
    std::vector<AccessMode> modes;  // of the parameters
    TypeRef result;                 // void when no result is written
    std::optional<TypeRef> throws;
    // Of a method that is declared in the body of a struct: the struct.
    std::optional<names::SymbolId> owner = std::nullopt;
    // The word before the fn: none where there is none, which reads the receiver, and for a
    // function that is not a method. Conformance compares it (slice 6, S13).
    Receiver receiver = Receiver::none;
};

// What the declarations say, for the later stages.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct DeclaredTypes {
    // The type of every written type typed so far, by module and TypeId.
    std::vector<std::vector<std::optional<TypeRef>>> written;
    // By SymbolId: a parameter, a field, a self, a constant annotation, the target of a type
    // alias, and a struct or enum itself (generic ones over their own parameters).
    std::vector<std::optional<TypeRef>> symbols;
    std::map<names::SymbolId, FnTypes> functions;              // by function or method
    std::map<names::SymbolId, std::vector<TypeRef>> payloads;  // by enum case
    // The methods of impls whose target has type arguments or is an array, by that exact type and
    // the name (S6): names holds them apart from the members of the type. A method that takes the
    // name of another member of the type is NX0303 and is not here.
    std::map<std::pair<TypeRef, std::string_view>, names::SymbolId> exact_methods;
    // The signatures of the methods of interfaces, by the method symbol. They have no body, so they
    // are not in functions: a call of one is not a call of an implementation.
    std::map<names::SymbolId, FnTypes> interface_methods;
    // The structs and enums that hold a view in a field or payload, or hold a type that does, with
    // what their type arguments hold left out (slice 6 spec, Type constraints).
    std::set<names::SymbolId> view_holders;
    // The structs and enums that contain borrowable storage (reference, Borrowable storage): a
    // view, a str, an array, a Buffer or a String in a field or payload, directly or through
    // Option, Result, a struct or enum, or a type argument that is held by value. A bare T holds
    // none.
    std::set<names::SymbolId> borrowable_holders;
};

// The type of a written type, a body annotation included: the one function that types them, so R14
// and E4a hold everywhere. It is typed once, and what is wrong with it is reported then, with the
// placement. It is iterative. A type with an error in it is error. An array whose length reads
// what has no type is handed_off.
[[nodiscard]] TypeRef type_of_written(Context& context, names::ModuleId module, TypeId type,
                                      Placement placement);

// Whether names holds the methods of an impl for this target apart from the members of its type:
// it has type arguments or is an array, and is known. The target of an impl that names the
// parameters of its type is not an exact one.
[[nodiscard]] bool is_exact_target(const TypeTable& types, TypeRef target);

// Types the aliases, then every signature, field, payload and impl target, and reports the cycles.
void declare_types(Context& context);

// Types the written type of the unit, once what its length needs is typed, and gives it to what
// takes it.
void resolve_unit(Context& context, const LengthUnit& unit);

// The type of the symbol as DeclaredTypes::symbols says; nullopt for one with no declared type,
// such as a constant without an annotation or a local.
[[nodiscard]] std::optional<TypeRef> declared_type(const Context& context, names::SymbolId symbol);
// The signature of a function or method that has a body.
[[nodiscard]] std::optional<std::reference_wrapper<const FnTypes>>
fn_types(const Context& context, names::SymbolId function);
// The symbol whose namespace holds the members of a type: the struct or enum itself, the built-in
// type of the kind, and a single one for every array. nullopt for a type with no members.
[[nodiscard]] std::optional<names::SymbolId> type_owner(const Context& context, TypeRef type);
// The payload types of an enum case, in order; empty for a case with none.
[[nodiscard]] std::span<const TypeRef> payload_types(const Context& context,
                                                     names::SymbolId enum_case);

}  // namespace nex::analysis::detail
