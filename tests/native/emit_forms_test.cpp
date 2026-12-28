// nex build --emit as a user runs it: the nex binary in a process of its own. Each form is printed
// on the standard output, and nothing is linked and no file is written. run_process joins the
// standard output and the standard error, and the driver writes the standard output first, so the
// output of a run that prints nothing starts with its error.
#include "nex/process.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <ios>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nex {
namespace {

namespace fs = std::filesystem;

using Arguments = std::vector<std::wstring>;
using Names = std::set<fs::path>;

// The forms that --emit prints.
constexpr std::array<std::string_view, 3> kForms{"--emit=ir", "--emit=asm", "--emit=llvm-ir"};

// The argument as a wide string, for the arguments of a process. The arguments here are ASCII.
[[nodiscard]] std::wstring wide(std::string_view text) { return {text.begin(), text.end()}; }

// A source and the IR that nex check --emit=ir prints for it. The IR is worked out by hand in
// CheckCommand's EmitsTheIr, where the value of the constant is kept.
constexpr std::string_view kOneSource{
    "const limit: u8 = 7\nfn one() -> u8 {\n    return limit\n}\n"};
constexpr std::string_view kOneIr{"fn t.one() -> u8\n"
                                  "  result %0: u8\n"
                                  "  slot %1: u8\n"
                                  "b0:\n"
                                  "  %1 = const 7\n"
                                  "  %0 = copy %1\n"
                                  "  jump b1\n"
                                  "b1:\n"
                                  "  return\n"};

// A checked addition, which the backend checks with the overflow intrinsic and a trap.
constexpr std::string_view kAdd{"fn add(a: i32, b: i32) -> i32 {\n"
                                "    return a + b\n"
                                "}\n"
                                "fn main() -> i32 {\n"
                                "    return add(2, 3)\n"
                                "}\n"};

// An addition that overflows, so the program has a trap.
constexpr std::string_view kTrap{"fn next(x: u8) -> u8 { return x + 1 }\n"
                                 "fn main() { _ = next(255) }\n"};

// A program with a Buffer, which the native backend does not support yet.
constexpr std::string_view kBuffer{"fn main() {\n"
                                   "    let a: Option<Buffer<u8>> = .none\n"
                                   "}\n"};

// A program with an error: the function gone is not declared.
constexpr std::string_view kMissing{"fn main() { gone() }\n"};

void write_text(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    ASSERT_FALSE(file.fail());
}

class NativeForms : public testing::Test {
protected:
    void SetUp() override { fs::create_directories(work()); }

    // The folder that nex runs in.
    [[nodiscard]] fs::path work() const { return root_ / "work"; }

    // The names of what is in the folder.
    [[nodiscard]] Names names() const {
        Names names;
        for (const fs::directory_entry& entry : fs::directory_iterator{work()}) {
            names.insert(entry.path().filename());
        }
        return names;
    }

    // Runs nex with the arguments in the folder of the test.
    [[nodiscard]] Ended run(const Arguments& arguments) const {
        const auto ended = run_process(fs::path{NEX_NATIVE_NEX}, arguments, work());
        if (!ended) {
            ADD_FAILURE() << ended.error();
            return {};
        }
        return *ended;
    }

    // Runs nex build on the arguments.
    [[nodiscard]] Ended build(Arguments arguments) const {
        arguments.insert(arguments.begin(), L"build");
        return run(arguments);
    }

    // Runs nex check on the arguments.
    [[nodiscard]] Ended check(Arguments arguments) const {
        arguments.insert(arguments.begin(), L"check");
        return run(arguments);
    }

    // Prints the form of t.nex after the options, twice, and expects the same status and bytes.
    void expect_repeatable(std::string_view form, Arguments options) const {
        options.emplace_back(wide(form));
        options.emplace_back(L"t.nex");
        const Ended first = build(options);
        const Ended second = build(options);
        EXPECT_EQ(first.status, 0U) << form;
        EXPECT_FALSE(first.output.empty()) << form;
        EXPECT_EQ(second.status, first.status) << form;
        EXPECT_EQ(second.output, first.output) << form;
    }

