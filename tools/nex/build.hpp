// The nex build command: it checks a package as nex check does, lowers it and has the native
// backend (backend.hpp) make a program or a library of it. Like run_check, it returns the bytes and
// the exit status and writes nothing itself to the streams.
#pragma once

#include "nex/check.hpp"
#include "nex/source_input.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace nex {

// Runs nex build on the arguments after the program name, so args[0] is "build". The path is a file
// or a package directory, and limit is the largest source file that is read, as for run_check.
//
// A package with a main becomes an .exe, and any other a .lib. -o <path> says where. Without it
// that is the current directory, under the name in nex.toml, else that of the directory, or of the
// file without its extension. An earlier file there is replaced, but only when all went well.
// Without --release the code has line tables, and a program gets a PDB beside it, under its name
// with .pdb. The two are replaced together or not at all. So are a library with exports and its C
// header, which goes beside it under its name with .h and replaces only a header of nex build.
// --release has the code optimized, with the same checks. One thing differs: optimizing turns some
// tail calls into loops, so a recursion that overflows the stack without it may end, or run on.
// --emit=ir|asm|llvm-ir prints a form in place of the file: the Nex IR, which is the text that nex
// check --emit=ir prints, or the assembly or the LLVM IR of the code, optimized with --release.
// Then nothing is linked and no file is written, so -o cannot be given with it. Every run gives the
// same bytes, and a package with an error prints no form.
//
// Returns 0 with nothing to write, or with the form in out, or with a warning in err where a file
// of an earlier build is left over, such as the header of a library that has no exports now; 1
// where a diagnostic is an error, or where the output cannot be made, such as without a linker or
// where the file at the path of the PDB is no PDB, or that at the path of the header is none of nex
// build; 2 for a usage error, an output, a PDB or a header that is a file of the package, an output
// that itself has the extension of the PDB or the header that it gets, a header named stdint.h or
// stddef.h, --emit with -o, and a nex without the native backend, which then reads nothing; and
// kInternalStatus for a fault of nex.
[[nodiscard]] CheckRun run_build(std::span<const std::string_view> args,
                                 std::uintmax_t limit = kSourceSizeLimit);

}  // namespace nex
