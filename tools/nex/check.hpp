// The nex check command: its arguments, reading a file or a package (package_load.hpp), parsing,
// resolving names (nex_names), checking types (nex_analysis) and choosing what goes to standard
// output and standard error. It returns the bytes and the exit status and writes nothing itself,
// so the unit tests call it without a process.
#pragma once

#include "support/diagnostic.hpp"

#include <cstdint>
#include <expected>
#include <iosfwd>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace nex {

// The largest file, in bytes, that nex check reads: a 32-bit byte offset addresses the whole file.
inline constexpr std::uintmax_t kSourceSizeLimit{std::numeric_limits<std::uint32_t>::max()};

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
// lexical and syntax diagnostics per file, and the diagnostics of name resolution and then of type
// checking for the whole package. --emit=interface|deps|cfg|instances puts that printed form in out
// when no diagnostic is an error. cfg is the control-flow graphs; one that does not verify is
// kInternalStatus, with the problem in err. instances is the generic instances that the package
// reaches, one line each.
[[nodiscard]] CheckRun run_check(std::span<const std::string_view> args,
                                 std::uintmax_t limit = kSourceSizeLimit);

// The NX0002 diagnostic for a file of size bytes, or nothing when a 32-bit byte offset can address
// the whole file. This also covers a stream read with a custom limit above the offset bound.
[[nodiscard]] std::optional<Diagnostic> too_large_diagnostic(std::string_view path,
                                                             std::uintmax_t size);

// A text that passed the limit while it was read: size is the number of bytes read when it did.
struct TextTooLarge {
    std::uintmax_t size{};
};

// A text that ended before the size measured for it: the stream stopped without a reported error,
// for example because the file was shortened or a byte range of it was locked. size is the number
// of bytes read.
struct TextEndedEarly {
    std::uintmax_t size{};
    std::uintmax_t expected_size{};
};

// Why reading a text stopped before its end: an I/O error, a text over the limit, or a text that
// ended before its measured size.
using ReadError = std::variant<std::error_code, TextTooLarge, TextEndedEarly>;

// Reads a stream to its end, in binary, and stops as soon as the text passes limit bytes. The text
// that is kept never exceeds limit bytes: the chunk that passes the limit is discarded, so at most
// one chunk beyond the limit is read. expected_size is the size measured before the read: a text
// of fewer bytes is an error, because a file buffer that hits an I/O error ends the stream as if
// the file had ended. A file that grew is read up to the limit.
// Linear in bytes read. Storage covers the larger of the bytes retained and the measured size
// when the latter fits both the limit and the offset range, plus a fixed-size chunk.
[[nodiscard]] std::expected<std::string, ReadError>
read_bounded(std::istream& input, std::uintmax_t expected_size, std::uintmax_t limit);

// Checks a stream that holds the text of the file at path, whose size was measured as
// measured_size before it was read. This is what run_check does after it opens the file, and a
// test seam: a test passes a stream that fails the way a locked file does.
[[nodiscard]] CheckRun check_stream(std::string_view path, std::istream& input,
                                    std::uintmax_t measured_size, std::uintmax_t limit, bool json);

}  // namespace nex
