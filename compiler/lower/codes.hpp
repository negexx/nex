// The diagnostic codes of the lowering. Each has a row in docs/contracts.md.
#pragma once

#include "support/diagnostic.hpp"

namespace nex::lower {

// A limit of this compiler, as NX0104 is: a construct that has no IR yet.
inline constexpr DiagnosticCode kNotLowered = DiagnosticCode::code<1001>();
// A main that no program can start at. Only a lowering for nex build looks for it.
inline constexpr DiagnosticCode kInvalidMain = DiagnosticCode::code<1003>();
// An @export that breaks a rule of the attribute. Only a lowering for nex build looks for it.
inline constexpr DiagnosticCode kInvalidExport = DiagnosticCode::code<1004>();

}  // namespace nex::lower
