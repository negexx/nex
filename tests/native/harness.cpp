#include "native/harness.hpp"

#include "ir/eval.hpp"
#include "ir/ir.hpp"
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "native/image.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#ifdef _MSC_VER
#pragma warning(push)
// C4668 is an error under /w14668, and the Windows SDK headers use undefined macros in #if
#pragma warning(disable : 4668)
#endif
// NOLINTNEXTLINE(misc-include-cleaner): windows.h sets the architecture the headers below need
#include <windows.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
// The headers that declare what is used. They come after windows.h, which sets the target
// architecture macros that they cannot do without.
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <jobapi2.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <processthreadsapi.h>
#include <synchapi.h>
#include <winbase.h>
#include <winnt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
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
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

namespace fs = std::filesystem;

template <typename T> using Expected = std::expected<T, std::string>;
using Fault = std::unexpected<std::string>;

constexpr std::array kProfiles{Profile::debug, Profile::release};
constexpr std::string_view kPathPrefix{"src/"};
constexpr std::string_view kObjectFile{"program.obj"};
constexpr std::string_view kExportsFile{"exports.rsp"};
constexpr std::string_view kEventsFile{"events.txt"};
constexpr std::string_view kLogFile{"log.txt"};

// ----- Files -----

[[nodiscard]] std::string read_text(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] Expected<void> write_text(const fs::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    if (file.fail()) {
        return Fault("a file of the run cannot be written");
    }
    return {};
}

[[nodiscard]] std::string text_of(std::span<const std::byte> bytes) {
    std::string text(bytes.size(), '\0');
    std::ranges::copy(bytes, std::as_writable_bytes(std::span{text}).begin());
    return text;
}

// ----- Processes -----

struct CloseHandleOf {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};

using Handle = std::unique_ptr<void, CloseHandleOf>;

[[nodiscard]] std::unexpected<std::string> system_fault(std::string_view what) {
    return Fault(std::format("{} (error {})", what, GetLastError()));
}

// A job whose processes end with its handle, so also when this process is ended from outside.
[[nodiscard]] Expected<Handle> make_job() {
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits,
                                        sizeof limits) == 0) {
        return system_fault("a job cannot be made");
    }
    return job;
}

// What the child prints, which it inherits.
[[nodiscard]] Expected<Handle> open_log(const fs::path& path) {
    SECURITY_ATTRIBUTES inherited{
        .nLength = sizeof inherited, .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    auto* const log = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) {
        return system_fault("the log cannot be written");
    }
    return Handle{log};
}

// A program with its arguments. The environment is this process's own where none is given, and
// else that alone: "name=value", each with a NUL after it.
struct Command {
    fs::path program;
    std::wstring arguments;
    std::optional<std::string> environment = std::nullopt;
};

struct Child {
    Handle process;
    Handle thread;
};

