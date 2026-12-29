// The nex build command up to where the native backend starts: its arguments, the refusal of a nex
// that was built without the backend, and the name of the package. Which of the two this build is
// comes from CMake (native_build_config.hpp), not from the code under test. What it builds is
// tested in tests/native/build_test.cpp.
#include "native_build_config.hpp"
#include "nex/backend.hpp"
#include "nex/build.hpp"
#include "nex/check.hpp"
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kRefusal{
    "nex: build needs the native backend: configure nex with the CMake preset clang-cl-native, "
    "which sets NEX_ENABLE_LLVM=ON\n"};
constexpr std::string_view kUsageLine{
    "usage: nex build [--release] [--emit=ir|asm|llvm-ir] [-o <path>] <path>\n"};

TEST(BuildCommand, TheBackendIsAvailableExactlyWhenLlvmIsBuiltIn) {
    EXPECT_EQ(nex::backend_available(), nex_test::kBuiltWithLlvm);
}

// Without the backend every form is refused, the IR one too, and nothing is read before.
TEST(BuildCommand, AWrongFormHasStatusTwoAndTheReason) {
    struct Form {
        std::vector<std::string_view> arguments;
        std::string_view reason;
    };

    const auto forms = std::to_array<Form>({
        {.arguments = {"build"}, .reason = "missing file"},
        {.arguments = {"build", "-o"}, .reason = "missing value for -o"},
        {.arguments = {"build", "-o", "", "a.nex"}, .reason = "missing value for -o"},
        {.arguments = {"build", "-o", "a.exe"}, .reason = "missing file"},
        {.arguments = {"build", "-o", "a.exe", "-o", "b.exe", "a.nex"},
         .reason = "-o given more than once"},
        {.arguments = {"build", "a.nex", "-o", "a.exe"}, .reason = "-o must come before the file"},
        {.arguments = {"build", "a.nex", "b.nex"}, .reason = "more than one file given"},
        {.arguments = {"build", "-oa.exe", "a.nex"}, .reason = "unknown option '-oa.exe'"},
        {.arguments = {"build", "--json", "a.nex"}, .reason = "unknown option '--json'"},
        {.arguments = {"build", "--release"}, .reason = "missing file"},
        {.arguments = {"build", "--release", "-o", "a.exe", "--release", "a.nex"},
         .reason = "--release given more than once"},
        {.arguments = {"build", "a.nex", "--release"},
         .reason = "--release must come before the file"},
        {.arguments = {"build", "--release=yes", "a.nex"},
         .reason = "unknown option '--release=yes'"},
        {.arguments = {"build", "--emit"}, .reason = "unknown option '--emit'"},
        {.arguments = {"build", "--emit=ir", "--emit=asm", "a.nex"},
         .reason = "--emit given more than once"},
        {.arguments = {"build", "--emit=ir", "--emit=ir", "a.nex"},
         .reason = "--emit given more than once"},
        {.arguments = {"build", "a.nex", "--emit=ir"},
         .reason = "--emit must come before the file"},
        {.arguments = {"build", "--emit=exe", "a.nex"},
         .reason = "invalid value for --emit: 'exe'"},
        {.arguments = {"build", "--emit=", "a.nex"}, .reason = "invalid value for --emit: ''"},
        {.arguments = {"build", "--emit=asm"}, .reason = "missing file"},
        {.arguments = {"build", "--emit=ir", "-o", "a.exe", "a.nex"},
         .reason = "--emit cannot be used with -o"},
        {.arguments = {"build", "-o", "a.exe", "--emit=llvm-ir", "a.nex"},
         .reason = "--emit cannot be used with -o"},
    });
    for (const auto& [arguments, reason] : forms) {
        const nex::CheckRun run = nex::run_build(arguments);
        EXPECT_EQ(run.status, 2) << reason;
        EXPECT_EQ(run.out, "") << reason;
        EXPECT_EQ(run.err, nex_test::kBuiltWithLlvm ? std::format("nex: {}\n{}", reason, kUsageLine)
                                                    : std::string{kRefusal});
    }
}

void expect_same(const nex::CheckRun& run, const nex::CheckRun& other) {
    EXPECT_EQ(run.status, other.status);
    EXPECT_EQ(run.out, other.out);
    EXPECT_EQ(run.err, other.err);
}

// On either side of -o, the option lets the build go on to the file, which is not there.
TEST(BuildCommand, AReleaseReadsTheSameFile) {
    const nex_test::TempDirectory directory;
    const std::string missing = directory.file("missing.nex");
    const std::string output = directory.file("a.exe");
    const nex::CheckRun debug =
        nex::run_build(std::to_array<std::string_view>({"build", "-o", output, missing}));
    EXPECT_NE(debug.status, 0);
    EXPECT_FALSE(debug.err.contains(kUsageLine)) << debug.err;
    for (const auto& arguments :
         {std::to_array<std::string_view>({"build", "--release", "-o", output, missing}),
          std::to_array<std::string_view>({"build", "-o", output, "--release", missing})}) {
        expect_same(nex::run_build(arguments), debug);
    }
}

// An emit form takes the same file, wherever --release stands and whichever form it is. The
// file is missing, so the run stops at the reading, with the diagnostic.
TEST(BuildCommand, AnEmitFormReadsTheSameFile) {
    if (!nex_test::kBuiltWithLlvm) {
        GTEST_SKIP() << "the backend is not built in";
    }
    const nex_test::TempDirectory directory;
    const std::string missing = directory.file("missing.nex");
    const nex::CheckRun plain =
        nex::run_build(std::to_array<std::string_view>({"build", "--emit=asm", missing}));
    EXPECT_EQ(plain.status, 1);
    EXPECT_TRUE(plain.err.contains("error[NX0001]: ")) << plain.err;
    const std::vector<std::vector<std::string_view>> rows{
        {"build", "--release", "--emit=asm", missing},
        {"build", "--emit=asm", "--release", missing},
        {"build", "--emit=ir", missing},
        {"build", "--emit=llvm-ir", "--release", missing},
    };
    for (const auto& arguments : rows) {
        expect_same(nex::run_build(arguments), plain);
    }
}

// A package has the name that its manifest gives, and only a manifest gives one.
TEST(BuildCommand, TheManifestNamesThePackage) {
    const nex_test::TempDirectory directory;
    const std::string root = directory.file("folder");
    fs::create_directories(fs::path{root} / "src");
    nex_test::write_bytes(root + "/src/main.nex", "fn main() {}\n");
    EXPECT_EQ(nex::load_directory(root, root, nex::kSourceSizeLimit).name, "");
    nex_test::write_bytes(root + "/nex.toml", "[package]\nname = \"records\"\n");
    EXPECT_EQ(nex::load_directory(root, root, nex::kSourceSizeLimit).name, "records");
    EXPECT_EQ(nex::load_file(root + "/src/main.nex", nex::kSourceSizeLimit).name, "");
}

}  // namespace
