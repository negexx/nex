// The linker step of nex build and the child process it runs, with the real lld-link, the real
// nex_rt and an object of the backend. A test changes the environment and the current directory of
// its own process, and the fixture puts them back.
#include "ir/ir.hpp"
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "nex/link.hpp"
#include "nex/native_path.hpp"
#include "nex/process.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <processenv.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace nex {
namespace {

namespace fs = std::filesystem;

// f has more than a page of variables, so its code calls __chkstk, and it ends in a trap.
constexpr std::string_view kProgram{
    "const line: [u64; 8] = [1, 2, 3, 4, 5, 6, 7, 8]\n"
    "const page: [u64; 64] = [..line, ..line, ..line, ..line, ..line, ..line, ..line, ..line]\n"
    "const all: [u64; 1024] = [..page, ..page, ..page, ..page, ..page, ..page, ..page, ..page,"
    " ..page, ..page, ..page, ..page, ..page, ..page, ..page, ..page]\n"
    "fn f() {\n"
    "    var cells = all\n"
    "    cells[0] = cells[0] - 2\n"
    "}\n"};
constexpr std::string_view kTrapLine{"nex: trap: overflow at main.nex:6:"};
constexpr std::uint32_t kTrapStatus = 0xC0000409;

constexpr std::string_view kLinkerName{"lld-link.exe"};
// A name with a space, a Latin and a Cyrillic letter, and letters outside every code page.
constexpr std::wstring_view kOddName{L"a \u00E9\u0436 \u65E5\u672C"};

[[nodiscard]] std::string read_text(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.is_open()) << path;
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

void write_text(const fs::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    ASSERT_FALSE(file.fail()) << path;
}

// The bytes of the program above, with a main that runs f.
[[nodiscard]] std::string make_object() {
    const lower_fixture::Made made = lower_fixture::made_one(std::string{kProgram});
    const std::vector<ir::FunctionId> found = lower_fixture::functions_named(made, "main.f");
    if (found.size() != 1) {
        ADD_FAILURE() << "no main.f";
        return {};
    }
    const auto object = native::emit(made.lowered.module, made.typed.checked.map,
                                     {.profile = native::Profile::debug,
                                      .form = native::Form::object,
                                      .path_prefix = "src/",
                                      .probes = {{.function = found.front(), .symbol = "main"}},
                                      .trace_calls = false});
    if (!object) {
        ADD_FAILURE() << object.error();
        return {};
    }
    std::string bytes(object->size(), '\0');
    std::ranges::copy(*object, std::as_writable_bytes(std::span{bytes}).begin());
    return bytes;
}

[[nodiscard]] std::set<fs::path> names_in(const fs::path& folder) {
    std::set<fs::path> names;
    for (const fs::directory_entry& entry : fs::directory_iterator{folder}) {
        names.insert(entry.path().filename());
    }
    return names;
}

// "" for a success.
[[nodiscard]] std::string error_of(const std::expected<void, std::string>& result) {
    return result ? std::string{} : result.error();
}

// The path as text, as the printer of the test library throws for a letter outside the code page.
[[nodiscard]] std::string found_linker() {
    return find_linker().transform(utf8_path_text).value_or("none");
}

class NativeLink : public testing::Test {
protected:
    void SetUp() override {
        current_ = fs::current_path();
        set(L"NEX_LINKER", fs::path{NEX_NATIVE_LINKER}.native());
    }

    void TearDown() override {
        std::error_code ignored;
        fs::current_path(current_, ignored);
        for (const auto& [name, value] : before_) {
            SetEnvironmentVariableW(name.c_str(), value ? value->c_str() : nullptr);
        }
    }

    // Sets a variable for this process and its children; none removes it.
    void set(const std::wstring& name, const std::optional<std::wstring>& value) {
        before_.try_emplace(name, environment_variable(name));
        ASSERT_NE(SetEnvironmentVariableW(name.c_str(), value ? value->c_str() : nullptr), 0);
    }

    // A new folder in the folder of the test.
    [[nodiscard]] fs::path folder(const fs::path& name) const {
        fs::path path = fs::path{directory_.file("")} / name;
        EXPECT_TRUE(fs::create_directory(path));
        return path;
    }

