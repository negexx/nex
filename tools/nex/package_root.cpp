#include "nex/package_root.hpp"

#include "names/manifest.hpp"
#include "names/name_codes.hpp"
#include "nex/native_path.hpp"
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

// Whether the path is a link whose target is gone. A link that cannot be told is not one here: the
// walk over the source path reports it.
[[nodiscard]] bool is_dangling_link(const fs::path& path) {
    return is_link(path).value_or(false) && type_at(path) == fs::file_type::not_found;
}

// The diagnostic for the first component of the source path, from the package directory, that is a
// link to a directory or to nothing: the source root is not reached through one. The argument
// itself may be a link.
[[nodiscard]] std::optional<Diagnostic>
linked_component(std::string_view argument, const fs::path& directory, std::string_view source) {
    fs::path path = directory;
    for (const auto part : std::views::split(source, '/')) {
        path /= utf8_path(std::string_view{part});
        const std::string shown =
            path_inside(argument, std::string_view{source.begin(), part.end()});
        const std::expected<bool, std::error_code> link = is_link(path);
        if (!link) {
            return cannot_read(shown, link.error().message());
        }
        if (!*link) {
            continue;
        }
        const std::expected<fs::file_type, std::error_code> type = type_behind_link(path);
        if (!type) {
            return cannot_read(shown, type.error().message());
        }
        if (*type == fs::file_type::not_found) {
            return bad_package(shown, "source root does not exist");
        }
        if (*type == fs::file_type::directory) {
            return bad_package(shown, "source path goes through a linked directory");
        }
    }
    return std::nullopt;
}

// What a manifest says, and its file, or none where the defaults stand in for it.
struct ReadManifest {
    names::Manifest says;
    std::optional<fs::path> file;
};

// The name of the package and its source root, relative to its directory: what nex.toml says, which
// is read into the map, or no name and src for a directory with no nex.toml that has one.
[[nodiscard]] std::expected<ReadManifest, Diagnostic> manifest_of(std::string_view argument,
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
        return names::read_manifest(map, *file).transform([&](names::Manifest manifest) {
            return ReadManifest{.says = std::move(manifest), .file = manifest_file};
        });
    }
    const std::expected<fs::file_type, std::error_code> source_type =
        type_at(directory / kDefaultSourceRoot);
    if (!source_type) {
        return std::unexpected(
            cannot_read(path_inside(argument, kDefaultSourceRoot), source_type.error().message()));
    }
    // A src/ that is a link to nothing is a source path, which linked_component reports.
    if (*source_type != fs::file_type::directory &&
        !is_dangling_link(directory / kDefaultSourceRoot)) {
        return std::unexpected(bad_package(
            argument,
            std::format("{} is not a package: it has neither nex.toml nor src/", argument)));
    }
    return ReadManifest{.says = {.name = {}, .source = std::string(kDefaultSourceRoot)},
                        .file = {}};
}

}  // namespace

std::expected<SourceRoot, Diagnostic> find_source_root(std::string_view argument,
                                                       const fs::path& directory,
                                                       std::uintmax_t limit, SourceMap& map) {
    std::expected<ReadManifest, Diagnostic> manifest = manifest_of(argument, directory, limit, map);
    if (!manifest) {
        return std::unexpected(std::move(manifest.error()));
    }
    const std::string& source = manifest->says.source;
    if (std::optional<Diagnostic> linked = linked_component(argument, directory, source)) {
        return std::unexpected(std::move(*linked));
    }
    SourceRoot root{.path = directory / utf8_path(source),
                    .shown = path_inside(argument, source),
                    .name = std::move(manifest->says.name),
                    .manifest = std::move(manifest->file)};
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
