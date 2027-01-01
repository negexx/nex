// The structs with a drop block that constants would build (ADR 0057, rows 32 to 35). Internal to
// nex_analysis.
#pragma once

namespace nex::analysis::detail {

struct Context;
class Evaluator;

// NX0701 at each struct literal that makes a struct with a drop block while an expression is
// evaluated: a constant has no end at which the block could run. A literal makes what its fields
// make, those that it leaves to their defaults too, read or not. Each expression that was evaluated
// is reported once, and one that is no constant is reported already. Everything is typed by now.
void check_constant_blocks(Context& context, const Evaluator& evaluator);

}  // namespace nex::analysis::detail
