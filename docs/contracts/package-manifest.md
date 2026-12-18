# Package manifest and module paths

Status: stable interface, added with slice 4. It fixes what `nex check` accepts as a package: the manifest `nex.toml` and the names of the source files. The decisions are in [ADR 0011](../decisions/0011-names-and-modules.md), which is proposed. Codes come from the [registry](diagnostic-codes.md). Messages may change between releases. Codes may not.

## What the path of `nex check` names

| `<path>` | Meaning |
|---|---|
| A file | A standalone package of one module, named by the file stem. Only `std.fs` can be imported. Any file name is accepted |
| A directory with `nex.toml` | That package |
| A directory without `nex.toml` but with a directory `src/` | An unnamed package with source root `src` |
| Any other directory | NX0003 |

`nex.toml` must be a regular file or a link to one. Anything else with that name, such as a directory or a link whose target does not exist, is NX0003.

## `nex.toml`

```toml
[package]
name = "records"
source = "src"      # optional, this is the default
```

The reader accepts a strict subset of TOML, meant to mean the same in TOML. The file is UTF-8 without a byte order mark. A line ends with LF or CR LF. No control character other than tab may appear, in comments too: that is U+0000 to U+001F except tab and the line ending, and U+007F.

Each line is one of these:

```text
line    = ws [ comment ]
        | ws "[package]" ws [ comment ]
        | ws key ws "=" ws string ws [ comment ]
ws      = { space | tab }
key     = "name" | "source"
string  = '"' { any character except '"', "\" and tab } '"'
comment = "#" { any character }
```

- `[package]` appears once, before any key.
- `name` is required, once. It is an ASCII identifier that is not a keyword or a reserved word, and not `_`. This version checks it and does not use it.
- `source` is optional, once. It is the source root, relative to the package directory, with `/`. It is not empty, has no empty, `.` or `..` segment (so it neither starts nor ends with `/`), and holds no `\` or `:`. The default is `src`.

## NX0003: a bad manifest or package

One NX0003 ends the check: nothing else is read or parsed. A wrong line is reported before a missing name, and only the first wrong line is reported. In the table, `<path>` is the argument of `nex check` as given.

| Case | Primary location |
|---|---|
| A line that is not valid UTF-8, or holds a control character, or a CR that no LF follows | That line of `<path>/nex.toml`, without its ending |
| A line that is not blank, a comment, `[package]` or `key = "value"`: another table, text after `[package]`, a key with no `=`, a byte order mark on line 1 | That line |
| A key other than `name` and `source` | That line |
| A key before `[package]` | That line |
| `[package]`, `name` or `source` given twice | The second line |
| A value that is not a string in double quotes, or holds `\` or a tab, or text after the value that is not a comment | That line |
| A `name` that is not an identifier | That line |
| A `source` that breaks the rule above | That line |
| No `name`, for example an empty file or no `[package]` | `<path>/nex.toml`, no range |
| `nex.toml` exists and is not a regular file, for example a directory or a link whose target does not exist | `<path>/nex.toml`, no range |
| A directory with neither `nex.toml` nor `src/` | `<path>`, no range |
| A source root that does not exist or is not a directory | `<path>/<source>`, no range |
| A source root with no `.nex` file under it | `<path>/<source>`, no range |

A manifest, a source root or a source file that exists and cannot be read is NX0001. A manifest or source file of 4 GiB or more is NX0002. See the [diagnostics contract](diagnostics-json.md#source-input-errors).

## Module paths

Every file under the source root whose name ends in `.nex` (lower case) is a source file of the package. Other files are ignored, and so is a directory whose name ends in `.nex` (the files inside it are still found). A link whose name ends in `.nex` and whose target does not exist is not ignored: it is NX0001 at its path. The `<path>` argument may itself be a link to a directory, which is followed.

**Links to directories.** The walk under the source root is the standard library's `recursive_directory_iterator` with its default options, so the result depends on the library the driver was built with. This is what the code does today, and it is not a promise of the contract. Two parts of it are open questions for the owner (E2).

The rows with a junction were observed by running the driver on Windows junctions (made with `mklink /J`, which needs no privilege). The row with a symbolic link was not observed: creating one needs a privilege that the development machine lacks.

| Where the link is | MSVC library (`msvc-*`, `clang-cl-*`) | libstdc++ (`gcc-*`) |
|---|---|---|
| A live junction under the source root | Not entered: no diagnostic, no module | Entered like a directory (libstdc++ sees a junction as a directory): its `.nex` files are modules, with the path of the junction in their path |
| A live directory symbolic link under the source root | Not entered, as `PackageCommand.DirectorySymlinkIsNotFollowed` expects; that test skips where the process may not create links, so it has not run here | Unverified. The test expects "not entered" with every library and has not run |
| A dangling junction under the source root | Skipped, unless its name ends in `.nex`: then NX0001 at its path | The walk fails: one NX0001 at the source root, and no module is read |
| The source root itself, or a folder of the manifest's `source` (`a` and `a/b` for `a/b`), a live junction | Followed: its files are read as the package's, wherever they are, under the path `<path>/<source>/<file>` | The same |
| The source root, a dangling junction | NX0003 (the source root does not exist, or the directory is not a package) | NX0001 at the source root |

A directory symbolic link as the source root was not tried either. Pinned by tests: a dangling `*.nex` link and a dangling `nex.toml` link (`nex_dangling_manifest` and `nex_dangling_source`, junctions, MSVC library builds only, and the two dangling link tests of `PackageCommand`, which skip where the process may not create symbolic links). Nothing pins the other junction rows or the source-root rows.

Open decision E2. "Directory symbolic links are not followed" holds only for a link under the source root, and only with the MSVC library (and, for a symbolic link, only as the unrun test expects). The preferred direction, which is not implemented, is to refuse a link used as the source root or as a folder of the `source` path with NX0003 at that path. Making the walk give the same result with every library is the researcher's recommendation, not a direction the owner has stated. Until the owner rules, the table above is the behaviour.

The module path is the file's path from the source root without `.nex`, with `.` for `/`: `network/http.nex` is module `network.http`. Every segment must be an ASCII identifier that is not a keyword or a reserved word, and not `_`. A file whose path breaks this is NX0306, located at `<path>/<source>/<file>` with no range. Every such file is reported, together with the files that cannot be read, in byte order of their paths, and then the check stops before parsing.

A diagnostic in a package file has the path `<path>/<source>/<file>`, with `/`. In every path of this contract that begins with `<path>/`, the `/` and `\` at the end of the argument are not repeated: `pkg/` gives `pkg/nex.toml`. A root such as `/` or `C:\` keeps its one separator.
