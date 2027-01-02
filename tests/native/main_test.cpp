// The C main that starts a hosted program: whole programs, linked with nex_rt or with the scripted
// runtime, each run in a process of its own.
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "names_fixture.hpp"
#include "native/image.hpp"
#include "nex/link.hpp"
#include "nex/process.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <handleapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <namedpipeapi.h>
#include <processenv.h>
#include <processthreadsapi.h>
#include <synchapi.h>
#include <winbase.h>
#include <winnt.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::native {
namespace {

namespace fs = std::filesystem;

using lower_fixture::Made;
using Modules = std::vector<names_fixture::Module>;

constexpr std::uint32_t kTrapped = 0xC0000409;
constexpr std::array kProfiles{Profile::debug, Profile::release};

// The program of the reference: it opens and closes one file.
constexpr std::string_view kReader{"import std.fs.{File, IoError}\n"
                                   "fn main() throws(IoError) {\n"
                                   "    let file = File.open(\"records.bin\")?\n"
                                   "    file.close()?\n"
                                   "}\n"};

enum class Runtime : std::uint8_t { real, scripted };

[[nodiscard]] Modules one(std::string_view text) {
    return {{.path = "main", .text = std::string{text}}};
}

[[nodiscard]] std::string read_text(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] constexpr std::string_view name_of(Profile profile) noexcept {
    return profile == Profile::debug ? "debug" : "release";
}

[[nodiscard]] std::expected<std::string, std::string>
emitted(const Made& made, Form form, Runtime runtime, Profile profile = Profile::debug) {
    return emit(made.lowered.module, made.typed.checked.map,
                {.profile = profile,
                 .form = form,
                 .entry = true,
                 .path_prefix = "src/",
                 .probes = {},
                 .trace_calls = runtime == Runtime::scripted})
        .transform([](const std::vector<std::byte>& bytes) {
            std::string text(bytes.size(), '\0');
            std::ranges::copy(bytes, std::as_writable_bytes(std::span{text}).begin());
            return text;
        });
}

// A linked program in a folder of its own, which is also the directory that it runs in.
class NativeMain : public testing::Test {
protected:
    [[nodiscard]] fs::path folder() const { return directory_.file(""); }

    // An empty path, and a failed test, where the program does not build.
    [[nodiscard]] fs::path build(Modules modules, Profile profile,
                                 Runtime runtime = Runtime::real) const {
        const Made made = lower_fixture::made(std::move(modules), {.for_build = true});
        EXPECT_EQ(lower_fixture::reports(made), std::vector<std::string>{});
        const auto object = emitted(made, Form::object, runtime, profile);
        if (!object) {
            ADD_FAILURE() << object.error();
            return {};
        }
        const LinkJob job{.object = folder() / "program.obj",
                          .runtime = fs::path{runtime == Runtime::real ? NEX_NATIVE_RUNTIME
                                                                       : NEX_NATIVE_SCRIPTED},
                          .output = folder() / "program.exe",
                          .executable = true};
        nex_test::write_bytes(job.object.string(), *object);
        SetEnvironmentVariableW(L"NEX_LINKER", fs::path{NEX_NATIVE_LINKER}.c_str());
        if (const auto linked = link(job); !linked) {
            ADD_FAILURE() << linked.error();
            return {};
        }
        return job.output;
    }

    // Runs a program, which ends with the status and writes this and nothing else.
    void expect_run(const fs::path& program, const std::vector<std::wstring>& arguments,
                    std::uint32_t status, std::string_view output) const {
        const auto ended = run_process(program, arguments, folder());
        ASSERT_TRUE(ended.has_value()) << ended.error();
        EXPECT_EQ(ended->status, status);
        EXPECT_EQ(ended->output, output);
    }

    // Runs nex, which is beside its runtime, on a build that succeeds.
    void expect_built(const std::vector<std::wstring>& arguments) const {
        SetEnvironmentVariableW(L"NEX_LINKER", fs::path{NEX_NATIVE_LINKER}.c_str());
        expect_run(fs::path{NEX_NATIVE_RUNTIME}.parent_path() / "nex.exe", arguments, 0, "");
    }

