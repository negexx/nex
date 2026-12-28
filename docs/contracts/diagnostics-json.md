# Diagnostics and `nex check` output

Status: stable interface, added with slice 2. The checker that produces diagnostics grows in slices 3 to 8. This file fixes how a diagnostic is shaped, how it is written as text and as JSON, and what `nex check` prints and returns, so that editors, scripts and the conformance runner can rely on it from the first slice.

The machine-readable form is [`diagnostics.schema.json`](diagnostics.schema.json) (JSON Schema draft-07). The tests validate real `nex check --json` output against it. Codes come from the [registry](diagnostic-codes.md) ([ADR 0004](../decisions/0004-diagnostic-codes.md)). Messages and help text may change between releases. Codes may not.

## A diagnostic

| Part | Meaning |
|---|---|
| code | `NX` and four digits, as registered. The only part a tool should match on |
| severity | `error`, `warning` or `note` |
| message | One sentence for a person |
| primary location | The place the diagnostic is about: a byte range in a source file, or only a path when it is about a file or a directory as a whole |
| related locations | Zero or more other byte ranges, each with its own message, for example where a conflicting view starts, or the place in a generic body that drops a value that a `Result` type argument would reach (NX0501). The name resolver and the type checker fill it; in the type checker, since slice 6, for NX0501 only |
| help | Optional advice for a person |

Locations are byte ranges of an immutable source snapshot. A range is half open, so its end is the position just after its last byte, and an empty range marks a point.

## Positions

A position has three numbers.

- `offset`: the byte offset from the start of the file, counting from 0. A byte order mark counts its three bytes.
- `line`: counting from 1. A line ends with LF or CR LF. A CR that is not followed by LF does not end a line.
- `column`: counting from 1, in cells. A cell is one code point (Unicode scalar value) or, where the text is not valid UTF-8, one ill-formed byte, which a person sees as one U+FFFD. A byte order mark at the start of the file takes no column. An offset inside a multi-byte code point has the column of that code point. An offset on the line terminator (the CR or the LF of a CR LF, or an LF) and the offset at the end of the text have the column just after the last cell of the line. A CR that is not part of a CR LF is an ordinary cell.

A file is at most 4294967295 bytes, so `offset` is at most 4294967295. `line` and `column` are at most the file size plus one, so at most 4294967296: a file of 4294967294 ASCII bytes and one ill-formed byte has an end column of 4294967296, and a file of 4294967295 LF bytes has an empty last line 4294967296. Clients keep them in 64 bits.

## JSON document

`nex check --json` writes exactly one JSON document and a final LF to standard output, in UTF-8, and nothing else there.

```json
{
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "invalid UTF-8 byte sequence",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 14, "line": 2, "column": 5 },
          "end": { "offset": 15, "line": 2, "column": 6 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
```

A file with a syntax error gets the same shape. This is the document for a file whose second line is `const = 2`:

```json
{
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0102",
      "severity": "error",
      "message": "expected a name, found `=`",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 18, "line": 2, "column": 7 },
          "end": { "offset": 19, "line": 2, "column": 8 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
```

