// The nex build command. So far it only refuses: without the native backend it names the switch
// that enables it, and with the backend it says that the command is not available yet. Which of the
// two this build is comes from CMake (native_build_config.hpp), not from the code under test.
#include "native_build_config.hpp"
#include "nex/backend.hpp"
#include "nex/build.hpp"
#include "nex/check.hpp"

#include <gtest/gtest.h>

#include <string_view>
#include <vector>

namespace {

constexpr std::string_view kRefusal{
    nex_test::kBuiltWithLlvm
        ? "nex: build is not available yet\n"
        : "nex: build needs the native backend: configure with NEX_ENABLE_LLVM=ON\n"};

TEST(BuildCommand, TheBackendIsAvailableExactlyWhenLlvmIsBuiltIn) {
    EXPECT_EQ(nex::backend_available(), nex_test::kBuiltWithLlvm);
}

// Every form, the IR one too, and a path that does not exist: nothing is read before the refusal.
TEST(BuildCommand, EveryFormIsRefusedWithStatusTwo) {
    const std::vector<std::vector<std::string_view>> forms{
        {"build"},
        {"build", "missing.nex"},
        {"build", "--emit=ir", "missing.nex"},
        {"build", "--release", "-o", "out.exe", "missing"},
    };
    for (const std::vector<std::string_view>& form : forms) {
        const nex::CheckRun run = nex::run_build(form);
        EXPECT_EQ(run.status, 2);
        EXPECT_EQ(run.out, "");
        EXPECT_EQ(run.err, kRefusal);
    }
}

}  // namespace
