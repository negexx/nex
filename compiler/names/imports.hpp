// Stage 4, the imports (slice 4 spec, Imports). Internal to nex_names.
#pragma once

#include "names/context.hpp"

namespace nex::names::detail {

// Resolves every import and re-export: the targets of the import bindings, the uses of module paths
// and items, and the dependency edges. Reports NX0301, NX0302 and NX0305. It runs after the
// declarations are collected.
void resolve_imports(Context& context);

}  // namespace nex::names::detail
