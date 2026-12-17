// Stage 4, the import cycles (slice 4 spec, Imports). Internal to nex_names.
#pragma once

#include "names/context.hpp"

namespace nex::names::detail {

// One NX0304 for each strongly connected set of package modules that has a cycle, from the
// dependency edges that resolve_imports made.
void report_cycles(Context& context);

}  // namespace nex::names::detail
