// The nex build command. Like run_check, it returns the bytes and the exit status and writes
// nothing itself to the streams. It does not build anything yet: without the native backend it
// names the switch that enables it, and with the backend it says that it is not available yet.
#pragma once

#include "nex/check.hpp"
#include "nex/source_input.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace nex {

// Runs nex build on the arguments after the program name, so args[0] is "build". limit is the
// largest source file that is read, as for run_check.
[[nodiscard]] CheckRun run_build(std::span<const std::string_view> args,
                                 std::uintmax_t limit = kSourceSizeLimit);

}  // namespace nex
