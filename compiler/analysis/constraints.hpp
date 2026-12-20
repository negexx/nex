// The constraints of generic parameters (slice 6 spec, Type constraints): what a parameter
// declares, by the names that the resolver bound. Internal to nex_analysis.
#pragma once

#include "names/resolution.hpp"

#include <map>
#include <vector>

namespace nex::analysis::detail {

struct Context;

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

// The constraints of a generic parameter, found once and then kept. A path that is no constraint
// (NX0401) is not one of them.
[[nodiscard]] const ParamConstraints& constraints_of(Context& context,
                                                     names::SymbolId generic_param);

}  // namespace nex::analysis::detail