// Starts it in the job, in the directory, with its output in the log. It is suspended until it is
// in the job, so that nothing of it can run outside.
[[nodiscard]] Expected<Child> start(Command command, const fs::path& directory, HANDLE job) {
    const Expected<Handle> log = open_log(directory / kLogFile);
    if (!log) {
        return Fault(log.error());
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = log->get();
    startup.hStdError = log->get();
    std::wstring line = std::format(L"\"{}\" {}", command.program.native(), command.arguments);
    PROCESS_INFORMATION made{};
    if (CreateProcessW(command.program.c_str(), line.data(), nullptr, nullptr, TRUE,
                       CREATE_SUSPENDED | CREATE_NO_WINDOW,
                       command.environment ? command.environment->data() : nullptr,
                       directory.c_str(), &startup, &made) == 0) {
        return system_fault(command.program.filename().string() + " cannot be started");
    }
    Child child{.process = Handle{made.hProcess}, .thread = Handle{made.hThread}};
    if (AssignProcessToJobObject(job, child.process.get()) == 0 ||
        ResumeThread(child.thread.get()) == static_cast<DWORD>(-1)) {
        const auto fault = system_fault("a process cannot be put in its job");
        TerminateProcess(child.process.get(), 1);
        return fault;
    }
    return child;
}

// The exit status, or none where the process was still running at the limit. Then it is ended, and
// has ended when this returns.
[[nodiscard]] Expected<std::optional<std::uint32_t>>
run_process(Command command, const fs::path& directory, std::chrono::milliseconds limit) {
    constexpr DWORD kEndLimit = 10'000;
    const Expected<Handle> job = make_job();
    if (!job) {
        return Fault(job.error());
    }
    const Expected<Child> child = start(std::move(command), directory, job->get());
    if (!child) {
        return Fault(child.error());
    }
    auto* const process = child->process.get();
    const DWORD waited = WaitForSingleObject(process, static_cast<DWORD>(limit.count()));
    if (waited != WAIT_OBJECT_0) {
        TerminateJobObject(job->get(), 1);
        if (WaitForSingleObject(process, kEndLimit) != WAIT_OBJECT_0) {
            return Fault("a process does not end");
        }
        if (waited == WAIT_FAILED) {
            return Fault("a process cannot be waited for");
        }
        return std::nullopt;
    }
    DWORD status = 0;
    if (GetExitCodeProcess(process, &status) == 0) {
        return system_fault("a process has no status");
    }
    return status;
}

// ----- Building -----

// The name that a function is exported by.
[[nodiscard]] std::string probe_of(std::uint32_t function) {
    return std::format("nex_probe_{}", function);
}

[[nodiscard]] Expected<void> link(const fs::path& directory) {
    // The fixed options, with the libraries and the scripted runtime, are a file of the build.
    const Command linker{.program = fs::path{NEX_NATIVE_LINKER},
                         .arguments = std::format(
                             L"\"@{}\" @{} {} /out:{}", fs::path{NEX_NATIVE_LINK_OPTIONS}.native(),
                             fs::path{kExportsFile}.native(), fs::path{kObjectFile}.native(),
                             fs::path{kProgramFile}.native())};
    const auto status = run_process(linker, directory, kRunLimit);
    if (!status) {
        return Fault(status.error());
    }
    if (*status != 0U) {
        return Fault("the program does not link: " + read_text(directory / kLogFile));
    }
    return {};
}

// ----- Running -----

[[nodiscard]] std::string list_of(const std::vector<std::uint32_t>& numbers) {
    std::string list;
    for (const std::uint32_t number : numbers) {
        std::format_to(std::back_inserter(list), "{}{}", list.empty() ? "" : ",", number);
    }
    return list;
}

// The script for scripted_rt.cpp. The runner needs nothing else, so nothing else can change it.
[[nodiscard]] std::string environment_of(const ir::eval::Script& script, std::uint32_t first_file) {
    std::string block;
    for (const auto& [name, value] :
         {std::pair{kEventsVariable, std::string{kEventsFile}},
          std::pair{kOpensVariable, list_of(script.failing_opens)},
          std::pair{kClosesVariable, list_of(script.failing_closes)},
          std::pair{kAllocationsVariable, list_of(script.failing_allocations)},
          std::pair{kFirstFileVariable, std::format("{}", first_file)}}) {
        std::format_to(std::back_inserter(block), "{}={}", name, value);
        block.push_back('\0');
    }
    return block;
}

[[nodiscard]] Events read_events(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    Events events;
    for (std::string line; std::getline(file, line);) {
        events.push_back(line);
    }
    return events;
}

// Both sides write a trap so.
[[nodiscard]] std::string trap_at(ir::TrapKind kind, std::string_view site) {
    return std::format("trap {} at {}", lower_fixture::to_string(kind), site);
}

// "trap 0 main.nex:2:12-2:17", as the scripted runtime writes it, in the words of a case; none for
// any other line.
[[nodiscard]] std::optional<std::string> trap_in(std::string_view line) {
    constexpr std::string_view kTrap{"trap "};
    if (!line.starts_with(kTrap)) {
        return std::nullopt;
    }
    line.remove_prefix(kTrap.size());
    const std::string_view digits = line.substr(0, line.find(' '));
    std::uint8_t number = 0;
    const auto [end, error] =
        std::from_chars(std::to_address(digits.begin()), std::to_address(digits.end()), number);
    if (error != std::errc{} || digits.size() == line.size() ||
        number > std::to_underlying(ir::TrapKind::no_capacity)) {
        return std::format("an unknown {}{}", kTrap, line);
    }
    return trap_at(static_cast<ir::TrapKind>(number), line.substr(digits.size() + 1));
}

// The result and the storages that a function left which returned.
[[nodiscard]] Expected<Left> left_by(const ir::Module& module, const Marshalled& call,
                                     const fs::path& directory) {
    const std::string bytes = read_text(directory / kDumpFile);
    return decode_dump(std::as_bytes(std::span{bytes})).and_then([&](const Dump& dump) {
        return read_back(module, call, dump);
    });
}

[[nodiscard]] NativeOutcome ended(std::string end, Events events = {}) {
    return {.end = std::move(end), .events = std::move(events), .storage = {}};
}

[[nodiscard]] NativeOutcome outcome_of(std::optional<std::uint32_t> status,
                                       const ir::Module& module, const Marshalled& call,
                                       const fs::path& directory) {
    Events events = read_events(directory / kEventsFile);
    if (!status) {
        return ended("timeout", std::move(events));
    }
    if (*status == static_cast<std::uint32_t>(kTrapStatus) && !events.empty()) {
        if (std::optional<std::string> trap = trap_in(events.back())) {
            events.pop_back();
            return ended(*std::move(trap), std::move(events));
        }
    }
    if (*status == static_cast<std::uint32_t>(kRunnerFault)) {
        return ended(read_text(directory / kLogFile), std::move(events));
    }
    if (*status != 0) {
        return ended(std::format("crashed with 0x{:08X}", *status), std::move(events));
    }
    Expected<Left> left = left_by(module, call, directory);
    if (!left) {
        return ended(left.error(), std::move(events));
    }
    return {.end = std::move(left->result),
            .events = std::move(events),
            .storage = std::move(left->storage)};
}

// ----- The interpreter -----

[[nodiscard]] std::string trap_of(const Made& made, const ir::eval::Trap& trap) {
    const SourceMap& sources = made.typed.checked.map;
    const auto path = sources.path(trap.span.file);
    const auto begin = sources.locate(trap.span.file, trap.span.begin);
    const auto end = sources.locate(trap.span.file, trap.span.end);
    if (!path || !begin || !end) {
        return "a trap at no place";
    }
    std::string_view shown = *path;
    if (shown.starts_with(kPathPrefix)) {
        shown.remove_prefix(kPathPrefix.size());
    }
    return trap_at(trap.kind, std::format("{}:{}:{}-{}:{}", shown, begin->line, begin->column,
                                          end->line, end->column));
}

// The function of the case, which must be the only one of its name.
[[nodiscard]] Expected<ir::FunctionId> function_of(const Made& made, const Case& of) {
    const std::vector<ir::FunctionId> found = lower_fixture::functions_named(made, of.function);
    if (found.size() != 1) {
        return Fault(std::format("{} functions are named {}", found.size(), of.function));
    }
    return found.front();
}

// ----- Comparing -----

[[nodiscard]] std::string shown(const std::string& text) { return text; }

[[nodiscard]] std::string shown(const Strings& lines) {
    std::string text;
    for (const std::string& line : lines) {
        std::format_to(std::back_inserter(text), "{}{}", text.empty() ? "" : "; ", line);
    }
    return std::format("({})", text);
}

template <typename T>
void compare(std::string_view what, const T& native, const T& interpreted, const T& expected,
             Strings& found) {
    if (native != interpreted) {
        found.push_back(std::format("{}: native code gives {}, the interpreter {}", what,
                                    shown(native), shown(interpreted)));
    }
    if (native != expected) {
        found.push_back(std::format("{}: native code gives {}, expected {}", what, shown(native),
                                    shown(expected)));
    }
    if (interpreted != expected) {
        found.push_back(std::format("{}: the interpreter gives {}, expected {}", what,
                                    shown(interpreted), shown(expected)));
    }
}

// The number of cases that ran.
[[nodiscard]] std::size_t expect_agreement(const Made& made, std::span<const Case> cases,
                                           Profile profile) {
    const auto program = NativeProgram::build(made, profile);
    if (!program) {
        ADD_FAILURE() << program.error();
        return 0;
    }
    std::size_t ran = 0;
    for (const Case& of : cases) {
        for (const std::string& line :
             disagreements(of, program->run(of), run_interpreted(made, of))) {
            ADD_FAILURE() << (profile == Profile::debug ? "debug, " : "release, ") << of.function
                          << ", " << of.name << ": " << line;
        }
        ++ran;
    }
    return ran;
}

}  // namespace

