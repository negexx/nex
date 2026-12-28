// The last step of nex build: an object file becomes a program or a library, by lld-link in a child
// process. Part of the native backend only (NEX_ENABLE_LLVM=ON).
#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>

namespace nex {

struct LinkJob {
    std::filesystem::path object;
    std::filesystem::path runtime;  // nex_rt.lib, which a library does not hold
    std::filesystem::path output;
    bool executable{};  // else a library
    bool lines{};       // a program gets a PDB beside it, under its name with .pdb
};

// The path of lld-link.exe: what NEX_LINKER names, else the one beside the running program, else
// the first in a folder of PATH. A NEX_LINKER that names no file is an error.
[[nodiscard]] std::expected<std::filesystem::path, std::string> find_linker();

// Writes the output, or leaves what was there as it was. The same object gives the same bytes. The
// name of the object without its folder is part of a library.
//
// With lines, a program comes with its PDB, and the two are replaced together or not at all. A file
// at the path of the PDB that is no PDB is an error. Neither file holds the folder of the object or
// of the output. A success that leaves something to warn of says so in warning, where one is given.
//
// The folder of the object must be private to nex: it is the current directory of lld-link, which
// looks there for libcmt.lib and kernel32.lib before the folders of LIB.
//
// A program gets the static release C runtime and kernel32. They are looked for in the folders of
// LIB, and where LIB is not set, lld-link finds the installed Visual Studio and Windows SDK itself.
// The variables that give lld-link more options (LINK, _LINK_, LLD_REPRODUCE) have no effect.
[[nodiscard]] std::expected<void, std::string> link(const LinkJob& job,
                                                    std::string* warning = nullptr);

// The files with which a program and its PDB are put in their places, all in one folder.
struct Replacement {
    std::filesystem::path staged_program;
    std::filesystem::path program;
    std::filesystem::path staged_pdb;
    std::filesystem::path pdb;
    std::filesystem::path aside;  // a free name, where an earlier PDB waits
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

// Puts the new program and its PDB in their places, or leaves those that were there. The error
// names the file that could not be written, and also what could not be put back: the earlier PDB
// that stays under the aside name, or a new one that stays. A success gives what there is to warn
// of, which is nothing or that the earlier PDB is still there.
[[nodiscard]] std::expected<std::string, std::string> replace_with_pdb(const Replacement& files,
                                                                       const FileActions& actions);

}  // namespace nex
