#include "nex/package_load.hpp"

#include "names/identifier.hpp"
#include "names/manifest.hpp"
#include "names/name_codes.hpp"
#include "nex/native_path.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <iosfwd>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The manifest of a package, the source root of a package without one, and the end of the name of a
// source file.
constexpr std::string_view kManifestName{"nex.toml"};
constexpr std::string_view kDefaultSourceRoot{"src"};
constexpr std::string_view kSourceExtension{".nex"};

// The NX0003 diagnostic for a directory that is not a package, at a path alone.
[[nodiscard]] Diagnostic bad_package(std::string_view path, std::string message) {
    return Diagnostic{
        .code = names::kBadPackage,
        .severity = Severity::error,
        .message = std::move(message),
        .primary = PathOnly{.path = std::string(path)},
        .related = {},
        .help = std::nullopt,
    };
}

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

// Whether an entry with this name is read as a source file: the name ends in ".nex" and the entry
// is a regular file, or a link whose target is gone, or what it is cannot be told. Reading either
// of the last two reports why.
[[nodiscard]] bool is_source_entry(const fs::directory_entry& entry, std::string_view relative) {
    if (!relative.ends_with(kSourceExtension)) {
        return false;
    }
    std::error_code error;
    const fs::file_status status = entry.status(error);
    if (status.type() == fs::file_type::not_found) {
        return fs::exists(entry.symlink_status(error));
    }
    return error || status.type() == fs::file_type::regular;
}

// The source files under root, in byte order of their paths from it, or the reason the walk failed.
// The walk does not follow directory symbolic links.
[[nodiscard]] std::expected<std::vector<SourceEntry>, std::error_code>
sources_under(const fs::path& root) {
    std::vector<SourceEntry> sources;
    std::error_code error;
    // The iterator advances with increment, because ++ throws.
    for (fs::recursive_directory_iterator entry{root, error};
         !error && entry != fs::recursive_directory_iterator{}; entry.increment(error)) {
        std::string relative = utf8_path_text(entry->path().lexically_relative(root));
        if (is_source_entry(*entry, relative)) {
            sources.push_back(SourceEntry{.relative = std::move(relative), .file = entry->path()});
        }
    }
    if (error) {
        return std::unexpected(error);
    }
    return in_path_order(std::move(sources));
}

// Reads every source file under root, which a diagnostic shows as root_path, into the package.
void load_sources(LoadedPackage& package, std::string_view root_path, const fs::path& root,
                  std::uintmax_t limit) {
    const std::expected<std::vector<SourceEntry>, std::error_code> sources = sources_under(root);
    if (!sources) {
        // At the source root and not at the entry that failed: which entry the walk meets first
        // depends on the file system, and the output must not.
        package.diagnostics.push_back(cannot_read(root_path, sources.error().message()));
        return;
    }
    if (sources->empty()) {
        package.diagnostics.push_back(bad_package(root_path, "source root has no .nex file"));
        return;
    }
    for (const auto& [relative, file] : *sources) {
        const std::string path = path_inside(root_path, relative);
        std::optional<std::string> module_path = names::module_path_of(relative);
        if (!module_path) {
            package.diagnostics.push_back(names::not_a_module_path(path));
            continue;
        }
        std::expected<FileId, Diagnostic> id = read_source(path, file, limit, package.map);
        if (!id) {
            package.diagnostics.push_back(std::move(id.error()));
            continue;
        }
        package.modules.push_back(LoadedModule{.path = std::move(*module_path), .file = *id});
    }
    package.modules = in_module_order(std::move(package.modules));
}

// Adds the one module of a standalone package, or the reason there is none.
void add_standalone_module(LoadedPackage& package, std::string_view argument,
                           std::expected<FileId, Diagnostic> file) {
    package.standalone = true;
    if (!file) {
        package.diagnostics.push_back(std::move(file.error()));
        return;
    }
    package.modules.push_back(
        LoadedModule{.path = standalone_module_path(argument), .file = *file});
}

}  // namespace

std::vector<SourceEntry> in_path_order(std::vector<SourceEntry> entries) {
    std::ranges::sort(entries, {}, &SourceEntry::relative);
    return entries;
}

std::vector<LoadedModule> in_module_order(std::vector<LoadedModule> modules) {
    std::ranges::sort(modules, {}, &LoadedModule::path);
    return modules;
}

LoadedPackage load_directory(std::string_view argument, const fs::path& directory,
                             std::uintmax_t limit) {
    LoadedPackage package;
    const std::expected<std::string, Diagnostic> source =
        source_root_of(argument, directory, limit, package.map);
    if (!source) {
        package.diagnostics.push_back(source.error());
        return package;
    }
    const fs::path root = directory / utf8_path(*source);
    const std::string root_path = path_inside(argument, *source);
    const std::expected<fs::file_type, std::error_code> type = type_at(root);
    if (!type) {
        package.diagnostics.push_back(cannot_read(root_path, type.error().message()));
    } else if (*type == fs::file_type::not_found) {
        package.diagnostics.push_back(bad_package(root_path, "source root does not exist"));
    } else if (*type != fs::file_type::directory) {
        package.diagnostics.push_back(bad_package(root_path, "source root is not a directory"));
    } else {
        load_sources(package, root_path, root, limit);
    }
    return package;
}

LoadedPackage load_file(std::string_view argument, std::uintmax_t limit) {
    LoadedPackage package;
    const std::expected<fs::path, std::error_code> file = native_path(argument);
    if (!file) {
        add_standalone_module(package, argument,
                              std::unexpected(cannot_read(argument, file.error().message())));
        return package;
    }
    add_standalone_module(package, argument, read_source(argument, *file, limit, package.map));
    return package;
}

LoadedPackage load_stream(std::string_view path, std::istream& input, std::uintmax_t measured_size,
                          std::uintmax_t limit) {
    LoadedPackage package;
    add_standalone_module(package, path, read_text(path, input, measured_size, limit, package.map));
    return package;
}

std::string path_inside(std::string_view folder, std::string_view relative) {
    // With nothing but separators, npos + 1 is 0.
    const std::size_t end = folder.find_last_not_of("/\\") + 1;
    if (end == folder.size()) {
        return std::format("{}/{}", folder, relative);
    }
    const std::string_view name = folder.substr(0, end);
    // A root is its separator: "/" and "C:\" keep their first one and get no other.
    if (name.empty() || name.ends_with(':')) {
        return std::format("{}{}", folder.substr(0, end + 1), relative);
    }
    return std::format("{}/{}", name, relative);
}

std::string standalone_module_path(std::string_view path) {
    const std::string_view file = without_drive(path);
    // With no separator, npos + 1 is 0.
    const std::string_view name = file.substr(file.find_last_of("/\\") + 1);
    const std::size_t dot = name.find_last_of('.');
    // With no dot, dot is npos, so the whole name is kept, as it is when the dot is first.
    return std::string(name.substr(0, dot == 0 ? std::string_view::npos : dot));
}

}  // namespace nex
