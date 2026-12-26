#include "llvm/target.hpp"

#include "llvm/native.hpp"

#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Triple.h>

#include <expected>
#include <memory>
#include <optional>
#include <string>

namespace nex::native {
namespace {

// LLVM keeps its targets in a global list. The first caller fills it.
void register_target() {
    [[maybe_unused]] static const bool registered = [] {
        LLVMInitializeX86TargetInfo();
        LLVMInitializeX86Target();
        LLVMInitializeX86TargetMC();
        LLVMInitializeX86AsmPrinter();
        return true;
    }();
}

}  // namespace

std::expected<std::unique_ptr<llvm::TargetMachine>, std::string>
make_target_machine(Profile profile) {
    register_target();
    const llvm::Triple triple("x86_64-pc-windows-msvc");
    std::string error;
    const llvm::Target* const target = llvm::TargetRegistry::lookupTarget(triple, error);
    if (target == nullptr) {
        return std::unexpected(error);
    }
    const llvm::CodeGenOptLevel level =
        profile == Profile::release ? llvm::CodeGenOptLevel::Default : llvm::CodeGenOptLevel::None;
    std::unique_ptr<llvm::TargetMachine> machine(target->createTargetMachine(
        triple, "x86-64", "", llvm::TargetOptions(), std::nullopt, std::nullopt, level));
    if (machine == nullptr) {
        return std::unexpected("LLVM cannot generate code for " + triple.str());
    }
    return machine;
}

}  // namespace nex::native
