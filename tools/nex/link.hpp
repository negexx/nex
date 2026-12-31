// The last step of nex build: an object file becomes a program or a library, by lld-link in a child
// process. Part of the native backend only (NEX_ENABLE_LLVM=ON).
#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace nex {

struct LinkJob {
    std::filesystem::path object;
    std::filesystem::path runtime;  // nex_rt.lib, which a library does not hold
    std::filesystem::path output;
    bool executable{};  // else a library
    bool lines{};       // a program gets a PDB beside it, under its name with .pdb
    // The text of the C header of a library, which goes beside it under its name with .h. None for
    // a program and for a library without exports.
    std::optional<std::string> header = std::nullopt;
};

// The path of lld-link.exe: what NEX_LINKER names, else the one beside the running program, else
// the first in a folder of PATH. A NEX_LINKER that names no file is an error.
[[nodiscard]] std::expected<std::filesystem::path, std::string> find_linker();

// Writes the output, or leaves what was there as it was. The same object gives the same bytes. The
// name of the object without its folder is part of a library.
//
// With lines, a program comes with its PDB, and the two are replaced together or not at all. A file
// at the path of the PDB that is no PDB is an error. Neither file holds the folder of the object or
// of the output.
//
// A library with a header is replaced together with it in the same way. A file at the path of the
// header that does not start with ir::kCHeaderMarker is an error. Where a library has no header,
// one of an earlier build beside it stays and is warned of.
//
// A success that leaves something to warn of says so in warning, where one is given.
//
// The folder of the object must be private to nex: it is the current directory of lld-link, which
// looks there for libcmt.lib and kernel32.lib before the folders of LIB.
//
// A program gets the static release C runtime and kernel32. They are looked for in the folders of
// LIB, and where LIB is not set, lld-link finds the installed Visual Studio and Windows SDK itself.
// The variables that give lld-link more options (LINK, _LINK_, LLD_REPRODUCE) have no effect.
[[nodiscard]] std::expected<void, std::string> link(const LinkJob& job,
                                                    std::string* warning = nullptr);

// The files with which an output and its companion are put in their places, all in one folder: a
// program and its PDB, or a library and its header.
struct Replacement {
    std::filesystem::path staged_output;
    std::filesystem::path output;
    std::filesystem::path staged_companion;
    std::filesystem::path companion;
    std::filesystem::path aside;  // a free name, where an earlier companion waits
    std::string_view kind;        // what the messages call the companion: PDB or header
};

// What a replacement does to files. A test has one of them fail.
struct FileActions {
    std::function<std::error_code(const std::filesystem::path& from,
                                  const std::filesystem::path& to)>
        rename;
    std::function<std::error_code(const std::filesystem::path& file)> remove;
};

// Those of the system.
[[nodiscard]] FileActions file_actions();

// Puts the new output and its companion in their places, or leaves those that were there. The error
// names the file that could not be written, and also what could not be put back: the earlier
// companion that stays under the aside name, or a new one that stays. A success gives what there is
// to warn of, which is nothing or that the earlier companion is still there.
[[nodiscard]] std::expected<std::string, std::string> replace_together(const Replacement& files,
                                                                       const FileActions& actions);

}  // namespace nex