    // A job for a program or library in a new folder "out", with its object in a new folder "in".
    [[nodiscard]] LinkJob job(bool executable) const {
        LinkJob job{.object = folder("in") / "program.obj",
                    .runtime = fs::path{NEX_NATIVE_RUNTIME},
                    .output = folder("out") / (executable ? "program.exe" : "program.lib"),
                    .executable = executable};
        write_text(job.object, make_object());
        return job;
    }

private:
    nex_test::TempDirectory directory_;
    fs::path current_;
    std::map<std::wstring, std::optional<std::wstring>> before_;
};

void expect_runs(const fs::path& program) {
    const auto ended = run_process(program, {}, program.parent_path());
    ASSERT_TRUE(ended.has_value()) << ended.error();
    EXPECT_EQ(ended->status, kTrapStatus);
    EXPECT_TRUE(ended->output.starts_with(kTrapLine)) << ended->output;
}

// The link fails, says why, and changes nothing in the folder of the output.
void expect_no_link(const LinkJob& job, std::initializer_list<std::string_view> reasons) {
    write_text(job.output, "before");
    const std::string error = error_of(link(job));
    for (const std::string_view reason : reasons) {
        EXPECT_TRUE(error.contains(reason)) << reason << " is not in: " << error;
    }
    EXPECT_EQ(read_text(job.output), "before");
    EXPECT_EQ(names_in(job.output.parent_path()), std::set{job.output.filename()});
}

// ----- The child process -----

// lld-link takes its command line apart itself and names the files that it does not find.
TEST_F(NativeLink, AProcessGetsItsArgumentsAsTheyAre) {
    const std::vector<std::wstring> arguments{L"/lib", LR"(a "b c" %PATH% & d.obj)"};
    const auto quotes = run_process(fs::path{NEX_NATIVE_LINKER}, arguments, fs::current_path());
    ASSERT_TRUE(quotes.has_value()) << quotes.error();
    EXPECT_EQ(quotes->status, 1U);
    EXPECT_TRUE(quotes->output.contains(R"(a "b c" %PATH% & d.obj: )")) << quotes->output;

    // The backslashes at the end and before the quote are doubled, and only those.
    EXPECT_EQ(quote_argument(LR"(C:\a b\)"), LR"("C:\a b\\")");
    EXPECT_EQ(quote_argument(LR"(\\a\"b)"), LR"("\\a\\\"b")");
    EXPECT_EQ(quote_argument(L""), LR"("")");
}

// Windows runs a batch file with cmd.exe, which would read the arguments.
TEST_F(NativeLink, ABatchFileIsNotRun) {
    const fs::path in = folder("in");
    write_text(in / "tool.cmd", "@echo ran> ran.txt\r\n");
    const auto ended = run_process(in / "tool.cmd", {}, in);
    ASSERT_FALSE(ended.has_value());
    EXPECT_TRUE(ended.error().contains("tool.cmd is not an .exe")) << ended.error();
    EXPECT_EQ(names_in(in), std::set<fs::path>{"tool.cmd"});
}

TEST_F(NativeLink, AProcessThatDoesNotStartIsAnError) {
    const fs::path in = folder("in");
    write_text(in / "tool.exe", "no program");
    for (const std::string_view name : {"tool.exe", "none.exe"}) {
        const auto ended = run_process(in / name, {}, in);
        ASSERT_FALSE(ended.has_value());
        EXPECT_TRUE(ended.error().contains(name)) << ended.error();
    }
}

// ----- Finding the linker -----

TEST_F(NativeLink, TheVariableNamesTheLinker) {
    const fs::path in = folder(kOddName);
    write_text(in / "other.exe", "");
    write_text(in / kLinkerName, "");
    set(L"NEX_LINKER", (in / "other.exe").native());
    set(L"PATH", in.native());
    EXPECT_EQ(found_linker(), utf8_path_text(in / "other.exe"));
}

TEST_F(NativeLink, AVariableThatNamesNoFileIsAnError) {
    const fs::path in = folder("in");
    write_text(in / kLinkerName, "");
    set(L"PATH", in.native());
    for (const fs::path& named : {in / "none.exe", in}) {
        set(L"NEX_LINKER", named.native());
        const auto found = find_linker();
        ASSERT_FALSE(found.has_value());
        EXPECT_TRUE(found.error().contains("NEX_LINKER")) << found.error();
    }
}

// An entry may be in quotes. One that is empty or relative would lead to the current directory,
// where a package from elsewhere could hold a program of that name.
TEST_F(NativeLink, ThePathIsSearchedInOrder) {
    const fs::path empty = folder("empty");
    const fs::path first = folder("a b");
    const fs::path second = folder("second");
    const fs::path here = folder("here");
    for (const fs::path& in : {first, second, here}) {
        write_text(in / kLinkerName, "");
    }
    fs::create_directory(empty / kLinkerName);
    fs::current_path(here);
    set(L"NEX_LINKER", std::nullopt);
    set(L"PATH",
        L";.;" + empty.native() + L";\"" + first.native() + L"\";" + second.native() + L";");
    EXPECT_EQ(found_linker(), utf8_path_text(first / kLinkerName));
}

// The test runs once more as a copy of this program, which has a linker beside it.
TEST_F(NativeLink, TheLinkerBesideTheProgramIsBeforeThePath) {
    constexpr std::wstring_view kExpected{L"NEX_TEST_EXPECTED_LINKER"};
    set(L"NEX_LINKER", std::nullopt);
    if (const auto expected = environment_variable(std::wstring{kExpected})) {
        EXPECT_EQ(found_linker(), utf8_path_text(*expected));
        return;
    }
    const fs::path beside = folder("beside");
    const fs::path other = folder("other");
    write_text(beside / kLinkerName, "");
    write_text(other / kLinkerName, "");
    fs::copy_file(program_folder() / "native_link_test.exe", beside / "copy.exe");
    set(L"PATH", other.native());
    set(std::wstring{kExpected}, (beside / kLinkerName).native());
    const std::vector<std::wstring> arguments{
        L"--gtest_filter=NativeLink.TheLinkerBesideTheProgramIsBeforeThePath"};
    const auto ended = run_process(beside / "copy.exe", arguments, other);
    ASSERT_TRUE(ended.has_value()) << ended.error();
    EXPECT_EQ(ended->status, 0U) << ended->output;
    EXPECT_TRUE(ended->output.contains("[  PASSED  ] 1 test")) << ended->output;
}

// ----- Linking -----

TEST_F(NativeLink, AProgramRuns) {
    const LinkJob made = job(true);
    ASSERT_TRUE(read_text(made.object).contains("__chkstk"));
    EXPECT_EQ(error_of(link(made)), "");
    EXPECT_EQ(names_in(made.output.parent_path()), std::set{made.output.filename()});
    expect_runs(made.output);
}

TEST_F(NativeLink, APathMayHaveSpacesAndAnyLetters) {
    const LinkJob plain = job(true);
    const fs::path odd = folder(kOddName);
    const LinkJob made{.object = odd / (std::wstring{kOddName} + L".obj"),
                       .runtime = odd / (std::wstring{kOddName} + L" rt.lib"),
                       .output = odd / (std::wstring{kOddName} + L".exe"),
                       .executable = true};
    fs::copy_file(plain.object, made.object);
    fs::copy_file(plain.runtime, made.runtime);
    fs::copy_file(fs::path{NEX_NATIVE_LINKER}, odd / kLinkerName);
    set(L"NEX_LINKER", (odd / kLinkerName).native());
    EXPECT_EQ(error_of(link(made)), "");
    expect_runs(made.output);
}

// The default output is a name in the current directory. The names look like an option and like a
// response file.
TEST_F(NativeLink, APathMayBeRelative) {
    const LinkJob plain = job(true);
    fs::current_path(plain.output.parent_path());
    fs::copy_file(plain.object, "-a.obj");
    fs::copy_file(plain.object, "@a.obj");
    fs::copy_file(plain.runtime, "-rt.lib");
    for (const std::string_view object : {"-a.obj", "@a.obj"}) {
        const LinkJob made{
            .object = object, .runtime = "-rt.lib", .output = "-a.exe", .executable = true};
        EXPECT_EQ(error_of(link(made)), "");
        expect_runs(fs::absolute(made.output));
        EXPECT_TRUE(fs::remove(made.output));
    }
}

TEST_F(NativeLink, ALibraryHoldsTheObjectOnly) {
    LinkJob made = job(false);
    made.runtime.clear();
    EXPECT_EQ(error_of(link(made)), "");
    EXPECT_EQ(names_in(made.output.parent_path()), std::set{made.output.filename()});
    const std::string library = read_text(made.output);
    EXPECT_TRUE(library.starts_with("!<arch>\n"));
    EXPECT_TRUE(library.contains(read_text(made.object)));
    EXPECT_LT(library.size(), read_text(made.object).size() + 1024);
}

TEST_F(NativeLink, TheSameObjectGivesTheSameBytes) {
    for (const bool executable : {true, false}) {
        const fs::path in = folder(executable ? "programs" : "libraries");
        std::vector<std::string> outputs;
        for (const std::string_view name : {"first", "second one"}) {
            // The time that a linker writes counts seconds.
            std::this_thread::sleep_for(std::chrono::milliseconds{outputs.empty() ? 0 : 1100});
            const fs::path at = in / name;
            fs::create_directory(at);
            const LinkJob made{.object = at / "program.obj",
                               .runtime = fs::path{NEX_NATIVE_RUNTIME},
                               .output = at / fs::path{name}.replace_extension("out"),
                               .executable = executable};
            write_text(made.object, make_object());
            EXPECT_EQ(error_of(link(made)), "");
            outputs.push_back(read_text(made.output));
        }
        EXPECT_TRUE(outputs.front() == outputs.back());
    }
}

TEST_F(NativeLink, AnEarlierOutputIsReplaced) {
    const LinkJob made = job(true);
    write_text(made.output, "before");
    EXPECT_EQ(error_of(link(made)), "");
    expect_runs(made.output);
}

// lld-link then asks the system where Visual Studio and the Windows SDK are. The other variables
// are what a shell of Visual Studio sets, and PATH leads to cl.exe there.
TEST_F(NativeLink, AProgramLinksWithoutLib) {
    for (const std::wstring_view name : {L"LIB", L"PATH", L"VCToolsInstallDir", L"WindowsSdkDir",
                                         L"VCINSTALLDIR", L"UniversalCRTSdkDir"}) {
        set(std::wstring{name}, std::nullopt);
    }
    const LinkJob made = job(true);
    EXPECT_EQ(error_of(link(made)), "");
    expect_runs(made.output);
}

// ----- Failures -----

TEST_F(NativeLink, AMissingLinkerIsAnError) {
    set(L"NEX_LINKER", std::nullopt);
    set(L"PATH", folder("empty").native());
    expect_no_link(job(true), {"lld-link.exe", "NEX_LINKER", "PATH"});
}

TEST_F(NativeLink, AMissingRuntimeIsAnError) {
    LinkJob made = job(true);
    made.runtime.replace_filename("none.lib");
    expect_no_link(made, {"runtime", "none.lib"});
}

TEST_F(NativeLink, AMissingSdkIsAnError) {
    set(L"LIB", folder("empty").native());
    expect_no_link(job(true), {"'libcmt.lib'", "'kernel32.lib'", "Windows SDK", "LIB"});
}

TEST_F(NativeLink, WhatTheLinkerSaysIsInTheError) {
    const LinkJob made = job(true);
    write_text(made.object, "no object");
    expect_no_link(made, {"program.exe", "program.obj"});
    fs::remove(made.object);
    expect_no_link(made, {"program.exe", "program.obj"});
}

TEST_F(NativeLink, ALibraryOfNoObjectIsAnError) {
    const LinkJob made = job(false);
    fs::remove(made.object);
    expect_no_link(made, {"program.lib", "program.obj"});
}

TEST_F(NativeLink, AnOutputThatCannotBeWrittenIsAnError) {
    LinkJob made = job(true);
    const fs::path out = made.output.parent_path();
    fs::create_directory(made.output);
    EXPECT_TRUE(error_of(link(made)).contains("program.exe"));
    EXPECT_EQ(names_in(out), std::set<fs::path>{"program.exe"});
    EXPECT_TRUE(fs::is_directory(made.output));

    made.output = out / "none" / "program.exe";
    EXPECT_TRUE(error_of(link(made)).contains("none"));
    EXPECT_EQ(names_in(out), std::set<fs::path>{"program.exe"});
}

}  // namespace
}  // namespace nex
