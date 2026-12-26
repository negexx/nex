// The nex check command: its arguments, reading a file or a package (package_load.hpp), parsing,
// resolving names (nex_names), checking types and ownership (nex_analysis) and choosing what goes
// to standard output and standard error. It returns the bytes and the exit status and writes
// nothing itself, so the unit tests call it without a process.
#pragma once

#include "nex/source_input.hpp"

#include <cstdint>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>

namespace nex {

// The status of an internal failure, EX_SOFTWARE of sysexits.h. Outside 0, 1 and 2, so that a
// failure is never read as a diagnostic or a usage error.
inline constexpr int kInternalStatus = 70;

// What nex check writes, byte for byte, and the exit status it returns. A usage error fills err
// only.
struct CheckRun {
    int status{};
    std::string out;
    std::string err;
};

// Runs nex check on the arguments after the program name, so args[0] is "check". The path is a
// file or a package directory. Returns 0 when no diagnostic has severity error, 1 when one does,
// and 2 for a usage error. A file larger than limit bytes gets NX0002 and is not read. run_check
// uses kSourceSizeLimit; tests pass a small limit.
// --max-errors=<n> is the most diagnostics to report (0: all), in place of kDefaultMaxDiagnostics:
// lexical and syntax diagnostics per file, and the diagnostics of name resolution, then of type
// checking and then of ownership for the whole package. --emit=interface|deps|cfg|instances|ir
// puts that printed form in out when no diagnostic is an error. cfg is the control-flow graphs. A
// graph that does not verify, in any run, is kInternalStatus, with the problem in err. instances is
// the generic instances that the package reaches, one line each. ir is the typed IR of what is
// lowered: each function that is not lowered yet is an error, and the others are printed beside it.
[[nodiscard]] CheckRun run_check(std::span<const std::string_view> args,
                                 std::uintmax_t limit = kSourceSizeLimit);

// Checks a stream that holds the text of the file at path, whose size was measured as
// measured_size before it was read. This is what run_check does after it opens the file, and a
// test seam: a test passes a stream that fails the way a locked file does.
[[nodiscard]] CheckRun check_stream(std::string_view path, std::istream& input,
                                    std::uintmax_t measured_size, std::uintmax_t limit, bool json);

}  // namespace nex
