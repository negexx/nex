# 0029. The native runtime and the program contract

- Status: accepted
- Date: 2026-12-27
- Amended by [ADR 0050](0050-vec-and-allocator-lowering.md): `nex_rt` also has the heap provider and the growth and release of a `Vec`.

## Context

Slice 10 makes `nex build` produce Windows x86-64 programs and libraries. Generated code needs somewhere to report a trap, the error of `main` and file operations, and a user needs to know what a built program does. [ADR 0028](0028-native-code.md) covers the generated code.

## Decision

### `nex_rt`

- A small static library with a C interface, `runtime/nex_rt.hpp`: trap, report the error of `main`, and open, close and drop a `File`. It calls Windows directly, uses no C++ library and names no C runtime, so a C host may link it with either one. It sits beside `nex.exe`.
- A trap writes `nex: trap: <kind> at <path>:<line>:<column>-<line>:<column>` to standard error and ends the process with status `0xC0000409`. No cleanup runs. The path of a file in a package is UTF-8; that of a file built on its own is in the Windows code page, as the argument gave it.
- `File.open` opens for reading. The path is converted strictly from UTF-8; an empty path, invalid UTF-8, an embedded NUL or a path that Windows refuses is `.err`. nex adds no long-path prefix, so a path past the Windows limit of about 260 characters is one that Windows may refuse.

### Hosted `main`

- A C `main` calls the Nex `main`. Every other Nex function of a program is internal. The status is 0, or what `main() -> i32` returns.
- An error from `throws(E)` is named, then cleaned up, then written as `nex: error: <name>`, and the status is 1, also where the write fails. The name is `Enum.case` with the enum as declared, `IoError.failed` for `IoError`, and otherwise the type, with structs and enums named as declared; a built-in type with arguments, such as `Option<main.P>`, keeps its modules.

### `nex build`

- A package with `main` becomes an `.exe`, any other a `.lib`. A library does not hold `nex_rt.lib`; its host links both. The `nex$` symbols are internal and may change. A library with `@export(C)` functions is written with its C header too ([ADR 0035](0035-c-exports.md)).
- Without `-o` the output is in the current directory, named after `nex.toml`, else the directory, else the file. An output that is a file of the package is refused. So is any argument with a character that the Windows code page lacks (status 2), because Windows would put a like letter there and the argument would name another file. An earlier output is replaced only when everything succeeded.
- Without `--release` the objects have CodeView line tables, with no variables and no types, and a program gets a PDB beside it, under its name with `.pdb`. A library gets none; its line tables are in its object. Code that several exits of a function share is on the line of the closing brace. The PDB and the program are replaced together or not at all. Where the earlier PDB cannot be put back, the error names the `.old` file that holds it, and a success that leaves that file behind warns of it.
- A build with a PDB is also refused where the PDB would be a file of the package or the program is itself named `.pdb` (status 2), and where what is at the path of the PDB is no PDB (status 1).
- Status 0 on success; 1 for a diagnostic or an output that cannot be made (no linker, runtime, SDK or folder); 2 for a usage error, a refused output or a `nex` built without LLVM; the internal status for a fault of nex.
- The object is written to a new temporary folder that only nex uses, under a fixed name, and linked by `lld-link` ([ADR 0027](0027-native-toolchain.md)). `lld-link` is the file that `NEX_LINKER` names, else the one beside `nex.exe`, else the first in an absolute folder of `PATH`; no shell is used. The variables `LINK`, `_LINK_` and `LLD_REPRODUCE` are removed from its environment. A program links the static C runtime and `kernel32`, from the folders of `LIB`, which must be absolute because the linker runs in the private folder, or, where it is not set, from the installed Visual Studio and Windows SDK.
- Two builds of the same package with the same tools give the same bytes, also the PDB. The same tools means the same paths: a PDB holds the folders of `nex_rt.lib`, of `lld-link` and of the C runtime and SDK libraries, which may hold the name of a user, so think before passing one on. It names the Nex sources by their paths in the package, which the linker puts under `C:\nex`, so a debugger needs to be told where they are.

## Consequences

A program needs no Nex runtime at run time beyond what is linked into it. `nex build --release` runs LLVM's O2 pipeline ([ADR 0028](0028-native-code.md)); without it there is no optimization. Debug information is line tables only. A program reserves 8 MiB of stack in place of the 1 MiB that Windows gives by default, in both profiles, as large local values are kept there, above all without `--release`. A library has the stack of its host. A frame larger than what is left of the stack is a crash and not a trap, and `nex build` does not measure it: the limit on the local values of a function is far larger. If `nex` is killed while it replaces a program and its PDB, the two can be left mismatched, or with no PDB, and the earlier PDB stays in a `.old` file. If `nex` is killed while it links, temporary files can stay in the output folder and in the temporary folder.