    // Runs a program with nex_rt, which ends with the status and writes this and nothing else, in
    // both profiles.
    void expect_end(const Modules& modules, std::uint32_t status, std::string_view output) const {
        for (const Profile profile : kProfiles) {
            SCOPED_TRACE(name_of(profile));
            expect_run(build(modules, profile), {}, status, output);
        }
    }

    // Runs a program with the scripted runtime, which ends with the status after these events, in
    // both profiles.
    void expect_events(std::string_view program, const std::optional<std::wstring>& failing_closes,
                       std::uint32_t status, std::string_view events,
                       const std::optional<std::wstring>& failing_opens = std::nullopt) const {
        const auto set = [](std::string_view name, const wchar_t* value) {
            SetEnvironmentVariableW(std::wstring{name.begin(), name.end()}.c_str(), value);
        };
        set(kEventsVariable, L"events.txt");
        set(kClosesVariable, failing_closes ? failing_closes->c_str() : nullptr);
        set(kOpensVariable, failing_opens ? failing_opens->c_str() : nullptr);
        for (const Profile profile : kProfiles) {
            SCOPED_TRACE(name_of(profile));
            // A run that records nothing must not find the events of the one before.
            std::filesystem::remove(folder() / "events.txt");
            expect_run(build(one(program), profile, Runtime::scripted), {}, status, "");
            EXPECT_EQ(read_text(folder() / "events.txt"), events);
        }
    }

private:
    nex_test::TempDirectory directory_;
};

// ----- Without an error -----

// The call before the end leaves another number where a status is returned.
TEST_F(NativeMain, AMainWithoutAResultGivesZero) {
    expect_end(one("fn seven() -> i32 { return 7 }\nfn main() { _ = seven() }\n"), 0, "");
}

TEST_F(NativeMain, AnI32IsTheStatus) {
    expect_end(one("fn main() -> i32 { return 7 }\n"), 7, "");
    expect_end(one("fn main() -> i32 { return -2 }\n"), 0xFFFFFFFE, "");
}

TEST_F(NativeMain, AMainThatFallsThroughGivesZero) {
    nex_test::write_bytes((folder() / "records.bin").string(), "record");
    expect_end(one(kReader), 0, "");
    expect_events(kReader, std::nullopt, 0,
                  "called main.main\n"
                  "opened 0 records.bin\n"
                  "closed 0 records.bin\n");
}

TEST_F(NativeMain, ATrapStaysATrap) {
    constexpr std::string_view kNext{"fn next(x: u8) -> u8 { return x + 1 }\n"};
    constexpr std::string_view kLine{"nex: trap: overflow at main.nex:1:31-1:36\n"};
    expect_end(one(std::format("{}fn main() {{ _ = next(255) }}\n", kNext)), kTrapped, kLine);
    expect_end(one(std::format("{}enum E {{ bad }}\n"
                               "fn main() throws(E) {{\n"
                               "    if next(255) == 0 {{ throw .bad }}\n"
                               "}}\n",
                               kNext)),
               kTrapped, kLine);
}

// Nothing uses either value, so nothing but the traps keeps the operations.
TEST_F(NativeMain, TheFirstOfTwoTrapsEndsTheProgram) {
    expect_end(one("fn over(x: u8, y: u8) -> u8 { return x / y }\n"
                   "fn next(x: u8) -> u8 { return x + 1 }\n"
                   "fn main() {\n"
                   "    _ = over(1, 0)\n"
                   "    _ = next(255)\n"
                   "}\n"),
               kTrapped, "nex: trap: zero divisor at main.nex:1:38-1:43\n");
}

// ----- With an error -----

TEST_F(NativeMain, AFailedOpenIsReported) {
    expect_end(one(kReader), 1, "nex: error: IoError.failed\n");
}

// The File is gone also where its close fails, so nothing cleans it a second time.
TEST_F(NativeMain, AFailedCloseIsReported) {
    expect_events(kReader, L"0", 1,
                  "called main.main\n"
                  "opened 0 records.bin\n"
                  "closed 0 records.bin\n"
                  "error IoError.failed\n");
}

constexpr std::string_view kOwner{"import std.fs.{File, IoError}\n"
                                  "enum Fault { other, lost(u8, File) }\n"
                                  "fn main() throws(Fault) {\n"
                                  "    let file = File.open(\"a.bin\") catch |e| { throw .other }\n"
                                  "    throw .lost(7, file)\n"
                                  "}\n"};

TEST_F(NativeMain, AnErrorThatOwnsAFileIsCleanedBeforeTheReport) {
    expect_events(kOwner, std::nullopt, 1,
                  "called main.main\n"
                  "opened 0 a.bin\n"
                  "cleaned 0 a.bin\n"
                  "error Fault.lost\n");
}

// Only the payload of the case that the error has is cleaned.
TEST_F(NativeMain, ACaseThatOwnsNothingCleansNothing) {
    expect_events(kOwner, std::nullopt, 1,
                  "called main.main\n"
                  "error Fault.other\n",
                  L"0");
}

// Nothing that runs can tell this order, so the code is read.
TEST_F(NativeMain, TheCaseIsReadBeforeTheCleanup) {
    const Made made = lower_fixture::made(one(kOwner), {.for_build = true});
    const auto text = emitted(made, Form::llvm_ir, Runtime::real);
    ASSERT_TRUE(text.has_value()) << text.error();
    const std::size_t start = text->find("define i32 @main()");
    ASSERT_NE(start, std::string::npos) << *text;
    const std::size_t read = text->find("@error_names", start);
    const std::size_t cleaned = text->find("call void @\"drop$", start);
    ASSERT_NE(read, std::string::npos) << *text;
    ASSERT_NE(cleaned, std::string::npos) << *text;
    EXPECT_LT(read, cleaned) << *text;
}

// The name of the enum is as declared, without its module, and each case has its own.
TEST_F(NativeMain, TheCaseOfTheErrorIsNamed) {
    for (const std::string_view name : {"missing", "refused", "locked"}) {
        expect_end({{.path = "main",
                     .text = std::format("import tools.errors.{{OpenError}}\n"
                                         "fn main() throws(OpenError) {{ throw .{} }}\n",
                                         name == "refused" ? "refused(5)" : name)},
                    {.path = "tools.errors",
                     .text = "pub enum OpenError { missing, refused(u64), locked }\n"}},
                   1, std::format("nex: error: OpenError.{}\n", name));
    }
}

// The tag of such an enum has two bytes.
TEST_F(NativeMain, ACasePast256IsNamed) {
    std::string program{"enum Many { "};
    for (std::uint32_t at = 0; at < 300; ++at) {
        std::format_to(std::back_inserter(program), "c{}, ", at);
    }
    program += "}\nfn main() throws(Many) { throw .c299 }\n";
    expect_end(one(program), 1, "nex: error: Many.c299\n");
}

// A built-in type is spelled with its arguments, whose names keep their module.
TEST_F(NativeMain, AnOptionAsTheErrorIsNamedWhole) {
    expect_end(one("struct P { x: u8 }\nfn main() throws(Option<P>) { throw .none }\n"), 1,
               "nex: error: Option<main.P>.none\n");
}

TEST_F(NativeMain, AnErrorThatIsNoEnumIsNamedByItsType) {
    struct Row {
        std::string_view declared;
        std::string_view type;
        std::string_view value;
    };

    constexpr std::array kRows{
        Row{.declared = "struct Refused { code: i32 }\n",
            .type = "Refused",
            .value = "Refused { code: 5 }"},
        Row{.declared = "", .type = "i64", .value = "-1"},
        Row{.declared = "", .type = "u8", .value = "9"},
        Row{.declared = "", .type = "isize", .value = "9"},
        Row{.declared = "", .type = "usize", .value = "9"},
        Row{.declared = "", .type = "bool", .value = "true"},
        Row{.declared = "", .type = "void", .value = "assert(true)"},
        Row{.declared = "struct P { x: u8 }\n",
            .type = "[[P; 1]; 2]",
            .value = "[[P { x: 1 }], [P { x: 2 }]]"},
    };
    for (const Row& row : kRows) {
        expect_end(one(std::format("{}fn main() throws({}) {{ throw {} }}\n", row.declared,
                                   row.type, row.value)),
                   1, std::format("nex: error: {}\n", row.type));
    }
}

TEST_F(NativeMain, AVecOrAnAllocatorAsTheErrorIsNamedByItsType) {
    expect_end(one("fn main() throws(Vec<u8>) { throw Vec.new() }\n"), 1, "nex: error: Vec<u8>\n");
    // A built-in type with arguments keeps the modules of their names.
    expect_end(one("struct P { x: u8 }\nfn main() throws(Vec<P>) { throw Vec.new() }\n"), 1,
               "nex: error: Vec<main.P>\n");
    expect_end(one("fn main() throws(Allocator) { throw Allocator.heap() }\n"), 1,
               "nex: error: Allocator\n");
}

TEST_F(NativeMain, AFileAsTheErrorIsCleaned) {
    expect_events("import std.fs.{File, IoError}\n"
                  "fn main() throws(File) {\n"
                  "    let file = File.open(\"a.bin\") catch |e| { return }\n"
                  "    throw file\n"
                  "}\n",
                  std::nullopt, 1,
                  "called main.main\n"
                  "opened 0 a.bin\n"
                  "cleaned 0 a.bin\n"
                  "error File\n");
}

// A struct as the error, and one in a case: its block runs before the report.
TEST_F(NativeMain, TheDropBlockOfTheErrorRunsBeforeTheReport) {
    constexpr std::string_view kRefused{"struct Refused {\n"
                                        "    code: i32\n"
                                        "    drop { ran() }\n"
                                        "}\n"
                                        "fn ran() { }\n"};
    expect_events(
        std::format("{}fn main() throws(Refused) {{ throw Refused {{ code: 5 }} }}\n", kRefused),
        std::nullopt, 1,
        "called main.main\n"
        "called main.Refused.{drop}\n"
        "called main.ran\n"
        "error Refused\n");
    expect_events(
        std::format("{}enum Fault {{ other, refused(Refused) }}\n"
                    "fn main() throws(Fault) {{ throw .refused(Refused {{ code: 5 }}) }}\n",
                    kRefused),
        std::nullopt, 1,
        "called main.main\n"
        "called main.Refused.{drop}\n"
        "called main.ran\n"
        "error Fault.refused\n");
}

// ----- An error that cannot be written -----

struct CloseHandleOf {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};

using Handle = std::unique_ptr<void, CloseHandleOf>;

// The status of a program that has this handle, or none, as its standard error.
[[nodiscard]] std::optional<DWORD> status_with(const fs::path& program, HANDLE errors) {
    constexpr DWORD kLimitMilliseconds = 30'000;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdError = errors;
    PROCESS_INFORMATION made{};
    if (CreateProcessW(program.c_str(), nullptr, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                       program.parent_path().c_str(), &startup, &made) == 0) {
        return std::nullopt;
    }
    const Handle process{made.hProcess};
    const Handle thread{made.hThread};
    DWORD status = 0;
    if (WaitForSingleObject(process.get(), kLimitMilliseconds) != WAIT_OBJECT_0) {
        TerminateProcess(process.get(), 0);
        return std::nullopt;
    }
    if (GetExitCodeProcess(process.get(), &status) == 0) {
        return std::nullopt;
    }
    return status;
}

TEST_F(NativeMain, AClosedStandardErrorKeepsTheStatus) {
    // A pipe that nobody reads any more.
    SECURITY_ATTRIBUTES inherited{
        .nLength = sizeof inherited, .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE read = nullptr;
    HANDLE write = nullptr;
    ASSERT_NE(CreatePipe(&read, &write, &inherited, 0), 0);
    const Handle errors{write};
    CloseHandle(read);
    for (const Profile profile : kProfiles) {
        SCOPED_TRACE(name_of(profile));
        const fs::path program = build(one(kReader), profile);
        EXPECT_EQ(status_with(program, nullptr), DWORD{1});
        EXPECT_EQ(status_with(program, errors.get()), DWORD{1});
    }
}

// ----- What emit gives -----

// Another object may have the same symbols, and the optimizer may drop what nothing calls.
TEST_F(NativeMain, OnlyTheCMainIsExternal) {
    const Made made =
        lower_fixture::made(one("fn helper() {}\nfn main() { helper() }\n"), {.for_build = true});
    const auto text = emitted(made, Form::llvm_ir, Runtime::real);
    ASSERT_TRUE(text.has_value()) << text.error();
    EXPECT_TRUE(text->contains("define internal void @\"nex$main$helper\"()")) << *text;
    EXPECT_TRUE(text->contains("define internal void @\"nex$main$main\"()")) << *text;
    EXPECT_TRUE(text->contains("define i32 @main()")) << *text;
}

TEST_F(NativeMain, OnlyAReleaseIsOptimized) {
    const Made made = lower_fixture::made(one("fn next(x: u8) -> u8 { return x + 1 }\n"
                                              "fn main() -> i32 { return i32(next(6)) }\n"),
                                          {.for_build = true});
    const auto debug = emitted(made, Form::llvm_ir, Runtime::real);
    ASSERT_TRUE(debug.has_value()) << debug.error();
    EXPECT_TRUE(debug->contains("alloca")) << *debug;
    EXPECT_FALSE(debug->contains("ret i32 7")) << *debug;
    const auto release = emitted(made, Form::llvm_ir, Runtime::real, Profile::release);
    ASSERT_TRUE(release.has_value()) << release.error();
    EXPECT_FALSE(release->contains("alloca")) << *release;
    EXPECT_TRUE(release->contains("ret i32 7")) << *release;
}

// Behind a call of the runtime's trap there is a ud2, not the code of the next trap.
TEST_F(NativeMain, NoTrapRunsOnIntoOtherCode) {
    const Made made = lower_fixture::made_one("fn f(a: i32, b: i32, c: i32) -> i32 {\n"
                                              "    assert(c > 0)\n"
                                              "    return a / b + c\n"
                                              "}\n");
    const std::regex call{R"re(callq\s+nex_rt_trap\b)re"};
    const std::regex stopped{R"re(callq\s+nex_rt_trap\s+ud2\b)re"};
    for (const Profile profile : kProfiles) {
        const auto bytes =
            emit(made.lowered.module, made.typed.checked.map,
                 {.profile = profile, .form = Form::assembly, .path_prefix = "src/", .probes = {}});
        ASSERT_TRUE(bytes.has_value()) << bytes.error();
        std::string text(bytes->size(), '\0');
        std::ranges::copy(*bytes, std::as_writable_bytes(std::span{text}).begin());
        const auto count = [&text](const std::regex& pattern) {
            return std::distance(std::sregex_iterator{text.begin(), text.end(), pattern},
                                 std::sregex_iterator{});
        };
        EXPECT_GT(count(call), 0) << text;
        EXPECT_EQ(count(call), count(stopped)) << name_of(profile) << '\n' << text;
    }
}

TEST_F(NativeMain, AModuleWithoutAnEntryIsAFault) {
    const Made made = lower_fixture::made(one("fn helper() {}\n"), {.for_build = true});
    EXPECT_EQ(emitted(made, Form::object, Runtime::real).error_or("no error"),
              "the module has no entry to start at");
}

// ----- nex build -----

// A library holds only the object of the package.
TEST_F(NativeMain, NexBuildOptimizesOnlyWithItsOption) {
    nex_test::write_bytes((folder() / "library.nex").string(),
                          "pub fn mean(a: u32, b: u32) -> u32 { return (a + b) / 2 }\n");
    expect_built({L"build", L"-o", L"debug.lib", L"library.nex"});
    expect_built({L"build", L"--release", L"-o", L"release.lib", L"library.nex"});
    const std::size_t release = read_text(folder() / "release.lib").size();
    EXPECT_GT(release, 0U);
    EXPECT_LT(release, read_text(folder() / "debug.lib").size());
}

TEST_F(NativeMain, AReleaseOfNexBuildKeepsItsTrap) {
    nex_test::write_bytes((folder() / "program.nex").string(),
                          "fn next(x: u8) -> u8 { return x + 1 }\nfn main() { _ = next(255) }\n");
    expect_built({L"build", L"--release", L"-o", L"program.exe", L"program.nex"});
    expect_run(folder() / "program.exe", {}, kTrapped,
               "nex: trap: overflow at program.nex:1:31-1:36\n");
}

}  // namespace
}  // namespace nex::native
