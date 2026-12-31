// nex_rt over Win32. It calls nothing of the C++ standard library, and needs of the C runtime only
// what the compiler itself uses, so a C host can link it.
#include "runtime/nex_rt.hpp"

#include "runtime/vec_rt.hpp"

#include <fileapi.h>
#include <handleapi.h>
#include <heapapi.h>
#include <minwindef.h>
#include <processenv.h>
#include <processthreadsapi.h>
#include <stringapiset.h>
#include <winbase.h>
#include <winnls.h>
#include <winnt.h>

#include <climits>
#include <cstdint>

namespace {

// The status of a process that ends itself because it cannot go on (STATUS_STACK_BUFFER_OVERRUN,
// which __fastfail uses too).
constexpr UINT kTrapStatus = 0xC0000409;

// Writes to standard error. Each piece goes out as it comes, so that a trap needs no memory. A
// failed write is ignored: there is nowhere to report it, and the process ends the same way.
void write(const char* text, DWORD length) noexcept {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, length, &written, nullptr);
}

// A text with a final NUL.
void write(const char* text) noexcept { write(text, static_cast<DWORD>(lstrlenA(text))); }

void write(std::uint32_t number) noexcept {
    std::uint32_t unit = 1;
    while (number / unit >= 10) {
        unit *= 10;
    }
    for (; unit > 0; unit /= 10) {
        const char digit = static_cast<char>('0' + (number / unit % 10));
        write(&digit, 1);
    }
}

void write_place(std::uint32_t line, std::uint32_t column) noexcept {
    write(line);
    write(":");
    write(column);
}

[[nodiscard]] constexpr const char* name_of(RtTrap kind) noexcept {
    switch (kind) {
        case RtTrap::overflow:
            return "overflow";
        case RtTrap::zero_divisor:
            return "zero divisor";
        case RtTrap::index:
            return "index";
        case RtTrap::range:
            return "range";
        case RtTrap::assertion:
            return "assertion";
        case RtTrap::no_capacity:
            return "no capacity";
    }
    return "unknown";
}

// A path for Windows, in memory of its own.
class WidePath {
public:
    // Without a text where the path is empty, is not UTF-8, has a NUL in it or is too long.
    WidePath(const char* path, std::uint64_t length) noexcept {
        if (length > INT_MAX) {
            return;
        }
        const int bytes = static_cast<int>(length);
        const int size =
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, bytes, nullptr, 0);
        if (size == 0) {
            return;
        }
        // The zeroed memory gives the final NUL.
        text_ = static_cast<wchar_t*>(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                      (static_cast<std::uint64_t>(size) + 1) * sizeof(wchar_t)));
        // Windows would stop at a NUL in the path and open another file.
        is_valid_ =
            text_ != nullptr &&
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, bytes, text_, size) == size &&
            lstrlenW(text_) == size;
    }

    ~WidePath() {
        if (text_ != nullptr) {
            HeapFree(GetProcessHeap(), 0, text_);
        }
    }

    WidePath(const WidePath&) = delete;
    WidePath(WidePath&&) = delete;
    WidePath& operator=(const WidePath&) = delete;
    WidePath& operator=(WidePath&&) = delete;

    // Null where there is none.
    [[nodiscard]] const wchar_t* text() const noexcept { return is_valid_ ? text_ : nullptr; }

private:
    wchar_t* text_{};
    bool is_valid_{};
};

// HeapAlloc aligns to 16 bytes on x64, which is the most that is asked for.
void* allocate_on_heap(std::uint64_t size, std::uint64_t /*align*/) noexcept {
    return HeapAlloc(GetProcessHeap(), 0, size);
}

void release_on_heap(void* block, std::uint64_t /*size*/, std::uint64_t /*align*/) noexcept {
    HeapFree(GetProcessHeap(), 0, block);
}

}  // namespace

const RtProvider nex_rt_heap{.allocate = &allocate_on_heap, .release = &release_on_heap};

std::uint32_t nex_rt_vec_reserve(RtVec* vec, std::uint64_t additional, std::uint64_t stride,
                                 std::uint64_t align) noexcept {
    return nex::rt::reserve(*vec, additional, stride, align) ? 1 : 0;
}

void nex_rt_vec_release(const RtVec* vec, std::uint64_t stride, std::uint64_t align) noexcept {
    nex::rt::release(*vec, stride, align);
}

void nex_rt_trap(RtTrap kind, const RtSite* site) noexcept {
    write("nex: trap: ");
    write(name_of(kind));
    write(" at ");
    write(site->path, static_cast<DWORD>(site->path_length));
    write(":");
    write_place(site->begin_line, site->begin_column);
    write("-");
    write_place(site->end_line, site->end_column);
    write("\n");
    // It does not return for the process that calls it. The loop tells the compiler so.
    for (;;) {
        TerminateProcess(GetCurrentProcess(), kTrapStatus);
    }
}

void nex_rt_report_error(const char* name, std::uint64_t length) noexcept {
    write("nex: error: ");
    write(name, static_cast<DWORD>(length));
    write("\n");
}

std::uint32_t nex_rt_file_open(const char* path, std::uint64_t length, void** file) noexcept {
    const WidePath wide{path, length};
    if (wide.text() == nullptr) {
        return 0;
    }
    // Other handles may do anything with the file meanwhile, as on other systems.
    auto* const opened = CreateFileW(wide.text(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (opened == INVALID_HANDLE_VALUE) {
        return 0;
    }
    *file = opened;
    return 1;
}

std::uint32_t nex_rt_file_close(void* file) noexcept { return CloseHandle(file) != 0 ? 1 : 0; }

void nex_rt_file_drop(void* file) noexcept { CloseHandle(file); }
