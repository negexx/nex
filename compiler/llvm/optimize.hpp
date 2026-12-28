// LLVM's passes over the IR of a module. Internal to nex_llvm.
#pragma once

#include "llvm/native.hpp"

namespace llvm {
class Module;
class TargetMachine;
}  // namespace llvm

namespace nex::native {

// Runs LLVM's standard pipeline for the machine: O2 for release, and for debug O0, which has only
// the passes that LLVM requires. The module must verify, and its triple and data layout must be
// those of the machine.
void optimize(llvm::Module& module, llvm::TargetMachine& machine, Profile profile);

}  // namespace nex::native
