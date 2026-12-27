// Where the sources of a package are: its manifest or its src/ directory, and the check that what
// they name is a directory. The files under it are found and read by the loader (package_load.cpp).
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace nex {

// The source root of a package: the directory, and its path as a diagnostic shows it. With them the
// name of the package that nex.toml says, or an empty one without nex.toml.
struct SourceRoot {
    std::filesystem::path path;
    std::string shown;
    std::string name;
    std::optional<std::filesystem::path> manifest;  // the file, where there is one
};

// The source root of the package in directory, which the argument names: what nex.toml says, which
// is read into the map, or src for a directory with no nex.toml that has one. A directory that is
// no package, a source root that is no directory and a manifest that cannot be read or used give
// their diagnostic.
[[nodiscard]] std::expected<SourceRoot, Diagnostic>
find_source_root(std::string_view argument, const std::filesystem::path& directory,
                 std::uintmax_t limit, SourceMap& map);

// The NX0003 diagnostic for a directory that is not a package, at a path alone.
[[nodiscard]] Diagnostic bad_package(std::string_view path, std::string message);

}  // namespace nex