- `schema_version` is the integer 1. Any change to the shape of the document, including an added field, makes it 2. A client compares it for equality and refuses a version it does not know.
- Every object has exactly the members the schema lists. `related` is always an array and `help` is always present, as a string or `null`.
- `location.path` is the path as the user gave it, or, inside a package directory, that path without the `/` and `\` at its end, `/` and the file's path in the package with `/` (a root such as `/` or `C:\` keeps its one separator). It is `null` when the span could not be resolved. `location.range` is `null` when the diagnostic is about a file or directory as a whole, which is a path-only diagnostic (NX0001, NX0002, NX0003 for a path, and NX0306), or when the span could not be resolved. An NX0003 for a line of the manifest has the range of that line. The schema requires `range` to be `null` whenever `path` is `null`.
- Strings are valid UTF-8. A byte in a message or path that is not valid UTF-8 is written as U+FFFD, and the characters below U+0020 and DEL are escaped, so the document is always valid JSON. Other characters, C1 controls and bidirectional controls included, are written as they are: JSON is data, and a tool that shows a string from it on a terminal must sanitise it as the text form does.
- Diagnostics are listed in the order the checker reports them, and the same input always gives the same order:
  - Errors of reading a package come without any other: one for a bad manifest or source root, else one for each bad source file, in byte order of the file's path in the package.
  - Lexical and syntax errors come by module path (byte order), and inside a file by start offset of the primary range, a lexical diagnostic before a syntax diagnostic at the same offset.
  - Name errors come by module path, then by start offset, and so do type errors (groups 04, 05 and 07).

  An `NX0105` note of the [diagnostic limit](#diagnostic-limit) follows the diagnostics that its limit kept: after those of its file for lexical and syntax errors, last for name and type errors. It points at the first diagnostic that was left out. A check with no problems gives `"diagnostics": []`.

## Text

The text form is for people and is not a stable interface beyond what is stated here. It follows the layout the tests pin, in the style of `rustc`.

```text
error[NX0101]: invalid UTF-8 byte sequence
 --> src/a.nex:2:5
  |
