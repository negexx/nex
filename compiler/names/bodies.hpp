// Stage 7 (slice 4 spec, Check stages): the names in function, method and test bodies, constant
// initializers, field defaults and compile-time asserts, and the array lengths that signatures
// left. Internal to nex_names.
#pragma once

#include "names/context.hpp"

namespace nex::names::detail {

// The pending array lengths of stage 5, in module scope, each with its placement. It comes before
// the gate of stage 6, and it first gives the fields, the constants and expect their known types,
// reporting nothing for them.
void resolve_signature_lengths(Context& context);

// Stage 7. It comes after resolve_signature_lengths.
void resolve_bodies(Context& context);

}  // namespace nex::names::detail
