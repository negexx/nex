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
- `name` is required, once. It is an ASCII identifier that is not a keyword or a reserved word, and not `_`. `nex build` names its output after it. `nex check` checks it and does not use it otherwise.
- `source` is optional, once. It is the source root, relative to the package directory, with `/`. It is not empty, has no empty, `.` or `..` segment (so it neither starts nor ends with `/`), and holds no `\` or `:`. The default is `src`.

**Decided, not implemented (ADR 0021).** The `source` key is removed, so sources live in `src/`. The rules of this contract that name `source` or `<source>` then mean `src`. Today `nex check` still accepts the key as above.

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
| A folder of the source path that is a link to a directory or to nothing ([links](#module-paths)) | That folder, no range |
| A source root with no `.nex` file under it | `<path>/<source>`, no range |

A manifest, a source root or a source file that exists and cannot be read is NX0001. A manifest or source file of 4 GiB or more is NX0002. See the [diagnostics contract](diagnostics-json.md#source-input-errors).

## Module paths

Every file under the source root whose name ends in `.nex` (lower case) is a source file of the package. Other files are ignored, and so is a directory whose name ends in `.nex` (the files inside it are still found). A link whose name ends in `.nex` and whose target does not exist is not ignored: it is NX0001 at its path. The `<path>` argument may itself be a link to a directory, which is followed.

**Links.** A link here is a symbolic link or, on Windows, a junction (a volume mounted on a folder is a junction too). Other reparse points, such as cloud placeholders, are not links. The rules are the same with every standard library.

| Where the link is | What `nex check` does |
|---|---|
| The `<path>` argument, to a directory | Follows it |
| A folder of the source path (`src`, or any part of `source`), to a directory | NX0003 at that folder: `source path goes through a linked directory`. Nothing is read through it |
| A folder of the source path, to nothing | NX0003 at that folder: `source root does not exist` |
| Under the source root, to a directory | Skipped: it is not entered and its name is no module, even when it ends in `.nex` |
| Under the source root, a name ending in `.nex`, to a file | A source file, named by the link |
| Under the source root, a name ending in `.nex`, to nothing or in a cycle | NX0001 at the link |
| Under the source root, any other link to a file or to nothing | Ignored |
| `nex.toml`, to a file | Read |
| `nex.toml`, to nothing | NX0003 at `<path>/nex.toml` |
| A folder of the source path that cannot be followed, such as a cycle | NX0001 at that folder |

A folder under the source root that cannot be listed is NX0001 at the source root. A link that cannot be queried is NX0001 too: at the folder in the source path, at the source root under it. A link to a file as a part of the source path is left to the checks of the source root (not a directory).

**Decided, not implemented (ADR 0021).** A skipped linked directory is warned about. Today it is skipped silently, and no code is assigned to the warning. Files in `tests/` and `benches/` will import the package as an outside user does; this contract does not cover those folders yet.

**This is not confinement.** The rules look at the tree as it is when each path is queried. A link made between the query and the read is followed, and a regular-file link may point anywhere. Do not rely on them to keep a build from reading outside the package.

**What is tested.** Junctions on Windows, with MSVC, clang-cl and GCC (`nex_linked_*` and `nex_dangling_*`): the argument, each position in the source path, nested folders, cycles, dangling links and a folder whose listing is refused. Symbolic links have tests in `package_command_test` that skip where the process may not create them, so they have not run on the development machine, and nothing has run on Linux.

The module path is the file's path from the source root without `.nex`, with `.` for `/`: `network/http.nex` is module `network.http`. Every segment must be an ASCII identifier that is not a keyword or a reserved word, and not `_`. A file whose path breaks this is NX0306, located at `<path>/<source>/<file>` with no range. Every such file is reported, together with the files that cannot be read, in byte order of their paths, and then the check stops before parsing.

A diagnostic in a package file has the path `<path>/<source>/<file>`, with `/`. In every path of this contract that begins with `<path>/`, the `/` and `\` at the end of the argument are not repeated: `pkg/` gives `pkg/nex.toml`. A root such as `/` or `C:\` keeps its one separator.