// ----- The interface -----

std::expected<NativeProgram, std::string> NativeProgram::build(const Made& made, Profile profile) {
    NativeProgram program{made};
    const ir::Module& module = made.lowered.module;
    Options options{.profile = profile,
                    .form = Form::object,
                    .path_prefix = std::string{kPathPrefix},
                    .probes = {},
                    .trace_calls = true};
    // What the runner places and reads the blocks of a run with (scripted_rt.hpp).
    std::string exports{
        "/export:nex_test_provider\n/export:nex_test_adopt\n/export:nex_test_live\n"};
    for (std::uint32_t at = 0; at < module.functions.size(); ++at) {
        options.probes.push_back({.function = {at}, .symbol = probe_of(at)});
        std::format_to(std::back_inserter(exports), "/export:{}\n", probe_of(at));
    }
    const fs::path directory = program.directory();
    return emit(module, made.typed.checked.map, options)
        .and_then([&](const std::vector<std::byte>& object) {
            return write_text(directory / kObjectFile, text_of(object));
        })
        .and_then([&] { return write_text(directory / kExportsFile, exports); })
        .and_then([&] { return link(directory); })
        .transform([&] { return std::move(program); });
}

NativeOutcome NativeProgram::run(const Case& of, std::chrono::milliseconds limit) const {
    const ir::Module& module = made_->lowered.module;
    const Expected<ir::FunctionId> id = function_of(*made_, of);
    if (!id) {
        return ended(id.error());
    }
    const std::vector<ir::eval::Value> arguments = of.arguments();
    const Expected<Marshalled> call = marshal(module, module.functions[id->index], arguments);
    if (!call) {
        return ended(call.error());
    }
    // What an earlier run left must not be read as this one's.
    const fs::path directory = this->directory();
    std::error_code error;
    for (const auto name : {kDumpFile, kEventsFile}) {
        fs::remove(directory / name, error);
        if (error) {
            return ended("a file of an earlier run cannot be removed: " + error.message());
        }
    }
    if (const auto written = write_text(directory / kImageFile, text_of(encode(call->image)));
        !written) {
        return ended(written.error());
    }
    const std::string symbol = probe_of(id->index);
    const auto status = run_process({.program = fs::path{NEX_NATIVE_RUNNER},
                                     .arguments = std::wstring{symbol.begin(), symbol.end()},
                                     .environment = environment_of(of.script, call->first_file)},
                                    directory, limit);
    return status ? outcome_of(*status, module, *call, directory) : ended(status.error());
}

