// The runtime that native Nex code calls: traps, the error of a hosted main, File, and the memory
// of a Vec. This is the contract between the code generator, nex_rt and the test hosts that stand
// in for it, so the names, the numbers and the layout are all part of it.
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

// The provider of the memory of a Vec; an Allocator is a pointer to one. Internal to the compiler
// and its runtime, not a stable ABI (ADR 0050, row 13).
struct RtProvider {
    // Null where it fails. The size is never 0 and the alignment is at most 16.
    void* (*allocate)(std::uint64_t size, std::uint64_t align) noexcept;
    // Takes back a block, with the size and alignment that it was asked for with.
    void (*release)(void* block, std::uint64_t size, std::uint64_t align) noexcept;
};

// The layout of a Vec: 32 bytes, of which the first two words are those of a view. The data is null
// where it has no block, which is also the case for every Vec of elements of size zero.
struct RtVec {
    void* data;
    std::uint64_t length;
    std::uint64_t capacity;  // in elements
    const RtProvider* provider;
};

// The provider over the heap of the process, which Allocator.heap() gives.
// NOLINTNEXTLINE(readability-identifier-naming): a symbol of the C interface, as its functions are
extern const RtProvider nex_rt_heap;

// 1 when there is room for that many more elements of the stride, after a new block where one is
// needed (vec_growth.hpp). 0 changes nothing: the request is past the limit, or the provider
// failed.
std::uint32_t nex_rt_vec_reserve(RtVec* vec, std::uint64_t additional, std::uint64_t stride,
                                 std::uint64_t align) noexcept;

// Gives the block back, where there is one. The elements are cleaned up before.
void nex_rt_vec_release(const RtVec* vec, std::uint64_t stride, std::uint64_t align) noexcept;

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
