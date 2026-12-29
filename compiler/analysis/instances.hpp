// The instance step, which follows the check of the bodies. Internal to nex_analysis.
#pragma once

namespace nex::analysis::detail {

struct Context;
class BindingEngine;
class Signatures;

// Lists in Analysis::instances the generic declarations that the roots reach, in the order they are
// reached, from the uses that the checker recorded. NX0605 past kMaxInstances. It lists nothing
// where a diagnostic has been reported already.
void list_instances(Context& context, Signatures& signatures, BindingEngine& engine);

}  // namespace nex::analysis::detail
