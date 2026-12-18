// Stage 1 of nex check: finding the files of a package and reading them into a source map. A
// directory is a package (nex.toml, or src/ alone), and one file is a standalone package of one
// module. Nothing is parsed here, and nothing throws for what a directory holds.
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace nex {

// One source file of a package: its module path and its text in the map.
struct LoadedModule {
    std::string path;
    FileId file;
};

// A source file under the source root: its path from there, with "/", as UTF-8, and the file.
struct SourceEntry {
    std::string relative;
    std::filesystem::path file;
};

// A package as it was read. diagnostics holds what stage 1 reported, in order: the manifest's, or
// else one for each source file that was not read, in byte order of its path inside the package.
// When it is not empty, modules may be incomplete and nothing is to be parsed.
struct LoadedPackage {
    SourceMap map;
    std::vector<LoadedModule> modules;  // sorted by module path
    bool standalone{};
    std::vector<Diagnostic> diagnostics;
};

// The entries in byte order of their relative paths, whatever order the file system listed them in.
// This is the order in which the files are read, and so the order of the diagnostics of the files
// that are no module.
[[nodiscard]] std::vector<SourceEntry> in_path_order(std::vector<SourceEntry> entries);

// The modules in byte order of their module paths, whatever order they were read in.
[[nodiscard]] std::vector<LoadedModule> in_module_order(std::vector<LoadedModule> modules);

// Reads the package in directory, which the argument names. The path of a diagnostic is the
// path_inside the argument of the path inside the package with "/". A directory with neither
// nex.toml nor src/ is NX0003 at the argument, and so is a nex.toml that is no file, at its path.
// Directory symbolic links under the source root are not followed.
[[nodiscard]] LoadedPackage load_directory(std::string_view argument,
                                           const std::filesystem::path& directory,
                                           std::uintmax_t limit);

// Reads the one file that the argument names (NX0001, NX0002). Its module path is
// standalone_module_path of the argument.
[[nodiscard]] LoadedPackage load_file(std::string_view argument, std::uintmax_t limit);

// What load_file does after it opens the file, for a stream that holds the text of the file at
// path, whose size was measured as measured_size.
[[nodiscard]] LoadedPackage load_stream(std::string_view path, std::istream& input,
                                        std::uintmax_t measured_size, std::uintmax_t limit);

// The module path of a file on its own: the text after the last '/' or '\', without its last
// ".ext" unless the dot is first. "dir/t.nex" gives "t".
[[nodiscard]] std::string standalone_module_path(std::string_view path);

// The path of relative inside folder, as a diagnostic shows it: folder without the '/' and '\' at
// its end, "/" and relative. A root ("/", "C:\") keeps its one separator.
[[nodiscard]] std::string path_inside(std::string_view folder, std::string_view relative);

// The NX0001 diagnostic for a file that cannot be read, with the reason: the system's, or a fixed
// text of nex.
[[nodiscard]] Diagnostic cannot_read(std::string_view path, std::string_view reason);

}  // namespace nex
