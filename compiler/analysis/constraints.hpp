// The constraints of generic parameters (slice 6 spec, Type constraints): what a parameter
// declares, by the names that the resolver bound, and whether a use of a generic declaration meets
// them. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;
enum class Placement : std::uint8_t;

// What one generic parameter declares: the built-in constraints as flags, and the interfaces in the
// order written.
struct ParamConstraints {
    bool copy{};
    bool ordered{};
    std::vector<names::SymbolId> interfaces;  // in the order written
};

// What constraints_of has answered, by generic parameter. An entry is never moved, so a reference
// to one stays valid.
using ConstraintMemo = std::map<names::SymbolId, ParamConstraints>;

// A generic parameter that declares a constraint, and where its argument is in a use.
struct Constrained {
    std::uint32_t position{};  // in the list of type arguments that the parameter belongs to
    names::SymbolId parameter;
};

// The positions of a declaration that a use checks, found once for each declaration.
struct DeclarationPositions {
    bool generic{};                  // a user-declared declaration with type parameters
    std::vector<Constrained> owner;  // of the struct or enum, in GenericUse::type_arguments
    std::vector<Constrained> own;    // of the function or method, in GenericUse::arguments
};

// A written type with type arguments, which is checked once the declarations are typed.
struct PendingWritten {
    names::ModuleId module;
    TypeId type;
    TypeRef typed;
    Placement placement{};
};

// What the checks of uses have found and kept.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
struct UseChecks {
    std::map<names::SymbolId, DeclarationPositions> positions;
    // Whether a type or a list holds a view, by TypeRef and by ListRef: 0 not found, 1 no, 2 yes.
    std::vector<std::uint8_t> view_types;
    std::vector<std::uint8_t> view_lists;
    // For copies_allocator, likewise: whether an Option or a Result holds an Allocator, whether it
    // is Copy where its type parameters are, and whether a list has an element that is refused. The
    // stacks are kept, so that a walk allocates once.
    std::vector<std::uint8_t> allocator_types;
    std::vector<std::uint8_t> copy_types;
    std::vector<std::uint8_t> allocator_lists;
    std::vector<TypeRef> allocator_type_stack;
    std::vector<ListRef> allocator_list_stack;
    // The written types of the declarations, which wait for the conformance table, and those
    // checked, by module and TypeId.
    std::vector<PendingWritten> pending;
    std::set<std::pair<std::uint32_t, std::uint32_t>> written;
    bool armed{};  // the pending ones are checked: a written type is now checked as it is typed
};

// The constraints of a generic parameter, found once and then kept. A path that is no constraint
// (NX0401) is not one of them.
[[nodiscard]] const ParamConstraints& constraints_of(Context& context,
                                                     names::SymbolId generic_param);

// Whether the type meets every constraint that the generic parameter declares: where it does not, a
// use that binds it is NX0601 already.
[[nodiscard]] bool meets_constraints(Context& context, TypeRef type, names::SymbolId generic_param);

// Whether the own arguments of the use hold no view and no allocator, and meet the constraints of
// their parameters: where they do not, the use is NX0602 or NX0601 already.
[[nodiscard]] bool takes_own_arguments(Context& context, const GenericUse& use);

// View, ViewMut, str, an enum with a view payload, a struct or enum given a view as a type
// argument, or an Option or Result of one. Found once
// per type and per list node, iteratively.
[[nodiscard]] bool view_bearing(Context& context, TypeRef type);
[[nodiscard]] bool view_bearing(Context& context, ListRef list);

// Whether the type is `Allocator`, or is `Copy` and holds one through `Option` and `Result`, a type
// parameter in them counted as `Copy`, or an element of the list does (ADR 0050, row 10): no type
// argument but of those two. Found once per type and per list node, iteratively.
[[nodiscard]] bool copies_allocator(Context& context, TypeRef type);
[[nodiscard]] bool copies_allocator(Context& context, ListRef list);

// S7: NX0602, else NX0601, at `at` for the positions of the use that it binds itself: all of them,
// or the own ones where the owner comes from a receiver or a type that is written elsewhere. False
// when one is reported. A position that holds error, or what is not solved, is skipped. A report
// at a signature place rejects the signatures.
bool check_use(Context& context, names::ModuleId module, Span at, const GenericUse& use,
               bool owner_from_receiver, Placement placement);

// The view and allocator rules for a type argument of the built-in of that name, which declares no
// constraint: NX0602 at `at`. A type that is in error or not solved is skipped.
void check_built_in_argument(Context& context, names::ModuleId module, Span at, TypeRef type,
                             std::string_view name);

// A written type with type arguments, of a struct, an enum, `Vec`, `View` or `ViewMut`: checked
// where it is written, and once, at its own place. Before the declarations are typed it waits for
// check_pending_written.
void note_written(Context& context, names::ModuleId module, TypeId type, TypeRef typed,
                  Placement placement);

// Checks the written types that waited, and those that follow are checked as they are typed.
void check_pending_written(Context& context);

}  // namespace nex::analysis::detail
