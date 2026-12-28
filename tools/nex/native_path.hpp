// The path of a file as the operating system reads it, built from the bytes of a command line
// argument. On Windows an argument is in the active code page, not UTF-8, and std::filesystem's own
// conversion differs between the MSVC and the libstdc++ library (libstdc++ decodes UTF-8 and throws
// for a byte such as 0xE9), so the conversion is written out here. On POSIX the bytes are the path.
// The other direction gives a file name that was found on disk back as text. The links of a path
// are told here too, because the libraries differ on Windows.
#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace nex {

// The path that the argument bytes name. On Windows the bytes are converted from the active code
// page (CP_ACP) to UTF-16, and a byte that the page cannot map is the error, with the system's
// reason. An empty argument gives an empty path. On POSIX the result is the bytes and never fails.
[[nodiscard]] std::expected<std::filesystem::path, std::error_code>
native_path(std::string_view path);

// Whether the arguments of this process are the ones that were given to it. Windows converts them
// to the active code page and puts a like letter or '?' for a character that the page lacks, so
// that an argument may then name another file. False when it has done so. Always true on POSIX.
[[nodiscard]] bool arguments_are_exact() noexcept;

// The argument without the drive that a Windows path may start with, as in "C:stem.nex", which is
// no part of a file name. The bytes after it are unchanged. On POSIX a colon is a character like
// any other, so the argument is returned as it is.
[[nodiscard]] std::string_view without_drive(std::string_view path) noexcept;

// The path as UTF-8 text with '/' between its parts, without the active code page and without
// failing: std::filesystem's own conversions throw on Windows for a name that they cannot carry.
// On Windows a surrogate with no pair is U+FFFD. On POSIX the bytes of the path are the text.
[[nodiscard]] std::string utf8_path_text(const std::filesystem::path& path);

// Whether the path is itself a link: a symbolic link, or on Windows a junction, whatever it leads
// to. A path that names nothing is not one. On Windows the answer is the system's own, because
// libstdc++ sees neither kind there.
[[nodiscard]] std::expected<bool, std::error_code> is_link(const std::filesystem::path& path);

// What the link at path leads to, every link followed: file_type::not_found when the target is
// gone, else directory or regular (or another type of file on POSIX).
[[nodiscard]] std::expected<std::filesystem::file_type, std::error_code>
type_behind_link(const std::filesystem::path& path);

}  // namespace nex
