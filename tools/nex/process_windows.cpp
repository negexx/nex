#include "nex/native_path.hpp"
#include "nex/process.hpp"

// The headers that declare what is used. The build puts windows.h before them (CMakeLists.txt).
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <jobapi2.h>
#include <libloaderapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <namedpipeapi.h>
#include <processenv.h>
#include <processthreadsapi.h>
#include <stringapiset.h>
#include <synchapi.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <winnt.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace nex {

namespace {

namespace fs = std::filesystem;

using Fault = std::unexpected<std::string>;

struct CloseHandleOf {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};

using Handle = std::unique_ptr<void, CloseHandleOf>;

// A pipe whose write end a child inherits.
struct Pipe {
    Handle read;
    Handle write;
};

// With the reason of a failed call.
[[nodiscard]] Fault cannot_run(const fs::path& program, DWORD error) {
    return Fault(
        std::format("{} cannot be run (Windows error {})", utf8_path_text(program), error));
}

[[nodiscard]] std::optional<Pipe> make_pipe() {
    SECURITY_ATTRIBUTES inherited{
        .nLength = sizeof inherited, .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE read = nullptr;
    HANDLE write = nullptr;
    if (CreatePipe(&read, &write, &inherited, 0) == 0) {
        return std::nullopt;
    }
    Pipe pipe{.read = Handle{read}, .write = Handle{write}};
    if (SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0) == 0) {
        return std::nullopt;
    }
    return pipe;
}

// All that is written until the last write end is closed, which Windows reports as a broken pipe.
// Another failure is the error.
[[nodiscard]] std::expected<std::string, DWORD> read_all(HANDLE pipe) {
    std::string text;
    std::array<char, 4096> buffer{};
    DWORD count = 0;
    while (ReadFile(pipe, buffer.data(), DWORD{buffer.size()}, &count, nullptr) != 0) {
        text.append(buffer.data(), count);
    }
    if (const DWORD error = GetLastError(); error != ERROR_BROKEN_PIPE) {
        return std::unexpected(error);
    }
    return text;
}

[[nodiscard]] bool equal_ignoring_case(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

struct FreeEnvironment {
    void operator()(wchar_t* strings) const noexcept { FreeEnvironmentStringsW(strings); }
};

// The environment of this process without the variables: "name=value", each with a NUL after it,
// and one more NUL at the end. None where the system does not give it.
[[nodiscard]] std::optional<std::wstring>
environment_without(std::span<const std::wstring_view> removed) {
    const std::unique_ptr<wchar_t, FreeEnvironment> strings{GetEnvironmentStringsW()};
    if (!strings) {
        return std::nullopt;
    }
    std::wstring block;
    const wchar_t* at = strings.get();
    while (*at != L'\0') {
        const std::wstring_view entry{at};
        // Windows keeps the directory of each drive in a variable whose name starts with '='.
        const std::wstring_view name = entry.substr(0, entry.find(L'=', 1));
        if (std::ranges::none_of(removed, [name](std::wstring_view other) {
                return equal_ignoring_case(name, other);
            })) {
            block += entry;
            block.push_back(L'\0');
        }
        at = std::next(at, static_cast<std::ptrdiff_t>(entry.size()) + 1);
    }
    block.push_back(L'\0');
    return block;
}

// A job whose processes end with its handle, so also when this process is ended from outside.
[[nodiscard]] Handle make_job() {
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits,
                                       sizeof limits) == 0) {
        return nullptr;
    }
    return job;
}

}  // namespace

std::wstring quote_argument(std::wstring_view argument) {
    std::wstring text{L'"'};
    // Backslashes stand for themselves, but not before a quote.
    std::size_t backslashes = 0;
    for (const wchar_t unit : argument) {
        if (unit == L'"') {
            text.append(backslashes + 1, L'\\');
        }
        backslashes = unit == L'\\' ? backslashes + 1 : 0;
        text.push_back(unit);
    }
    text.append(backslashes, L'\\');
    text.push_back(L'"');
    return text;
}

std::expected<Ended, std::string>
run_process(const fs::path& program, std::span<const std::wstring> arguments,
            const fs::path& directory, std::span<const std::wstring_view> removed_variables) {
    if (!equal_ignoring_case(program.extension().native(), L".exe")) {
        return Fault(utf8_path_text(program) + " is not an .exe");
    }
    // Each is checked before the next call, which would replace its error.
    std::optional<std::wstring> environment = environment_without(removed_variables);
    if (!environment) {
        return cannot_run(program, GetLastError());
    }
    const Handle job = make_job();
    if (!job) {
        return cannot_run(program, GetLastError());
    }
    std::optional<Pipe> pipe = make_pipe();
    if (!pipe) {
        return cannot_run(program, GetLastError());
    }
    std::wstring line = quote_argument(program.native());
    for (const std::wstring& argument : arguments) {
        line += L' ';
        line += quote_argument(argument);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = pipe->write.get();
    startup.hStdError = pipe->write.get();
    PROCESS_INFORMATION made{};
    // It is suspended until it is in the job, so that nothing of it can run outside.
    if (CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                       CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                       environment->data(), directory.c_str(), &startup, &made) == 0) {
        const DWORD error = GetLastError();
        if (error == ERROR_DIRECTORY) {
            return Fault(std::format("{} cannot be the directory of a process: it is missing, no "
                                     "folder or too long",
                                     utf8_path_text(directory)));
        }
        return cannot_run(program, error);
    }
    const Handle process{made.hProcess};
    const Handle thread{made.hThread};
    if (AssignProcessToJobObject(job.get(), process.get()) == 0 ||
        ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        const DWORD error = GetLastError();
        TerminateProcess(process.get(), 1);
        return cannot_run(program, error);
    }
    // The child has its own, and the reading ends when that one is closed. It comes before the
    // wait, as a child stops at a full pipe. After a failure the job ends the child.
    pipe->write.reset();
    std::expected<std::string, DWORD> output = read_all(pipe->read.get());
    if (!output) {
        return Fault(std::format("the output of {} cannot be read (Windows error {})",
                                 utf8_path_text(program), output.error()));
    }
    DWORD status = 0;
    if (WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 ||
        GetExitCodeProcess(process.get(), &status) == 0) {
        return cannot_run(program, GetLastError());
    }
    return Ended{.status = status, .output = *std::move(output)};
}

std::optional<std::wstring> environment_variable(const std::wstring& name) {
    // The size counts the final NUL, and the length that a filled buffer gives does not.
    std::wstring value(GetEnvironmentVariableW(name.c_str(), nullptr, 0), L'\0');
    value.resize(
        GetEnvironmentVariableW(name.c_str(), value.data(), static_cast<DWORD>(value.size())));
    if (value.empty()) {
        return std::nullopt;
    }
    return value;
}

fs::path program_folder() {
    // The longest path that Windows has.
    constexpr std::size_t kMaxUnits = 32'768;
    std::wstring path(kMaxUnits, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), DWORD{kMaxUnits});
    if (length == kMaxUnits) {
        return {};
    }
    path.resize(length);
    return fs::path{path}.parent_path();
}

}  // namespace nex
