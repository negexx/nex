// Stage 1 of nex check: finding the files of a package and reading them into a source map. A
// directory is a package (nex.toml, or src/ alone), and one file is a standalone package of one
// module. Nothing is parsed here, and nothing throws for what a directory holds.
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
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
    std::string name;  // what nex.toml says, and empty for a package without one
    std::vector<std::filesystem::path> files;  // each file that was read, the manifest too
    std::vector<Diagnostic> diagnostics;
};

// The entries in byte order of their relative paths, whatever order the file system listed them in.
// This is the order in which the files are read, and so the order of the diagnostics of the files
// that are no module.
[[nodiscard]] std::vector<SourceEntry> in_path_order(std::vector<SourceEntry> entries);

// The modules in byte order of their module paths, whatever order they were read in.
[[nodiscard]] std::vector<LoadedModule> in_module_order(std::vector<LoadedModule> modules);

// How many source files a package has before they are read ahead by other threads, and by how many
// threads. Below kParallelFromFiles the files are read one by one by the caller: with fewer files
// the threads gain nothing, and they cost memory. Both numbers are measured (ADR 0016): 16 is the
// least size at which four readers were at least 5% faster than the caller on both compilers.
inline constexpr std::size_t kParallelFromFiles{16};
inline constexpr std::size_t kReaderThreads{4};
// The files that may be read or waiting for the loader to take them, and the bytes of those files.
// The file that the loader waits for is read whatever the bytes, so a file larger than the bytes
// is still read, alone.
inline constexpr std::size_t kFilesInFlight{64};
inline constexpr std::uintmax_t kBytesInFlight{16UZ * 1024UZ * 1024UZ};

// How the files of a package directory are read. The defaults are what nex check uses; a test sets
// the fields to reach each path.
struct LoadPolicy {
    std::size_t parallel_from{kParallelFromFiles};  // fewer source files are read by the caller
    std::size_t readers{kReaderThreads};            // threads that read, besides the caller
    std::size_t files_in_flight{kFilesInFlight};
    std::uintmax_t bytes_in_flight{kBytesInFlight};
    // For tests: called with the index of a source file, in path order, and the bytes reserved by
    // the files in flight with this one, on the thread that reads the file and before it does.
    // A hook that throws is an exception from the read.
    std::function<void(std::size_t index, std::uintmax_t reserved)> before_read;
};

// Reads the package in directory, which the argument names. The path of a diagnostic is the
// path_inside the argument of the path inside the package with "/". A directory with neither
// nex.toml nor src/ is NX0003 at the argument, and so is a nex.toml that is no file, at its path.
// Directory symbolic links under the source root are not followed.
[[nodiscard]] LoadedPackage load_directory(std::string_view argument,
                                           const std::filesystem::path& directory,
                                           std::uintmax_t limit, const LoadPolicy& policy = {});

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

}  // namespace nex
