#include "nex/native_path.hpp"

#ifdef _MSC_VER
#pragma warning(push)
// C4668 is an error under /w14668, and the Windows SDK headers use undefined macros in #if
#pragma warning(disable : 4668)
#endif
// NOLINTNEXTLINE(misc-include-cleaner): windows.h sets the architecture the headers below need
#include <windows.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
// The headers that declare what is used. They come after windows.h, which sets the target
// architecture macros that they cannot do without.
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <processenv.h>
#include <stringapiset.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <winnt.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace nex {

namespace {

// The error of the last failed Windows API call on this thread.
[[nodiscard]] std::error_code last_windows_error() {
    return std::error_code{static_cast<int>(GetLastError()), std::system_category()};
}

// Whether an error of a query means that the path names nothing: the errors that the status query
// of the MSVC library reads as "not found", a name that Windows cannot have among them.
[[nodiscard]] bool names_nothing(const std::error_code& error) noexcept {
    constexpr std::array<DWORD, 7> kNothing{
        ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND, ERROR_BAD_NETPATH,    ERROR_INVALID_NAME,
        ERROR_BAD_PATHNAME,   ERROR_DIRECTORY,      ERROR_NETNAME_DELETED};
    return std::ranges::any_of(
        kNothing, [&error](DWORD code) { return std::cmp_equal(error.value(), code); });
}

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

// A handle that can ask about a file or a directory and do nothing else: of the link itself with
// FILE_FLAG_OPEN_REPARSE_POINT in flags, else of what it leads to.
[[nodiscard]] std::expected<Handle, std::error_code>
open_to_query(const std::filesystem::path& path, DWORD flags) {
    auto* const handle =
        CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(last_windows_error());
    }
    return Handle{handle, &CloseHandle};
}

}  // namespace

std::expected<std::filesystem::path, std::error_code> native_path(std::string_view path) {
    if (path.empty()) {
        return std::filesystem::path{};
    }
    // The API takes the length as an int. std::in_range is used because windows.h defines max.
    if (!std::in_range<int>(path.size())) {
        return std::unexpected(std::make_error_code(std::errc::filename_too_long));
    }
    // The bytes travel with their length, so the call needs no terminating NUL.
    const std::span<const char> bytes{path};
    const int length = static_cast<int>(bytes.size());
    // The first call measures the UTF-16 text, the second fills it. MB_ERR_INVALID_CHARS makes a
    // byte that the code page cannot map a failure, not a replacement character.
    const int wide_size =
        MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, bytes.data(), length, nullptr, 0);
    if (wide_size == 0) {
        return std::unexpected(last_windows_error());
    }
    std::wstring wide(static_cast<std::size_t>(wide_size), L'\0');
    if (MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, bytes.data(), length, wide.data(),
                            wide_size) == 0) {
        return std::unexpected(last_windows_error());
    }
    return std::filesystem::path{std::move(wide)};
}

bool arguments_are_exact() noexcept {
    // Every character is in this one.
    if (GetACP() == CP_UTF8) {
        return true;
    }
    std::wstring_view line{GetCommandLineW()};
    // The name of the program is passed over: it names no file that nex reads or writes.
    const bool is_quoted = line.starts_with(L'"');
    const std::size_t end = is_quoted ? line.find(L'"', 1) : line.find_first_of(L" \t");
    line.remove_prefix(end == std::wstring_view::npos ? line.size() : end + 1);
    if (line.empty()) {
        return true;
    }
    // A command line is at most 32,767 units, so the int that the API takes holds its length.
    BOOL used_default = FALSE;
    const int size =
        WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, line.data(),
                            static_cast<int>(line.size()), nullptr, 0, nullptr, &used_default);
    return size != 0 && used_default == FALSE;
}

// The letter of a drive is ASCII, and no lead byte of a double-byte code page is.
std::string_view without_drive(std::string_view path) noexcept {
    const bool has_drive =
        path.size() >= 2 && path[1] == ':' &&
        ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z'));
    return has_drive ? path.substr(2) : path;
}

std::string utf8_path_text(const std::filesystem::path& path) {
    const std::wstring& wide = path.native();
    // A path is at most 32,767 units, so the int that the API takes holds its length.
    if (wide.empty() || !std::in_range<int>(wide.size())) {
        return {};
    }
    const int length = static_cast<int>(wide.size());
    // With no flag, a surrogate with no pair becomes U+FFFD instead of failing the call. The first
    // call measures the UTF-8 text, the second fills it.
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, nullptr, 0, nullptr, nullptr);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, text.data(), size, nullptr, nullptr) ==
        0) {
        return {};
    }
    std::ranges::replace(text, '\\', '/');
    return text;
}

std::expected<bool, std::error_code> is_link(const std::filesystem::path& path) {
    // The cheap question first: nearly every path is no reparse point.
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const std::error_code error = last_windows_error();
        if (names_nothing(error)) {
            return false;
        }
        return std::unexpected(error);
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        return false;
    }
    const std::expected<Handle, std::error_code> link =
        open_to_query(path, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!link) {
        return std::unexpected(link.error());
    }
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (GetFileInformationByHandleEx(link->get(), FileAttributeTagInfo, &tag, sizeof tag) == 0) {
        return std::unexpected(last_windows_error());
    }
    // Only these stand for another path. A cloud placeholder is a reparse point too.
    return tag.ReparseTag == IO_REPARSE_TAG_SYMLINK || tag.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT;
}

std::expected<std::filesystem::file_type, std::error_code>
type_behind_link(const std::filesystem::path& path) {
    const std::expected<Handle, std::error_code> target = open_to_query(path, 0);
    if (!target) {
        if (names_nothing(target.error())) {
            return std::filesystem::file_type::not_found;
        }
        return std::unexpected(target.error());
    }
    FILE_BASIC_INFO basic{};
    if (GetFileInformationByHandleEx(target->get(), FileBasicInfo, &basic, sizeof basic) == 0) {
        return std::unexpected(last_windows_error());
    }
    return (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0
               ? std::filesystem::file_type::directory
               : std::filesystem::file_type::regular;
}

}  // namespace nex
