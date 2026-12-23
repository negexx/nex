// Views in declarations and written types (slice 8, ADR 0017 and ADR 0019): NX0208 for a view or a
// view holder where none may be, and NX0206 for a ViewMut result with no edit origin. Internal to
// nex_analysis.
#pragma once

#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// The parameter that a returned view is borrowed from: the receiver where self is set.
struct Origin {
    std::uint32_t parameter{};  // in the order written
    bool self{};
};

// Which parameters of a signature a returned view can be borrowed from (reference, Origin of a
// returned view), in the order written, and whether the receiver is one of them.
struct EligibleOrigins {
    std::vector<bool> parameters;
    bool self{};
};

// The origin that the from clause names, or else the one that is eligible. nullopt where what the
// clause names is not eligible, and where there is no clause and not exactly one that is.
[[nodiscard]] std::optional<Origin> effective_origin(const Context& context, names::ModuleId module,
                                                     const FnSignature& signature,
                                                     const EligibleOrigins& eligible);

// Whether a struct or enum holds its generic parameter at that position by value.
using HeldByValue = std::function<bool(names::SymbolId, std::size_t)>;

// Judges the signatures, the fields, the payloads and the targets of aliases and impls, whose types
// are declared and whose type arguments are checked: what is reported there already is not reported
// again. A report rejects the signatures. view_holders are the structs that hold a view other than
// through an enum payload or a type argument: one there is reported there, and not again where a
// struct that has it is named.
void check_view_headers(Context& context, const std::set<names::SymbolId>& view_holders,
                        const HeldByValue& held_by_value);

// Judges the types that are written in bodies and on constants, and those that constants without an
// annotation have, once the bodies are typed. The signatures have been accepted.
void check_written_views(Context& context);

}  // namespace nex::analysis::detail
