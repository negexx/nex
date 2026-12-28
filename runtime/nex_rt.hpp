// The runtime that native Nex code calls: traps, the error of a hosted main, and File. This is the
// contract between the code generator, nex_rt and the test hosts that stand in for it, so the
// names, the numbers and the layout are all part of it.
#pragma once

#include <cstdint>

extern "C" {

// Where a trap happened. The path has no final NUL. It is UTF-8 for a module of a package; for a
// file on its own it is as the argument names it, which on Windows is in the code page. Lines and
// columns count from 1, and the end is just past the range.
struct RtSite {
    const char* path;
    std::uint64_t path_length;
    std::uint32_t begin_line;
    std::uint32_t begin_column;
    std::uint32_t end_line;
    std::uint32_t end_column;
};

// The kinds of ir::TrapKind.
enum class RtTrap : std::uint8_t { overflow, zero_divisor, index, range, assertion, no_capacity };

// Ends the process.
[[noreturn]] void nex_rt_trap(RtTrap kind, const RtSite* site) noexcept;

// Reports the error that a hosted main ends with.
void nex_rt_report_error(const char* name, std::uint64_t length) noexcept;

// 1 when the file was opened, and then *file is set.
std::uint32_t nex_rt_file_open(const char* path, std::uint64_t length, void** file) noexcept;

// 1 when the file was closed without an error. The file is gone in either case.
std::uint32_t nex_rt_file_close(void* file) noexcept;

void nex_rt_file_drop(void* file) noexcept;

// A function was entered. Only the scripted runtime of the tests has it.
void nex_rt_called(const char* name, std::uint64_t length) noexcept;

}  // extern "C"