    // Prints the form of t.nex with and without --release, and expects two different texts.
    void expect_release_differs(std::string_view form) const {
        const Ended debug = build({wide(form), L"t.nex"});
        const Ended release = build({L"--release", wide(form), L"t.nex"});
        EXPECT_EQ(debug.status, 0U) << form;
        EXPECT_EQ(release.status, 0U) << form;
        EXPECT_NE(release.output, debug.output) << form;
    }

private:
    nex_test::TempDirectory directory_;
    fs::path root_{directory_.file("")};
};

// The IR of a file is the IR that check prints for it, and of a file of one function it is the text
// that CheckCommand's EmitsTheIr gives.
TEST_F(NativeForms, TheIrIsTheIrThatCheckPrints) {
    write_text(work() / "t.nex", kOneSource);
    const Ended built = build({L"--emit=ir", L"t.nex"});
    EXPECT_EQ(built.status, 0U);
    EXPECT_EQ(built.output, kOneIr);
    EXPECT_EQ(built.output, check({L"--emit=ir", L"t.nex"}).output);
    EXPECT_EQ(names(), Names{"t.nex"});
}

// A package has the IR of check too, for a module in a folder beside its main. Its main returns 7,
// so the IR holds that constant.
TEST_F(NativeForms, TheIrOfAPackageIsTheIrOfCheck) {
    write_text(work() / "pkg" / "src" / "main.nex", "fn main() -> i32 {\n    return 7\n}\n");
    write_text(work() / "pkg" / "src" / "tools" / "deep.nex",
               "pub fn double(n: u32) -> u32 {\n    return n + n\n}\n");
    const Ended built = build({L"--emit=ir", L"pkg"});
    const Ended checked = check({L"--emit=ir", L"pkg"});
    EXPECT_EQ(built.status, 0U);
    EXPECT_TRUE(built.output.contains("%1 = const 7\n")) << built.output;
    EXPECT_EQ(built.output, checked.output);
}

// A Buffer is a limit of the native backend, not of the IR, so the IR is printed as check prints
// it.
TEST_F(NativeForms, TheIrOfABufferIsTheIrOfCheck) {
    write_text(work() / "t.nex", kBuffer);
    const Ended built = build({L"--emit=ir", L"t.nex"});
    const Ended checked = check({L"--emit=ir", L"t.nex"});
    EXPECT_EQ(built.status, 0U) << built.output;
    EXPECT_EQ(built.output, checked.output);
    EXPECT_TRUE(built.output.contains("fn t.main() -> void\n")) << built.output;
}

// nex build does not lower a test block, so the IR of a file with one is the IR of the file
// without.
TEST_F(NativeForms, TestBlocksAreLeftOut) {
    write_text(work() / "t.nex",
               std::string{kOneSource} + "test \"one\" {\n    expect.equal(one(), 7)\n}\n");
    const Ended built = build({L"--emit=ir", L"t.nex"});
    EXPECT_EQ(built.status, 0U) << built.output;
    EXPECT_EQ(built.output, kOneIr);
    EXPECT_EQ(names(), Names{"t.nex"});
}

// Two runs of a form give the same bytes, with and without --release.
TEST_F(NativeForms, EachFormGivesTheSameBytesOnEveryRun) {
    write_text(work() / "t.nex", kTrap);
    for (const std::string_view form : kForms) {
        expect_repeatable(form, {});
        expect_repeatable(form, {L"--release"});
    }
    EXPECT_EQ(names(), Names{"t.nex"});
}

// The LLVM IR has the checked addition as LLVM's overflow intrinsic, and no flag that would let
// LLVM drop the check.
TEST_F(NativeForms, TheLlvmIrChecksTheAdditionWithTheOverflowIntrinsic) {
    write_text(work() / "t.nex", kAdd);
    const Ended llvm = build({L"--emit=llvm-ir", L"t.nex"});
    EXPECT_EQ(llvm.status, 0U) << llvm.output;
    EXPECT_TRUE(llvm.output.contains("call { i32, i1 } @llvm.sadd.with.overflow.i32"))
        << llvm.output;
    EXPECT_FALSE(llvm.output.contains(" nsw ")) << llvm.output;
    EXPECT_FALSE(llvm.output.contains(" nuw ")) << llvm.output;
}

// The assembly has the entry point of the program and the call to the runtime that traps.
TEST_F(NativeForms, TheAssemblyHasTheEntryPointAndTheTrap) {
    write_text(work() / "t.nex", kAdd);
    const Ended assembly = build({L"--emit=asm", L"t.nex"});
    EXPECT_EQ(assembly.status, 0U) << assembly.output;
    EXPECT_TRUE(assembly.output.contains("\nmain:")) << assembly.output;
    EXPECT_TRUE(assembly.output.contains("nex_rt_trap")) << assembly.output;
}

// Without optimization the slots of a function stay in memory. The release form runs LLVM's O2
// pipeline, which promotes them to registers, so its text is another one.
TEST_F(NativeForms, TheReleaseFormIsOptimized) {
    write_text(work() / "t.nex", kAdd);
    expect_release_differs("--emit=llvm-ir");
    expect_release_differs("--emit=asm");
    const Ended debug = build({L"--emit=llvm-ir", L"t.nex"});
    const Ended release = build({L"--release", L"--emit=llvm-ir", L"t.nex"});
    EXPECT_TRUE(debug.output.contains("alloca")) << debug.output;
    EXPECT_FALSE(release.output.contains("alloca")) << release.output;
}

// A package with an error prints no form, in any of them: the output is the diagnostic alone,
// which starts with its error.
TEST_F(NativeForms, APackageWithAnErrorPrintsNoForm) {
    write_text(work() / "t.nex", kMissing);
    for (const std::string_view form : kForms) {
        const Ended ended = build({wide(form), L"t.nex"});
        EXPECT_EQ(ended.status, 1U) << form;
        EXPECT_TRUE(ended.output.starts_with("error[NX0301]: ")) << form << "\n" << ended.output;
    }
    EXPECT_EQ(names(), Names{"t.nex"});
}

// An error that only lowering finds stops every form in the same way.
TEST_F(NativeForms, ALoweringErrorPrintsNoForm) {
    write_text(work() / "t.nex", "fn main(x: i32) {}\n");
    for (const std::string_view form : kForms) {
        const Ended ended = build({wide(form), L"t.nex"});
        EXPECT_EQ(ended.status, 1U) << form;
        EXPECT_TRUE(ended.output.starts_with("error[NX1003]: ")) << form << "\n" << ended.output;
    }
}

// A trap of a package names its file inside the package, so two copies of it give the same text.
TEST_F(NativeForms, TheTextDoesNotDependOnTheNameOfThePackage) {
    write_text(work() / "one" / "src" / "main.nex", kTrap);
    write_text(work() / "other" / "src" / "main.nex", kTrap);
    for (const std::string_view form : kForms) {
        const Ended from_one = build({wide(form), L"one"});
        const Ended from_other = build({wide(form), L"other"});
        EXPECT_EQ(from_one.status, 0U) << form;
        EXPECT_EQ(from_one.output, from_other.output) << form;
    }
}

// The backend's limit stops the two native forms, which print nothing, and not the IR.
TEST_F(NativeForms, ABufferStopsTheNativeFormsOnly) {
    write_text(work() / "t.nex", kBuffer);
    for (const std::string_view form : {"--emit=asm", "--emit=llvm-ir"}) {
        const Ended ended = build({wide(form), L"t.nex"});
        EXPECT_EQ(ended.status, 1U) << form;
        EXPECT_TRUE(ended.output.starts_with("error[NX1002]: ")) << form << "\n" << ended.output;
    }
}

// No form makes a file, and -o is a usage error with an emit form, so no file is named either.
TEST_F(NativeForms, NoFormWritesAFile) {
    write_text(work() / "t.nex", kAdd);
    for (const std::string_view form : kForms) {
        const Ended ended = build({wide(form), L"t.nex"});
        EXPECT_EQ(ended.status, 0U) << form;
    }
    const Ended with_output = build({L"--emit=asm", L"-o", L"out.obj", L"t.nex"});
    EXPECT_EQ(with_output.status, 2U);
    EXPECT_TRUE(with_output.output.starts_with("nex: --emit cannot be used with -o\n"))
        << with_output.output;
    EXPECT_EQ(names(), Names{"t.nex"});
}

// The text names the source by its place in the package, never the folder that nex ran in, so the
// same source gives the same text from another folder.
TEST_F(NativeForms, TheTextDoesNotDependOnTheFolderOfTheSource) {
    write_text(work() / "a" / "t.nex", kTrap);
    write_text(work() / "b" / "t.nex", kTrap);
    for (const std::string_view form : kForms) {
        const Ended from_a = build({wide(form), L"a/t.nex"});
        const Ended from_b = build({wide(form), L"b/t.nex"});
        EXPECT_EQ(from_a.status, 0U) << form;
        EXPECT_EQ(from_a.output, from_b.output) << form;
        EXPECT_FALSE(from_a.output.contains(work().generic_string())) << form;
        EXPECT_FALSE(from_a.output.contains(work().string())) << form;
    }
}

}  // namespace
}  // namespace nex
