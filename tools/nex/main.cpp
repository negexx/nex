// The nex command-line driver. main is the process boundary: it passes the arguments to run_build
// for the build command and else to run_check, writes the bytes unchanged, and turns an exception
// into a message and an exit status.
#include "nex/build.hpp"
#include "nex/check.hpp"
#include "nex/native_path.hpp"
#include "nex/stdio_mode.hpp"

#include <cstddef>
#include <cstdio>
#include <exception>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace {

// The exit status for what is about the command and not about the source.
constexpr int kUsageStatus = 2;

// Writes the bytes to the stream as they are. C stdio is used, not std::print, because the bytes
// must reach the stream unchanged: the binary mode is set on the C runtime's descriptors
// (stdio_mode.hpp), and std::print transcodes when the stream is a console.
//
// False when the write fails: fwrite stores fewer bytes, fflush fails, or the stream's error
// indicator is set. The indicator is checked as well because the UCRT buffers standard error
// briefly during fwrite, so a flush that fails can leave fwrite with the full count and fflush
// returning 0 while the indicator is set. It is cleared first, so that an error from before this
// write does not count.
[[nodiscard]] bool write_bytes(std::FILE* stream, std::string_view bytes) noexcept {
    std::clearerr(stream);
    return std::fwrite(bytes.data(), 1U, bytes.size(), stream) == bytes.size() &&
           std::fflush(stream) == 0 && std::ferror(stream) == 0;
}

// Tells the user about a failure on standard error. It is best effort, and it never throws: the
// failed stream may be standard error itself.
void report(std::string_view message) noexcept { static_cast<void>(write_bytes(stderr, message)); }

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::span<char*> raw{argv, static_cast<std::size_t>(argc)};
        const auto arguments =
            raw | std::views::drop(1) | std::ranges::to<std::vector<std::string_view>>();
        // run_check reports a missing and an unknown command.
        const bool build = !arguments.empty() && arguments.front() == "build";
        // build writes a file that an argument names, so it takes no argument that was changed on
        // the way here.
        if (build && !nex::arguments_are_exact()) {
            report("nex: an argument has a character that the code page of Windows cannot hold: "
                   "rename it, or use a path without it\n");
            return kUsageStatus;
        }
        const nex::CheckRun run = build ? nex::run_build(arguments) : nex::run_check(arguments);
        // Each stream is set to binary mode only when this run writes to it. A text run writes
        // standard error alone, so a closed standard output does not fail it.
        if ((!run.out.empty() && !nex::use_binary_mode(nex::StandardStream::output)) ||
            (!run.err.empty() && !nex::use_binary_mode(nex::StandardStream::error))) {
            report("nex: cannot set binary mode on the standard streams\n");
            return nex::kInternalStatus;
        }
        if (!run.out.empty() && !write_bytes(stdout, run.out)) {
            report("nex: cannot write to standard output\n");
            return nex::kInternalStatus;
        }
        if (!run.err.empty() && !write_bytes(stderr, run.err)) {
            return nex::kInternalStatus;
        }
        return run.status;
    } catch (const std::exception& error) {
        report("nex: internal error: ");
        report(error.what());
        report("\n");
        return nex::kInternalStatus;
    }
}
