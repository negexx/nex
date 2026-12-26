// The target machine of the native backend, for both build profiles.
#include "llvm/native.hpp"
#include "llvm/target.hpp"

#include <gtest/gtest.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/TargetParser/Triple.h>

#include <array>

namespace nex::native {
namespace {

constexpr std::array kProfiles{Profile::debug, Profile::release};

TEST(NativeTarget, IsWindowsX64) {
    for (const Profile profile : kProfiles) {
        const auto machine = make_target_machine(profile);
        ASSERT_TRUE(machine.has_value()) << machine.error();
        EXPECT_EQ((*machine)->getTargetTriple().str(), "x86_64-pc-windows-msvc");
    }
}

// The layout recorded in docs/architecture.md, which Nex's own type layout must agree with.
TEST(NativeTarget, HasTheRecordedDataLayout) {
    for (const Profile profile : kProfiles) {
        const auto machine = make_target_machine(profile);
        ASSERT_TRUE(machine.has_value()) << machine.error();
        EXPECT_EQ(
            (*machine)->createDataLayout().getStringRepresentation(),
            "e-m:w-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128");
    }
}

// Code runs on every x86-64 processor, not only on one like the host.
TEST(NativeTarget, UsesTheGenericProcessor) {
    for (const Profile profile : kProfiles) {
        const auto machine = make_target_machine(profile);
        ASSERT_TRUE(machine.has_value()) << machine.error();
        EXPECT_EQ((*machine)->getTargetCPU().str(), "x86-64");
        EXPECT_EQ((*machine)->getTargetFeatureString().str(), "");
    }
}

TEST(NativeTarget, OptimizesReleaseOnly) {
    const auto debug = make_target_machine(Profile::debug);
    ASSERT_TRUE(debug.has_value()) << debug.error();
    EXPECT_EQ((*debug)->getOptLevel(), llvm::CodeGenOptLevel::None);
    const auto release = make_target_machine(Profile::release);
    ASSERT_TRUE(release.has_value()) << release.error();
    EXPECT_EQ((*release)->getOptLevel(), llvm::CodeGenOptLevel::Default);
}

}  // namespace
}  // namespace nex::native
