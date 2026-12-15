# Conformance corpus format

Status: slice 1 contract. The checker is `tests/conformance/tools/corpus_lint.cpp` (the entry point) with `corpus_lint.hpp` (the implementation).

The corpus states, for each program, whether a conforming implementation accepts it or rejects it with a named diagnostic on a named line. The language rules are in `docs/language/reference.md`. The format checker does not parse Nex and does not decide whether a program is accepted. No Nex compiler exists yet, so no program in the corpus has been compiled or run.

Nex source accepts LF and CRLF line endings. Every tool that reads the corpus accepts both. A CR counts as a line ending only before an LF, so a lone CR at the end of a line stays in the text. A UTF-8 byte order mark at the start of a case file, of `coverage.txt` or of the registry is ignored.

## Layout

```
tests/conformance/
  pass/           programs a conforming implementation accepts
  fail/           programs it rejects, each with a diagnostic
  coverage.txt    manifest of ids the corpus must cover
  README.md
  tools/          corpus_lint and its fixtures (never scanned)
```

A runner scans only `pass/` and `fail/`.

A case is one of:

- `<name>.nex` directly in `pass/` or `fail/`: a single-file case.
- a directory `<name>/` whose files are `src/**/*.nex`: a one-revision case.
- a directory `<name>/` whose files are `rev1/src/**/*.nex` and `rev2/src/**/*.nex`: a two-revision case.

The case id is its path below `pass/` or `fail/`.

Layout rules, each breach is `bad-layout`:

- An entry directly in `pass/` or `fail/` is a `.nex` file or a directory. A symbolic link, or any other entry, is `bad-layout`.
- A directory case mixes no layouts: either every file is under `src/`, or every file is under `rev1/src/` or `rev2/src/` and both revisions have a `.nex` file.
- Every file in a directory case is a `.nex` file. Subdirectories are allowed. A symbolic link, or any entry that is neither a file nor a directory, is `bad-layout`.
- `pass/` and `fail/` must exist. `coverage.txt` must exist as a regular file: a directory, a symbolic link or any other entry in its place is `bad-layout`. The registry path must also be a regular file, and a symbolic link in its place cannot be read.
- Every file and directory name below `pass/` and `fail/`, at any depth, matches `[A-Za-z0-9_.-]+`: ASCII letters, digits, underscore, dot and hyphen. A space, any other punctuation and any non-ASCII character make the name `bad-layout`, and the message gives the name. So a path in an `expect:` value is plain ASCII with no space, and it sorts the same on every system.

## Header

The header file is the case file. For a directory case it is the first `.nex` file in byte-wise order of its path relative to the case directory, using `/`. For a two-revision case that file is under `rev1/`.

The header is the run of consecutive lines at the start of the header file that begin with `//! `. Each header line has the form `//! key: value`.

A `//! ` line that is not in the header block is `late-header`. That is a later `//! ` line in the header file, or any `//! ` line in another file of the case. Late header lines are not read.

| Key | Count | Value |
|---|---|---|
| `expect:` | exactly once | the expected outcome, see below |
| `covers:` | at least once | comma-separated manifest ids; a line may list several |
| `runs: slice N` | optional, `pass/` only | `slice`, then N, a positive integer: the implementation slice that first runs the program |

Unknown keys, a header line with no `key:`, an empty `covers:` value, and a repeated `expect:` or `runs:` are `bad-header`. A `runs:` line in `fail/` is `bad-runs`.

## Expected outcome

| Case | Value | Meaning |
|---|---|---|
| `pass/` | `expect: ok` | accepted |
| `fail/`, single file | `expect: NXnnnn line N` | rejected with code NXnnnn on line N of the case file |
| `fail/`, directory | `expect: NXnnnn <path>:N` | rejected with code NXnnnn on line N of `<path>`, given relative to the case directory with `/`, for example `src/b.nex` or `rev2/src/b.nex` |

