// The child processes of the driver, and what it asks the system about its own process. Part of the
// native backend only (NEX_ENABLE_LLVM=ON).
#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace nex {

// How a child process ended, and all that it wrote to its standard output and standard error.
struct Ended {
    std::uint32_t status{};
    std::string output;
};

// Runs an .exe in the directory and waits for its end. The program gets the arguments as they are:
// no shell reads them, so any other kind of file is refused, as Windows starts a shell for a batch
// file. It gets the environment of this process without the removed variables, and it ends when
// this process does. The error says in words why the program did not run or was not read.
[[nodiscard]] std::expected<Ended, std::string>
run_process(const std::filesystem::path& program, std::span<const std::wstring> arguments,
            const std::filesystem::path& directory,
            std::span<const std::wstring_view> removed_variables = {});

// The argument in quotes, as a program for Windows takes its command line apart. LLVM's tools read
// a response file by the same rules.
[[nodiscard]] std::wstring quote_argument(std::wstring_view argument);

// A variable of the environment, or none where it is not set or is empty.
[[nodiscard]] std::optional<std::wstring> environment_variable(const std::wstring& name);

// The folder of the running program, or an empty path where the system does not tell.
[[nodiscard]] std::filesystem::path program_folder();

}  // namespace nex
