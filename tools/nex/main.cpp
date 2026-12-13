// The nex command-line driver. main is the process boundary: it passes the arguments to run_check,
// writes its bytes unchanged, and turns an exception into a message and an exit status.
#include "nex/check.hpp"
#include "nex/stdio_mode.hpp"

#include <cstddef>
#include <cstdio>
#include <exception>
#include <print>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace {

// The status of an internal failure, EX_SOFTWARE of sysexits.h. Outside the 0 to 2 that the
// contract names, so that a failure is never read as a diagnostic.
constexpr int kInternalStatus = 70;

// Writes the bytes to the stream as they are. False when the write fails.
[[nodiscard]] bool write_bytes(std::FILE* stream, std::string_view bytes) {
    return std::fwrite(bytes.data(), 1U, bytes.size(), stream) == bytes.size() &&
           std::fflush(stream) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (!nex::use_binary_standard_streams()) {
            std::println(stderr, "nex: cannot set binary mode on the standard streams");
            return kInternalStatus;
        }
        const std::span<char*> raw{argv, static_cast<std::size_t>(argc)};
        std::vector<std::string_view> arguments;
        for (const char* argument : raw | std::views::drop(1)) {
            arguments.emplace_back(argument);
        }
        const nex::CheckRun run = nex::run_check(arguments);
        if (!write_bytes(stdout, run.out) || !write_bytes(stderr, run.err)) {
            return kInternalStatus;
        }
        return run.status;
    } catch (const std::exception& error) {
        std::println(stderr, "nex: internal error: {}", error.what());
        return kInternalStatus;
    }
}
