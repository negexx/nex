// The nex command-line driver. main is the process boundary: it passes the arguments to run_check,
// writes its bytes unchanged, and turns an exception into a message and an exit status.
#include "nex/check.hpp"
#include "nex/stdio_mode.hpp"

#include <cstddef>
#include <cstdio>
#include <exception>
#include <format>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace {

// The status of an internal failure, EX_SOFTWARE of sysexits.h. Outside the 0 to 2 that the
// contract names, so that a failure is never read as a diagnostic.
constexpr int kInternalStatus = 70;

// Writes the bytes to the stream as they are. False when the write fails: fwrite stores fewer
// bytes, fflush fails, or the stream's error indicator is set. The indicator is checked as well
// because the UCRT buffers standard error briefly during fwrite, so a flush that fails can leave
// fwrite with the full count and fflush returning 0 while the indicator is set. It is cleared
// first, so that an error from before this write does not count.
[[nodiscard]] bool write_bytes(std::FILE* stream, std::string_view bytes) noexcept {
    std::clearerr(stream);
    return std::fwrite(bytes.data(), 1U, bytes.size(), stream) == bytes.size() &&
           std::fflush(stream) == 0 && std::ferror(stream) == 0;
}

// Tells the user about a failure on standard error. It is best effort, and it never throws: the
// failed stream may be standard error itself.
void report(std::string_view message) { static_cast<void>(write_bytes(stderr, message)); }

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::span<char*> raw{argv, static_cast<std::size_t>(argc)};
        std::vector<std::string_view> arguments;
        for (const char* argument : raw | std::views::drop(1)) {
            arguments.emplace_back(argument);
        }
        const nex::CheckRun run = nex::run_check(arguments);
        // Each stream is set to binary mode only when this run writes to it. A text run writes
        // standard error alone, so a closed standard output does not fail it.
        if ((!run.out.empty() && !nex::use_binary_mode(nex::StandardStream::output)) ||
            (!run.err.empty() && !nex::use_binary_mode(nex::StandardStream::error))) {
            report("nex: cannot set binary mode on the standard streams\n");
            return kInternalStatus;
        }
        if (!run.out.empty() && !write_bytes(stdout, run.out)) {
            report("nex: cannot write the JSON document\n");
            return kInternalStatus;
        }
        if (!run.err.empty() && !write_bytes(stderr, run.err)) {
            return kInternalStatus;
        }
        return run.status;
    } catch (const std::exception& error) {
        report(std::format("nex: internal error: {}\n", error.what()));
        return kInternalStatus;
    }
}
