// The LLVM target that Nex generates code for. Internal to nex_llvm and its tests.
#pragma once

#include "llvm/native.hpp"

#include <expected>
#include <memory>
#include <string>

namespace llvm {
class TargetMachine;
}  // namespace llvm

namespace nex::native {

// The machine for Windows x86-64 on any processor of that architecture. The error is LLVM's reason
// why it has no such target.
[[nodiscard]] std::expected<std::unique_ptr<llvm::TargetMachine>, std::string>
make_target_machine(Profile profile);

}  // namespace nex::native
