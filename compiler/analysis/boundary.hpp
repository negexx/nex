// What crosses a module boundary (ADR 0041): the types that a public signature may name, the
// modules whose impls a module relies on, and the checked interface. Internal to nex_analysis.
#pragma once

#include "analysis/constant_table.hpp"

namespace nex::analysis::detail {

struct Context;

// NX0307: a public signature names a type or an interface that a caller cannot name. Runs once the
// declarations and the constants are typed.
void check_public_signatures(Context& context);

// Fills Analysis::impl_edges, once the bodies are typed.
void record_impl_edges(Context& context);

// Fills Analysis::checked_interface, once the bodies are typed and their conditions solved. The
// constants are those of the walker.
void render_checked_interface(Context& context, const ConstantTable& constants);

}  // namespace nex::analysis::detail
