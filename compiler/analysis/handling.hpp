// Result handling: every Result is handled on every path that leaves its scope normally or by
// return (slice 5 spec, R10), and a Result has no members (R11). Internal to nex_analysis.
#pragma once

#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <span>

namespace nex::analysis::detail {

// Checks one body, whose parts are typed. owned: its take parameters that hold a Result.
void check_handling(Context& context, names::ModuleId module, const FnBody& body,
                    std::span<const names::SymbolId> owned = {});

}  // namespace nex::analysis::detail
