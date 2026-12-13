// The nex check command: its arguments, reading one file, checking that the file is valid UTF-8,
// and choosing what goes to standard output and standard error. It returns the bytes and the exit
// status and writes nothing itself, so the unit tests call it without a process.
#pragma once

#include "support/diagnostic.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace nex {

// What nex check writes, byte for byte, and the exit status it returns. A usage error fills err
// only.
struct CheckRun {
    int status{};
    std::string out;
    std::string err;
};

// Runs nex check on the arguments after the program name, so args[0] is "check". Returns 0 when no
// diagnostic has severity error, 1 when one does, and 2 for a usage error.
[[nodiscard]] CheckRun run_check(std::span<const std::string_view> args);

// The NX0002 diagnostic for a file of size bytes, or nothing when a 32-bit byte offset can address
// the whole file. run_check uses it before it reads a file, so a file of 4 GiB or more is never
// read into memory. It is a separate function so that the limit can be tested without such a file.
[[nodiscard]] std::optional<Diagnostic> too_large_diagnostic(std::string_view path,
                                                             std::uintmax_t size);

}  // namespace nex
