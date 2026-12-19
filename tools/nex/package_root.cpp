#include "nex/package_root.hpp"

#include "names/manifest.hpp"
#include "names/name_codes.hpp"
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The manifest of a package, and the source root of a package without one.
constexpr std::string_view kManifestName{"nex.toml"};
constexpr std::string_view kDefaultSourceRoot{"src"};

// The path that UTF-8 text names, on every platform without the active code page. The text must be
// well-formed UTF-8, as a manifest's is.
[[nodiscard]] fs::path utf8_path(std::string_view text) {
    return fs::path{text |
                    std::views::transform([](char byte) { return static_cast<char8_t>(byte); }) |
                    std::ranges::to<std::u8string>()};
}

// What the path names, links followed, or the reason that cannot be told. A path that names nothing
// is file_type::not_found.
[[nodiscard]] std::expected<fs::file_type, std::error_code> type_at(const fs::path& path) {
    std::error_code error;
    const fs::file_status status = fs::status(path, error);
    if (error && status.type() != fs::file_type::not_found) {
        return std::unexpected(error);
    }
    return status.type();
}

// Whether the path names an entry of its directory, a link whose target is gone included.
[[nodiscard]] bool has_entry(const fs::path& path) {
    std::error_code error;
    return fs::exists(fs::symlink_status(path, error));
}

// The source root of the package, relative to its directory: what nex.toml says, which is read into
// the map, or src for a directory with no nex.toml that has one.
[[nodiscard]] std::expected<std::string, Diagnostic> source_root_of(std::string_view argument,
                                                                    const fs::path& directory,
                                                                    std::uintmax_t limit,
                                                                    SourceMap& map) {
    const fs::path manifest_file = directory / kManifestName;
    const std::string manifest_path = path_inside(argument, kManifestName);
    std::error_code error;
    const fs::file_status status = fs::status(manifest_file, error);
    if (error && status.type() != fs::file_type::not_found) {
        return std::unexpected(cannot_read(manifest_path, error.message()));
    }
    // status does not find a link whose target is gone, but that is a nex.toml all the same.
    if (status.type() != fs::file_type::not_found || has_entry(manifest_file)) {
        if (status.type() != fs::file_type::regular) {
            return std::unexpected(
                bad_package(manifest_path, std::format("{} is not a file", manifest_path)));
        }
        std::expected<FileId, Diagnostic> file =
            read_source(manifest_path, manifest_file, limit, map);
        if (!file) {
            return std::unexpected(std::move(file.error()));
        }
        return names::read_manifest(map, *file).transform([](names::Manifest manifest) {
            return std::move(manifest.source);
        });
    }
    const std::expected<fs::file_type, std::error_code> source_type =
        type_at(directory / kDefaultSourceRoot);
    if (!source_type) {
        return std::unexpected(
            cannot_read(path_inside(argument, kDefaultSourceRoot), source_type.error().message()));
    }
    if (*source_type != fs::file_type::directory) {
        return std::unexpected(bad_package(
            argument,
            std::format("{} is not a package: it has neither nex.toml nor src/", argument)));
    }
    return std::string(kDefaultSourceRoot);
}

}  // namespace

std::expected<SourceRoot, Diagnostic> find_source_root(std::string_view argument,
                                                       const fs::path& directory,
                                                       std::uintmax_t limit, SourceMap& map) {
    const std::expected<std::string, Diagnostic> source =
        source_root_of(argument, directory, limit, map);
    if (!source) {
        return std::unexpected(source.error());
    }
    SourceRoot root{.path = directory / utf8_path(*source),
                    .shown = path_inside(argument, *source)};
    const std::expected<fs::file_type, std::error_code> type = type_at(root.path);
    if (!type) {
        return std::unexpected(cannot_read(root.shown, type.error().message()));
    }
    if (*type == fs::file_type::not_found) {
        return std::unexpected(bad_package(root.shown, "source root does not exist"));
    }
    if (*type != fs::file_type::directory) {
        return std::unexpected(bad_package(root.shown, "source root is not a directory"));
    }
    return root;
}

Diagnostic bad_package(std::string_view path, std::string message) {
    return Diagnostic{
        .code = names::kBadPackage,
        .severity = Severity::error,
        .message = std::move(message),
        .primary = PathOnly{.path = std::string(path)},
        .related = {},
        .help = std::nullopt,
    };
}

}  // namespace nex