- `NXnnnn` is a code in the registry, see `docs/contracts/diagnostic-codes.md`.
- `N` is a physical line of the file, from 1 to the file's line count. Header lines count. A final line without a newline counts; a trailing newline adds no line. A CRLF is one line break.
- `pass/` with any diagnostic value is `pass-not-ok`. `fail/` with `ok` is `fail-needs-code`.

## Coverage manifest

`tests/conformance/coverage.txt` holds one `<id> <description>` per line. Lines starting with `#` and blank lines are ignored.

- An id matches `[a-z][a-z0-9_.-]*` and is listed once.
- The description is not empty.
- Every id needs at least one program that covers it, and every id in a `covers:` line must be listed.

A line that does not have a valid id and a description is `bad-layout`.

## Diagnostic registry

`docs/contracts/diagnostic-codes.md` registers each code on a row that matches `^\| (NX[0-9]{4}) \|`. A second row for a code is a `registry` problem.

## Tool

```
corpus_lint <conformance-dir> <registry>
```

- Exit 0 when the corpus is clean.
- Exit 1 when there are problems, when the arguments are wrong (usage error, message on stderr), or when the conformance directory is missing or an input file cannot be read (message on stderr). An input cannot be read when it cannot be opened, is not a regular file, or a read ends before the file's size, because a failed read can look like the end of the file.
- Each problem is one line: `path:line: [id] message`. `path` is relative to the conformance directory with `/`. Problems about `expect:`, `covers:` and `runs:` are reported on that header line of the header file. Manifest problems use `coverage.txt`. Registry problems use the registry path with `/` separators. File-level problems use line 1.
- Problems are printed in a fixed order: registry, then `coverage.txt`, then the cases in `pass/` and then `fail/`, each directory in byte order of its name, and the files inside a directory case in byte order of their relative path; then uncovered manifest entries. The header file is the first file of a case, so its problems, including those about `expect:`, `covers:` and `runs:`, come before the problems of the files after it.
- A failing run ends with `corpus_lint: N problem(s)`.
- A clean run prints one line per manifest entry, in `coverage.txt` order, then the summary:

```
covered <id>: <n> program(s)
corpus_lint: ok (<p> pass, <f> fail, <m> manifest entries)
```

`<n>` counts the distinct programs that list the id. `<p>` and `<f>` count the case entries in `pass/` and `fail/` that have a valid layout.

### Problem ids

| Id | Reported when |
|---|---|
| `bad-layout` | an entry in `pass/` or `fail/` is not a `.nex` file or a directory; a directory case breaks the layout rules; a file or directory name is outside `[A-Za-z0-9_.-]+`; `pass/` or `fail/` is missing; `coverage.txt` is missing or is not a regular file; a manifest line has no valid id or no description |
| `bad-header` | a header line has no `key:` or an unknown key; `covers:` is empty or has an empty id; `expect:` or `runs:` is repeated |
| `late-header` | a `//! ` line is outside the header block |
| `missing-expect` | the header has no `expect:` line |
| `missing-covers` | the header has no `covers:` line |
| `bad-expect` | the value is not `ok` and not one of the two forms; or it is a line form in a directory case, or a path form in a single-file case |
| `bad-runs` | `runs:` is not `slice N` with N a positive integer, or it is in `fail/` |
| `pass-not-ok` | a `pass/` program expects a diagnostic |
| `fail-needs-code` | a `fail/` program expects `ok` |
| `unregistered-code` | the expected code is not in the registry |
| `bad-path` | a directory case names a path that is not one of its `.nex` files |
| `line-out-of-range` | N is 0 or larger than the line count of the named file |
| `unknown-cover` | a `covers:` id is not in the manifest |
| `duplicate-id` | a manifest id is listed twice; the second line is reported |
| `uncovered-entry` | a manifest id has no covering program |
| `registry` | a registry code has a second row; the second row is reported |

A program that has other header problems still counts toward coverage through its `covers:` lines, so one bad header does not also produce `uncovered-entry`.

## Known gaps

- NX0305 (ambiguous root) has no program. A case is a file, or a directory with `src/` files and no manifest or dependency package, so no case can name a package root that two packages could claim.
