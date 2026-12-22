// What a generic declaration does with its type parameters, as far as results go (slice 6 spec, A
// Result as a type argument; plan decision S9). The body of a generic declaration is checked once
// more for result handling with every value of an unconstrained parameter counted as a Result; its
// drops are conditions on the parameter. A use that binds a conditioned parameter to a Result is
// NX0501. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"

namespace nex::analysis::detail {

// Whether a value of this generic parameter counts as a Result in the bodies that have it in scope:
// it is not Ordered, since a Result never is. A parameter that names an interface counts: an impl
// can make a Result conform. A Copy parameter counts: a Result of Copy parts is Copy.
[[nodiscard]] bool counts_as_result(Context& context, TypeRef parameter);

// After the bodies: propagates the drops that they recorded through the generic_uses and
// generic_types of every module, and reports NX0501. Each (use, conditioned position) pair is
// visited once, and no walk recurses.
void solve_conditions(Context& context);

}  // namespace nex::analysis::detail
