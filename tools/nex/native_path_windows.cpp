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
#include <stringapiset.h>
#include <winnls.h>

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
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

}  // namespace nex
