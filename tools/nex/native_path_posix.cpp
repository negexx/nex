#include "nex/native_path.hpp"

#include <expected>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace nex {

// A POSIX path is a sequence of bytes, so the argument is the path as it is.
std::expected<std::filesystem::path, std::error_code> native_path(std::string_view path) {
    return std::filesystem::path{path};
}

}  // namespace nex
