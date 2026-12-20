#include "nex/package_load.hpp"

#include "names/identifier.hpp"
#include "nex/native_path.hpp"
#include "nex/package_root.hpp"
#include "nex/source_input.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nex {

namespace {

namespace fs = std::filesystem;

// The end of the name of a source file.
constexpr std::string_view kSourceExtension{".nex"};

// Whether an entry with this name is read as a source file: the name ends in ".nex" and the entry
// is a regular file, or a link whose target is gone, or what it is cannot be told. Reading either
// of the last two reports why.
[[nodiscard]] bool is_source_entry(const fs::directory_entry& entry, std::string_view relative,
                                   bool link) {
    if (!relative.ends_with(kSourceExtension)) {
        return false;
    }
    // A link to a file is a source file, and so is one that leads nowhere or cannot be followed,
    // which reading reports. A link to a directory is skipped.
    if (link) {
        const std::expected<fs::file_type, std::error_code> type = type_behind_link(entry.path());
        return !type || *type == fs::file_type::regular || *type == fs::file_type::not_found;
    }
    std::error_code error;
    const fs::file_status status = entry.status(error);
    if (status.type() == fs::file_type::not_found) {
        return fs::exists(entry.symlink_status(error));
    }
    return error || status.type() == fs::file_type::regular;
}

// The source files under root, in byte order of their paths from it, or the reason the walk failed.
// The walk goes into no link to a directory: no symbolic link and no junction.
[[nodiscard]] std::expected<std::vector<SourceEntry>, std::error_code>
sources_under(const fs::path& root) {
    std::vector<SourceEntry> sources;
    std::error_code error;
    // The iterator advances with increment, because ++ throws.
    for (fs::recursive_directory_iterator entry{root, error};
         !error && entry != fs::recursive_directory_iterator{}; entry.increment(error)) {
        std::string relative = utf8_path_text(entry->path().lexically_relative(root));
        // Only a directory and a file named like a source file matter, so nothing is asked about
        // the rest, and no failure to ask can end the walk.
        std::error_code unknown;
        if (!relative.ends_with(kSourceExtension) && !entry->is_directory(unknown) && !unknown) {
            continue;
        }
        // A regular file is no link, which the library mostly knows from the listing, so only the
        // rest are asked about: a call for every file of a package costs a quarter of a run.
        const bool plain = entry->symlink_status(unknown).type() == fs::file_type::regular;
        const std::expected<bool, std::error_code> link =
            plain ? std::expected<bool, std::error_code>{false} : is_link(entry->path());
        if (!link) {
            return std::unexpected(link.error());
        }
        // The MSVC library goes into no link by itself. libstdc++ on Windows goes into a junction.
        if (*link) {
            entry.disable_recursion_pending();
        }
        if (is_source_entry(*entry, relative, *link)) {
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
    const std::expected<SourceRoot, Diagnostic> root =
        find_source_root(argument, directory, limit, package.map);
    if (!root) {
        package.diagnostics.push_back(root.error());
        return package;
    }
    load_sources(package, root->shown, root->path, limit);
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
