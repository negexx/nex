// The path of a file as the operating system reads it, built from the bytes of a command line
// argument. On Windows an argument is in the active code page, not UTF-8, and std::filesystem's own
// conversion differs between the MSVC and the libstdc++ library (libstdc++ decodes UTF-8 and throws
// for a byte such as 0xE9), so the conversion is written out here. On POSIX the bytes are the path.
#pragma once

#include <expected>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace nex {

// The path that the argument bytes name. On Windows the bytes are converted from the active code
// page (CP_ACP) to UTF-16, and a byte that the page cannot map is the error, with the system's
// reason. An empty argument gives an empty path. On POSIX the result is the bytes and never fails.
[[nodiscard]] std::expected<std::filesystem::path, std::error_code>
native_path(std::string_view path);

}  // namespace nex
