# Conformance corpus format

Status: slice 1 contract. The checker is `tests/conformance/tools/corpus_lint.cpp` (the entry point) with `corpus_lint.hpp` (the implementation).

The corpus states, for each program, whether a conforming implementation accepts it or rejects it with a named diagnostic on a named line. The language rules are in `docs/language/reference.md`. The format checker does not parse Nex and does not decide whether a program is accepted. No working Nex compiler exists yet. `nex check` parses every program, resolves its names and, since slice 6, checks its types, results, required constants, constraints and conformances, and the corpus runner (below) checks that. Since slice 8 it also checks moves and, inside one function, loans and view lifetimes, and the runner requires the ownership codes that it gives. A case on the pending list, or one rejected for any other later rule, is only shown to be free of the errors that are checked, and no program in the corpus has been fully ownership checked, compiled or run.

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
| `fail/`, directory | `expect: NX0306 <path>` | rejected with NX0306 at `<path>`, with no line, for example `src/my-file.nex` |

NX0306 is about a file's name, so it has no range. It is the only code written without a line, and it has no other form: a line form for NX0306, or a path alone for another code, is `bad-expect`.

- `NXnnnn` is a code in the registry, see `docs/contracts/diagnostic-codes.md`.
- A single-file case accepts any file name, so it cannot expect NX0306.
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
| `bad-expect` | the value is not `ok` and not one of the three forms; a line form for NX0306 or a path alone for another code; a line form in a directory case, or a path form in a single-file case |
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

## Runner

Slice 3 and slice 4 run `nex check` on every case: `tests/e2e/run_corpus_case.cmake`, registered by `tests/e2e/CMakeLists.txt` as one `nex_corpus_<id>` CTest test per case (the name is `nex_corpus_` and the case id with each `/` written as `_` and nothing else changed, so a single-file case keeps its `.nex`: `nex_corpus_pass_min_generic.nex`, and a directory case has no suffix: `nex_corpus_pass_multi_module_decoder`). The runner is a CMake script and is not part of `corpus_lint`.

- A single-file case is one run, `nex check --json <file>`. A directory case is one run of its directory as a package, or, with `rev1/` and `rev2/`, one run of each revision on its own.
- A `fail/` case whose code `nex check` gives (NX0101 to NX0103, NX0201 to NX0204, NX0206 for a `ViewMut` result, NX0207 to NX0211, NX0301 to NX0306 and NX04xx, NX05xx, NX06xx and NX07xx; not NX0605, a limit) must produce, in the run that holds the named file, exactly one diagnostic: that code, severity `error`, in that file, on line N (with a `null` range for NX0306), and exit status 1. Every other run is clean: an empty `diagnostics` array and exit status 0. An ownership case whose code `nex check` does not give yet is on the pending list, `tests/e2e/corpus_pending.cmake`: every run of it must be clean, so one that starts to be reported fails until it leaves the list. A case that expects any other later code is only shown to be clean.
- Every run is made twice and must give the same status and byte-identical standard output and standard error. The document validates against [the schema](diagnostics.schema.json), and standard error is empty. For every file of the case `nex_syntax_dump` also runs twice, exits 0 and prints a tree (its output starts with `tree file=`).
- A run that reaches its end writes a stamp, `ran.stamp`, with its case, run count and file count.

Four more tests make sure that the case tests are all there and all ran: `nex_corpus_count` (145 cases in 160 files on the disk), `nex_corpus_registered` (one test per case on the disk, running that case, none disabled, none `WILL_FAIL`, none extra), and `nex_corpus_setup` with `nex_corpus_executed`, the setup and the cleanup of the CTest fixture `nex_corpus` (every case left a stamp with the right counts). A filtered run, such as `ctest -R nex_corpus_pass_min_generic` (a regex, which matches that test), fails `nex_corpus_executed` by design, because it is not a run of the corpus. `ctest -R nex_corpus` runs the corpus alone and is the corpus-only run. An empty selection fails through `noTestsAction: error` of the test presets. Nothing inside CTest can see a run that excludes every corpus test (`-E nex_corpus`).

The checks have negative controls, so that a runner that accepted everything would show. The 56 `nex_runner_*` tests run the real runner on five fixture cases (`tests/e2e/fixtures/corpus`), one type error (`tests/e2e/fixtures/corpus_types`) and one pending case (`tests/e2e/fixtures/corpus_pending`): 12 tests in which the runner accepts the faithful double on the five cases and the real tools on all seven, and 44 in which it must fail, for the message of that fault. One shows that a type code that is not given fails, one that an ownership code that is not given fails, and one that a pending case with a diagnostic fails; the other 41 put a double (`nex_corpus_double`) in place of the tools, with one fault each (a severity of `warning` or `note`, missing or extra diagnostics, a wrong code, file, line or exit status, a range on the NX0306 fixture, invalid, empty or `{}` JSON, text on standard error, a nondeterministic output, a dump tool that prints nothing, nothing like a tree, exits 1 or differs between runs). The 20 `nex_gate_*` tests do the same for `nex_corpus_registered` and `nex_corpus_executed`.

## Known gaps

- No case expects a path-only code other than NX0306. A case has no manifest and every file of it is read, so NX0002 and the NX0003 of a manifest cannot be written as a case.

- NX0305 (ambiguous root) has no program. The form with a dependency package cannot be a case, because a case has no manifest or dependency package. The form with a module `std` that imports a path starting with `std` could be one, and none was written. `NamesImports.PackageModuleStdMakesStdImportsNx0305` covers it.
