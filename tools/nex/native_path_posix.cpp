#include "nex/native_path.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace nex {

// A POSIX path is a sequence of bytes, so the argument is the path as it is.
std::expected<std::filesystem::path, std::error_code> native_path(std::string_view path) {
    return std::filesystem::path{path};
}

bool arguments_are_exact() noexcept { return true; }

std::string_view without_drive(std::string_view path) noexcept { return path; }

std::string utf8_path_text(const std::filesystem::path& path) { return path.generic_string(); }

std::expected<bool, std::error_code> is_link(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
    if (status.type() == std::filesystem::file_type::not_found) {
        return false;
    }
    if (error) {
        return std::unexpected(error);
    }
    return status.type() == std::filesystem::file_type::symlink;
}

std::expected<std::filesystem::file_type, std::error_code>
type_behind_link(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(path, error);
    if (error && status.type() != std::filesystem::file_type::not_found) {
        return std::unexpected(error);
    }
    return status.type();
}

}  // namespace nex
