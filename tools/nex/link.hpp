// The last step of nex build: an object file becomes a program or a library, by lld-link in a child
// process. Part of the native backend only (NEX_ENABLE_LLVM=ON).
#pragma once

#include <expected>
#include <filesystem>
#include <string>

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
// of the output.
//
// The folder of the object must be private to nex: it is the current directory of lld-link, which
// looks there for libcmt.lib and kernel32.lib before the folders of LIB.
//
// A program gets the static release C runtime and kernel32. They are looked for in the folders of
// LIB, and where LIB is not set, lld-link finds the installed Visual Studio and Windows SDK itself.
// The variables that give lld-link more options (LINK, _LINK_, LLD_REPRODUCE) have no effect.
[[nodiscard]] std::expected<void, std::string> link(const LinkJob& job);

}  // namespace nex
