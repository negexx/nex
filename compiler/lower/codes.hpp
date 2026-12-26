// The diagnostic code of the lowering. It has a row in docs/contracts/diagnostic-codes.md.
#pragma once

#include "support/diagnostic.hpp"

namespace nex::lower {

// A limit of this compiler, as NX0104 is: a construct that has no IR yet.
inline constexpr DiagnosticCode kNotLowered = DiagnosticCode::code<1001>();

}  // namespace nex::lower