NativeOutcome run_native(const Made& made, const Case& of, Profile profile) {
    const auto program = NativeProgram::build(made, profile);
    return program ? program->run(of) : ended(program.error());
}

NativeOutcome run_interpreted(const Made& made, const Case& of) {
    const ir::Module& module = made.lowered.module;
    const Expected<ir::FunctionId> id = function_of(made, of);
    if (!id) {
        return ended(id.error());
    }
    const std::vector<ir::eval::Value> arguments = of.arguments();
    const Expected<Marshalled> call = marshal(module, module.functions[id->index], arguments);
    if (!call) {
        return ended(call.error());
    }
    const ir::eval::Outcome outcome = lower_fixture::run(made, *id, arguments, of.script);
    Events events;
    for (const ir::eval::Event& event : outcome.events) {
        // Native code has no event for the Vec itself, only for its block.
        if (event.kind != ir::eval::EventKind::vec_cleaned) {
            events.push_back(to_string(event));
        }
    }
    if (const auto* trap = std::get_if<ir::eval::Trap>(&outcome.end)) {
        return ended(trap_of(made, *trap), std::move(events));
    }
    if (const auto* value = std::get_if<ir::eval::Value>(&outcome.end)) {
        Left left = describe(module, *call, *value);
        return {.end = std::move(left.result),
                .events = std::move(events),
                .storage = std::move(left.storage)};
    }
    return ended(lower_fixture::end_of(made, outcome), std::move(events));
}

Strings disagreements(const Case& of, const NativeOutcome& native,
                      const NativeOutcome& interpreted) {
    Strings found;
    compare("end", native.end, interpreted.end, std::string{of.expected_end}, found);
    compare("events", native.events, interpreted.events, of.expected_events, found);
    compare("storage", native.storage, interpreted.storage, of.expected_storage, found);
    return found;
}

std::size_t expect_agreement(std::span<const Case> cases, const Lowering& lowering) {
    EXPECT_FALSE(cases.empty());
    std::size_t ran = 0;
    for (const auto neighbours : cases | std::views::chunk_by([](const Case& a, const Case& b) {
                                     return a.source == b.source;
                                 })) {
        ran += expect_agreement(lowering(neighbours.front().source), neighbours);
    }
    return ran;
}

std::size_t expect_agreement(const Made& made, std::span<const Case> cases) {
    EXPECT_FALSE(cases.empty());
    EXPECT_EQ(lower_fixture::reports(made), Strings{});
    std::size_t ran = cases.size();
    for (const Profile profile : kProfiles) {
        ran = std::min(ran, expect_agreement(made, cases, profile));
    }
    return ran;
}

}  // namespace nex::native
