#include "nex/native_path.hpp"
#include "nex/process.hpp"

// The headers that declare what is used. The build puts windows.h before them (CMakeLists.txt).
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <libloaderapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <namedpipeapi.h>
#include <processenv.h>
#include <processthreadsapi.h>
#include <stringapiset.h>
#include <synchapi.h>
#include <winbase.h>
#include <winnls.h>
#include <winnt.h>

#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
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

// The reason of the last failed Windows API call on this thread.
[[nodiscard]] Fault cannot_run(const fs::path& program) {
    const DWORD error = GetLastError();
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

// All that is written until the last write end is closed.
[[nodiscard]] std::string read_all(HANDLE pipe) {
    std::string text;
    std::array<char, 4096> buffer{};
    DWORD count = 0;
    while (ReadFile(pipe, buffer.data(), DWORD{buffer.size()}, &count, nullptr) != 0) {
        text.append(buffer.data(), count);
    }
    return text;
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

std::expected<Ended, std::string> run_process(const fs::path& program,
                                              std::span<const std::wstring> arguments,
                                              const fs::path& directory) {
    if (CompareStringOrdinal(program.extension().c_str(), -1, L".exe", -1, TRUE) != CSTR_EQUAL) {
        return Fault(utf8_path_text(program) + " is not an .exe");
    }
    std::optional<Pipe> pipe = make_pipe();
    if (!pipe) {
        return cannot_run(program);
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
    if (CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                       nullptr, directory.c_str(), &startup, &made) == 0) {
        return cannot_run(program);
    }
    const Handle process{made.hProcess};
    const Handle thread{made.hThread};
    // The child has its own, and the reading ends when that one is closed. It comes before the
    // wait, as a child stops at a full pipe.
    pipe->write.reset();
    std::string output = read_all(pipe->read.get());
    DWORD status = 0;
    if (WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 ||
        GetExitCodeProcess(process.get(), &status) == 0) {
        return cannot_run(program);
    }
    return Ended{.status = status, .output = std::move(output)};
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