2 | let �( = 1
  |     ^
note: first use
 --> src/b.nex:1:1
  |
1 | x
  | ^
  = help: replace the byte
```

The code line shows the source with ill-formed bytes and control characters replaced by U+FFFD, one per byte or character, so a source file cannot inject terminal escapes. Controls are the C0 and C1 controls, DEL, and the display-spoofing characters U+061C, U+200E, U+200F, U+2028, U+2029, U+202A to U+202E and U+2066 to U+2069. A tab in source stays a tab and is kept in the caret padding, so the caret lines up. The same replacement applies to the headline, help text, note text and every path, tab and newline included, so a message stays on its line. Trailing blanks of any line, message text included, are dropped; a blank here is an ASCII space or tab, so a trailing U+00A0 stays. The carets line up under the range on its first line, one per cell (a cell is a logical column, not a display width: a double-width character or a combining character shifts the caret on a terminal that draws it as two columns or none), and a range that continues past the end of that line is marked to the end of that line. The line numbers share one width.

A long line is shown through a window: the 80 cells before the range, the range, and enough after it to make 240 cells, with `...` where cells were left out at either end. The arrow line gives the true position. A diagnostic about a whole file has an arrow line with only the path and no snippet. A range that cannot be resolved has the arrow line `--> (location unavailable: <reason>)` and no snippet.

## `nex check`

`nex check [--json] [--max-errors=<n>] [--emit=interface|deps|cfg|instances|ir] <path>` checks a file or a package: its syntax, names, types, result handling, required constants, constraints and conformances.

| `<path>` | Meaning |
|---|---|
| A file | A standalone package of one module, named by the file stem. Only `std.fs` can be imported |
| A directory | A package, as the [package manifest contract](package-manifest.md) says. A directory that is not a package is NX0003 |

A path that does not exist is NX0001. A directory was NX0001 before slice 4.

| Part | Behaviour |
|---|---|
| Standard output | With `--json`, the document above. With `--emit`, the printed form, and only when the check has no error. `--emit=ir` also prints it beside `NX1001` errors, which the check itself does not report. Otherwise nothing |
| Standard error | Without `--json`, the text of every diagnostic. A usage error message and the usage line. An internal failure message (`nex: internal error: <what>`, `nex: cannot set binary mode on the standard streams` or `nex: cannot write to standard output`, for the JSON document and for a printed form). For a control-flow graph that fails the verifier, `<what>` names the graph, the rule, the block where there is one, and the problem, and nothing is printed to standard output. A fault of the lowering for `--emit=ir` prints nothing there either. Nothing else |
| Exit status | `0` when no diagnostic has severity `error`, `1` when one does, `2` for a usage error, `70` for an internal failure (an exception reaches `main`, a write to standard output or error fails, binary mode cannot be set, a control-flow graph built for `--emit=cfg` fails the verifier, or the lowering for `--emit=ir` fails, as when its IR does not verify). A usage error and an internal failure write no JSON document |

The arguments are `nex check`, the options, then the path. The options are `--json`, `--max-errors=<n>` and `--emit=<form>`, in any order, each at most once, and all before the path. `<n>` is the [diagnostic limit](#diagnostic-limit): decimal digits, `0` for none. `<form>` is `interface`, `deps`, `cfg`, `instances` or `ir`. Any other form of the command is a usage error: a missing command, an unknown command, no file, more than one file, an option twice, an option after the file, a value of `--max-errors` that is empty, is not decimal digits or does not fit the host's `size_t`, another value of `--emit`, `--emit` with `--json`, or any other argument that starts with `-` (`--max-errors <n>` with a space included), so a file called `-x` is written `./-x` (there is no `--` terminator).

`--emit=interface` prints the public items of every module, each signature with its origin as `from name`, inferred or written, `--emit=deps` the modules that each module imports, `--emit=cfg` the [control-flow graph](../decisions/0015-control-flow-form.md) of every function and method body, `test` block and field default, and `--emit=instances` one line for each generic instance that the package reaches ([reference](../language/reference.md#instances)). `--emit=ir` prints the typed IR of every function and method body, `test` block and field default that is lowered. All five are text for people and tests, and none is a stable format. A check that stops at an error of reading, parsing, names, types or ownership prints its diagnostics as usual and no printed form.

A body that `--emit=ir` does not lower yet gives one `NX1001` error on standard error, at the first construct that has no IR, and the exit status is then `1`. The IR of the others is printed all the same, and a function that is not lowered has at most a line that ends in `(no body)`. The [diagnostic limit](#diagnostic-limit) counts these errors as it does those of types. `NX1001` is a limit of this compiler and not a rule of the language, so `nex check` without `--emit=ir` never reports it.

Known limit on Windows in slice 2: the path argument is read through the process's ANSI code page, by an explicit conversion (`MultiByteToWideChar` with `CP_ACP` and `MB_ERR_INVALID_CHARS`, in `nex::native_path`), so it is the same under the MSVC standard library and libstdc++. A byte that the page cannot map makes the file unreadable and gives NX0001, with the system's reason. The `path` in a diagnostic is always the argument bytes, never the converted text. A path with a character outside the active code page cannot be given at all, because the argument itself was already rewritten when the process started. Giving `nex.exe` a UTF-8 code page manifest is the planned fix and is not part of slice 2. The reason text of NX0001 is the operating system's own message and may not be UTF-8 on Windows. Bytes that are not valid UTF-8 in either are shown as U+FFFD.

The check runs in stages, and one run gives one document or one text, whatever the number of problems.

1. It reads the manifest and the source files. An error here (NX0001, NX0002, NX0003 or NX0306) stops the check.
2. It lexes and parses every file. A recovered syntax error does not hide the diagnostics after it (a region that failed to parse gets at most one syntax diagnostic, never one per token; one mistake can still give more than one diagnostic, because the recovery has known limits). Any lexical or syntax error (NX0101 to NX0104) in any file stops the check after all files are parsed.
3. It resolves names: declarations, imports and import cycles, signatures, then bodies (NX0301 to NX0305). An error in a function header or in a field or payload type stops before the bodies. One failed name is reported once, and each module reports a name missing from one place once, at its first mention.
4. With no name error it checks types: signatures, then constants and bodies, patterns and result handling (NX0401 to NX0408, NX0501 to NX0504, NX0601 to NX0604 and NX0701 to NX0703). A rejected signature stops before any body. Constraints, conformances and generic bodies are checked in this stage. Afterwards the instances that the package reaches are listed (NX0605), only when no diagnostic exists.
5. With no type error it checks ownership, one function, test block or field default at a time (NX0201 to NX0205 and NX0207 to NX0211); headers give NX0206 and NX0208.

A check that gives `0` has no syntax, name, type, constraint, conformance or ownership error that this version can find, and nothing more. A loan through the result of a call, and a view that a call may store, are followed from the signature of the callee ([ADR 0020](../decisions/0020-loan-checking.md) and [ADR 0023](../decisions/0023-call-loans.md), both proposed).

## `nex build`

`nex build [--release] [--emit=ir|asm|llvm-ir] [-o <path>] <path>` writes diagnostics as text on standard error; it has no `--json` and no `--max-errors`. It reports what `nex check` reports and, where the check passes, `NX1001`, `NX1002` and `NX1003`; `--emit=ir` never reports `NX1002`, as it stops before the backend. With `--emit` the printed form goes to standard output, and a package with an error prints none.

The exit status is `0` on success, also with a warning about a file of an earlier build that could not be removed; `1` when a diagnostic is an error or the output cannot be made; `2` for a usage error, for a package with no name and no `-o`, for an output path that cannot be converted or made absolute, for an output or a PDB that is a file of the package, for a program named `.pdb` in a build without `--release`, for `--emit` with `-o`, for an argument with a character that the Windows code page lacks, and for a `nex` built without the native backend; and `70` for an internal failure.

## Diagnostic limit

A file that is wrong in every byte would otherwise give one diagnostic for each, so the checker keeps a limited number of diagnostics: 1,000 unless `--max-errors=<n>` says otherwise, and `0` means no limit. The limit counts lexical and syntax diagnostics for each file, and name or type diagnostics once for the whole package. It is a limit of this compiler and not a rule of the language. It was added with slice 3, and it changes neither the shape of the document nor `schema_version`.

- The ones kept are the first `n` in the order above, lexical and syntax counted together.
- When some are left out, one more diagnostic follows them: code `NX0105`, severity `note`, message `N further errors were not reported` (`1 further error was not reported` for one), with the primary range of the first diagnostic left out. When none is left out there is no such note, so a file with exactly `n` diagnostics has none. In a package, each file over the limit has its own note.
- The limit changes nothing else: every file is lexed and parsed to its end, and the exit status is the same, because a limit of one or more keeps at least one error.
- The errors of reading (`NX0001`, `NX0002`, `NX0003`, `NX0306`) are not limited or counted.

## Source input errors

These are the errors of reading the input: the group 00 codes of the [registry](diagnostic-codes.md) and NX0306. Every one has a path and no range, except an NX0003 for a line of the manifest. The `<path>` of a file in a package is the one that the [package manifest contract](package-manifest.md) gives.

| Code | When | Primary location | Message |
|---|---|---|---|
| NX0001 | A file does not exist, is not a regular file or cannot be read (a link under the source root that is named `*.nex` and has no target is such a file), or the source root or any folder below it cannot be listed (reported at the source root) | The path, no range | `cannot read <path>: <reason>`, where the reason is the operating system's text, the literal `the file ended before its measured size` when a read stops short of the size taken before it (the file changed or an I/O error cut the read), or the literal `not a regular file` for a device, FIFO or socket that the driver sees as one (a device name such as `NUL` on Windows can instead give the operating system's own text) |
| NX0002 | A file is 4 GiB or more, so a byte offset would not fit 32 bits | The path, no range | `<path> is too large: <size> bytes, the limit is 4294967295` |
| NX0003 | A bad manifest or package: see [its cases](package-manifest.md#nx0003-a-bad-manifest-or-package) | A line of the manifest, or a path with no range | Free text |
| NX0306 | A source file's path is not a [module path](package-manifest.md#module-paths) | The file, no range | Free text |

Malformed UTF-8 in a file that was read is NX0101, reported at the lead byte of the first ill-formed sequence (or at the stray byte itself), with a range of one byte, and only for that first one: the file gets one invalid-UTF-8 diagnostic, whether the byte is in code, in a comment or in a string. NX0101 also covers every other malformed token (a bad digit separator, an unterminated string and so on), and each of those is its own diagnostic. Since slice 3 the lexer reports it, at the same place as the slice 2 reader did; the driver no longer checks the bytes itself. The syntax codes NX0102, NX0103 and NX0104 are in the [registry](diagnostic-codes.md). `corpus_lint` matches an expected diagnostic by code and line, and the conformance runner by code, severity `error`, file and the line of the range, never by message. A path-only diagnostic has no line, so the runner cannot yet expect NX0306: see the [open question in the corpus contract](conformance-corpus.md#known-gaps).
