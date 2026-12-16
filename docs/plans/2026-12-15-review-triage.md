# Plan: review-triage fixes (issue negexx/nex#6)

Plan check: claude-opus-5-5 (medium), 3 blockers and the majors fixed in steps 1, 2, 3, 4, 5, 6a, 6b and 7 (not re-checked)

Findings cited by id (`portability-1`, `grammar-wellformed-*`, `diagnostic-registry-*` and so on) are in
`C:\Users\dagda\Downloads\nex\nex\docs\reviews\slice-1-swarm-review.md` and `slice-2-swarm-review.md`.
Those two files are untracked in the main checkout and are not in the worktree.

Spec: the approved spec "Nex review triage fixes (commit 1b85f88)" in the session, copied into issue
negexx/nex#6 (labels `ultraflow:in-progress`, `mode:standard`). Branch `ultraflow/review-triage`,
worktree `.claude/worktrees/review-triage`. Mode: standard.

Rules for every step: tests first where code allows it; C++ follows `docs/contracts/cpp-style.md`
and ADR 0008 (strict warnings as errors, `clang-format` and `clang-tidy` 23.1.7 clean); accepted ADRs
are amended with a dated section, never rewritten; `Nex.md` labels (Core, Draft, Prototype, Later)
are kept; no text may claim a working compiler. The spec's seven slices are steps 1 to 5, 6a and 6b,
and 7. The steps run in order; only steps 2 and 4 share no file with their neighbours.

Commands used by every Check line (run from the worktree root, in a shell where `vcvars64.bat` is set
and LLVM 23.1.7 is first on `PATH`; the MinGW `gcc-debug` preset needs no `vcvars`):

```sh
cmake --preset clang-cl-debug
cmake --build --preset clang-cl-debug
ctest --preset clang-cl-debug
cmake --build --preset clang-cl-debug --target format-check
cmake --build --preset clang-cl-debug --target tidy
cmake --preset gcc-debug
cmake --build --preset gcc-debug
ctest --preset gcc-debug
```

## 1. Windows path conversion (spec slice 1, `portability-1`)

Files:
- Create `tools/nex/native_path.hpp`
- Create `tools/nex/native_path_windows.cpp`
- Create `tools/nex/native_path_posix.cpp`
- Modify `tools/nex/CMakeLists.txt` (pick the platform file as `stdio_mode_*` is picked, but add it to `nex_cli`, which `check_command_test` links)
- Modify `tools/nex/check.cpp` (`check_file`: build the path with `native_path`)
- Modify `tests/e2e/run_nex_check.cmake` (optional `COPY_FROM` and `COPY_TO`: copy a file before running)
- Modify `tests/e2e/CMakeLists.txt` (two accented-path tests, Windows only)
- Modify `tests/unit/check_command_test.cpp` (a `native_path` test for the cross-platform cases)
- Modify `docs/contracts/diagnostics-json.md` (the "Known limit on Windows in slice 2" paragraph: the path is read through the ANSI code page by an explicit conversion, the same under MSVC STL and libstdc++)
- Modify `docs/contracts/cpp-style.md` (the "NOLINT in use" table: add a row for every `NOLINT` the new Windows file needs, and reword "This is the only one in the repository" to match. The file should need none if `<windows.h>` can be avoided with `<stringapiset.h>` and `<errhandlingapi.h>` and the include-cleaner check is satisfied; if it needs one, the row names the check and the reason)

Interface: `namespace nex { [[nodiscard]] std::expected<std::filesystem::path, std::error_code> native_path(std::string_view path); }`.
- Windows: an empty input returns `std::filesystem::path{}`. Otherwise `MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, ...)` in two calls (size, then convert) and a path built from the `std::wstring`. A failure returns `std::unexpected(std::error_code{static_cast<int>(GetLastError()), std::system_category()})`.
- POSIX: returns `std::filesystem::path{path}`.
- `check_file` calls it first. On an error it reports `cannot_read(path, error.message())`, with the diagnostic path unchanged (still the argument bytes).

Reuse: none found after searching `MultiByteToWideChar`, `native_path`, `CP_ACP`, `u8path` in `compiler/` and `tools/`. The Windows file follows `stdio_mode_windows.cpp` for its layout and for how it handles include-cleaner; it adds a `NOLINT` only where a check forces one, with its row in `cpp-style.md`.
Blocked by: none
Complexity: high (Win32 API, a platform seam in the build, two compilers' library behaviour)

Tests first, then code:
- e2e `nex_check_accented_path_json`: copies `valid.nex` to `${CMAKE_CURRENT_BINARY_DIR}/café.nex`, runs `check --json` on it, expects status 0, `json`, empty stderr, no diagnostics.
- e2e `nex_check_accented_missing_json`: path `${CMAKE_CURRENT_BINARY_DIR}/cafè_absent.nex`, expects status 1, `json`, `CODE NX0001`, valid JSON.
- Both are registered only on Windows when the configure-time code page is 1252 or 65001, read with `cmake_host_system_information(RESULT acp QUERY WINDOWS_REGISTRY "HKLM\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage" VALUE ACP)`. Otherwise a `message(STATUS ...)` says they were skipped and why.
- Unit: `native_path("dir/a.nex")` equals `fs::path{"dir/a.nex"}`; `native_path("")` is an empty path.
- Before the code change, the first e2e test must fail on `gcc-debug` with status 70. This holds when the active code page is 1252, as on this machine; under 65001 it already passes.

Check: on `gcc-debug`, `clang-cl-debug` and `msvc-debug` (the `cl` build the Tooling gate requires, and where `<windows.h>` meets the MSVC warning set), `ctest -R "nex_check_accented|CheckCommand"` passes (the first e2e test failed before the change on `gcc-debug`); `format-check` and `tidy` clean on `clang-cl-debug`; the full `ctest` of the three presets passes.

## 2. tidy with tests disabled (spec slice 2)

Files:
- Modify `cmake/NexQuality.cmake` (after `NEX_TIDY_SOURCES` is set: `if(NOT NEX_BUILD_TESTS)` then `list(FILTER NEX_TIDY_SOURCES EXCLUDE REGEX "^${PROJECT_SOURCE_DIR}/tests/")`, with the path regex-escaped, so a checkout whose path contains `/tests/` is not mismatched; `format-check` still gets all files)
- Modify `docs/contracts/cpp-style.md` (the Tooling gate: item 3 and the CMake part. `tidy` with tests off skips test sources. `tidy` skips the other platform's `stdio_mode_*` and `native_path_*` file. `tidy` is only registered for `cl` and `clang-cl`, because it reads that compile database. All three are deliberate)

Interface: no new names. `NEX_BUILD_TESTS` is the existing option in `CMakeLists.txt`.
Reuse: the existing `list(FILTER ... EXCLUDE REGEX ...)` lines.
Blocked by: step 1 (the new `native_path_*` files are what the filter text names, and `cpp-style.md` is edited there first)
Complexity: medium (two places: the CMake filter and the contract text)

Check (first run before the edit, expect failure):
```sh
cmake --preset clang-cl-debug -B build/clang-cl-notests -DNEX_BUILD_TESTS=OFF
cmake --build build/clang-cl-notests --target tidy
```
The second command fails before the edit and exits 0 after. `cmake --build --preset clang-cl-debug --target tidy` and `format-check` stay clean with tests on.

## 3. JSON schema and validator (spec slice 3)

Files:
- Modify `docs/contracts/diagnostics.schema.json` (`definitions.location`: add draft-07 `"if": {"properties": {"path": {"type": "null"}}, "required": ["path"]}, "then": {"properties": {"range": {"type": "null"}}}`)
- Modify `docs/contracts/diagnostics-json.md` (state the rule next to the location rule it already holds)
- Modify `tests/e2e/nex_json_validate.cpp` (usage rule below)
- Create `tests/e2e/expect_status.cmake` (arguments `-DCMD=<exe|arg|arg>`, joined with `|` as `nex_add_check_test` joins `NEX_ARGS`, and `-DEXPECT_STATUS=n`; runs the command with `execute_process`, fails when `RESULT_VARIABLE` differs; the same `cmake_minimum_required(VERSION 3.28)` as `run_nex_check.cmake`)
- Create `tests/e2e/fixtures/null_path_with_range.json` (an NX0101 document, path null, range populated)
- Create `tests/e2e/fixtures/valid_document.json` (`{"schema_version": 1, "diagnostics": []}` plus a final LF)
- Modify `tests/e2e/CMakeLists.txt` (new tests below)

Interface: in `nex_json_validate.cpp`, `main` treats the program as a usage error (status 2) unless the arguments are exactly `<schema> <document>` or `--expect-invalid <schema> <document>`. `--expect-invalid` anywhere else, such as `--expect-invalid <schema>` with three arguments, is usage. The comment at the top of the file is unchanged.
Reuse: the `add_test` form already used for `nex_json_validate_rejects_*`.
Blocked by: step 1 (shares `tests/e2e/CMakeLists.txt`)
Complexity: medium

CTest entries, written first:
- `nex_json_validate_rejects_null_path_with_range`: `--expect-invalid` with the schema and `null_path_with_range.json`, status 0. Fails on the current code (the schema accepts the document).
- `nex_json_validate_expect_invalid_needs_two_files`: `expect_status.cmake` with `--expect-invalid <schema>`, expects 2. Fails on the current code (it returns 1).
- `nex_json_validate_expect_invalid_rejects_valid_document` and `nex_json_validate_expect_invalid_rejects_missing_file`: expect 1. These two already pass on the current code. They are controls that pin the behaviour, so a later change to the argument parsing cannot lose it.

Check: the first two entries fail before the edits and pass after; `ctest -R "nex_json_validate|nex_check"` on both presets passes; `ctest -R "JsonRender|JsonSchema"` still passes against the stricter schema (this is the check that the writer's output is unaffected); `format-check` and `tidy` clean.

## 4. corpus_lint edge cases (spec slice 4)

Files:
- Modify `tests/conformance/tools/corpus_lint.hpp`:
  - `split_lines`: remove the CR only when the line ended with an LF.
  - `read_manifest`: use `fs::symlink_status`. Not found keeps `coverage.txt is missing`; any other non-regular entry reports `coverage.txt is not a regular file`, both `[bad-layout]` at `coverage.txt:1`.
  - `read_file`: test `fs::is_regular_file(fs::symlink_status(path))` before opening the stream.
  - `cannot_read` (line 203), `read_registry`'s `shown` (line 381, `generic_string()`) and `corpus_lint_run`'s "not a directory" message (line 649, `conformance.string()`): all three print `generic_utf8(path)`, so every report names a path the same way.
- Modify `tests/conformance/tools/corpus_lint_test.cpp`:
  - Update the exact-message expectations that build the path with `path.string()` (lines 146, 350, 352, and the `missing_path` at 365) to use `corpus_lint::generic_utf8`, so they follow the new form.
  - Add the two fixture cases below to `check_failing_fixtures`. There is no `split_lines` unit test and none is added: the `header-lone-cr` fixture is its test.
  - For `manifest-is-directory`, keep the `check_problems` call, then assert on the returned output that it contains `coverage.txt is not a regular file` and not `is missing`. `check_problems` compares location and id only, so this message check is what fails before the edit.
- Modify `docs/contracts/conformance-corpus.md` (the `bad-layout` row of the problem-id table: `coverage.txt` is missing or is not a regular file; line 7: a CR counts as a line ending only before an LF, so a lone CR at the end of a line stays in the text)
- Create `tests/conformance/tools/fixtures/manifest-is-directory/coverage.txt/keep`, `.../pass/ok.nex`, `.../fail/ok.nex` (copy the pair from `missing-coverage`). Expected list: `coverage.txt:1: [bad-layout]`, `pass/ok.nex:2: [unknown-cover]`, `fail/ok.nex:2: [unknown-cover]`, as for `missing-coverage`.
- Create `tests/conformance/tools/fixtures/header-lone-cr/coverage.txt`, `.../pass/cr.nex`, `.../fail/ok.nex`. `pass/cr.nex` has the header `//! covers: <an id listed in its coverage.txt>` then `//! expect: ok` followed by a lone CR as the final bytes of the file, with no LF. Copy the manifest and `fail/ok.nex` from `bad-expect` so that no other problem is reported. The fixtures directory is `-text` in `.gitattributes`, so the bytes are kept.

Interface: no public change. Expected reports: `header-lone-cr` gives `pass/cr.nex:2: [bad-expect]` (a CR is not in `kBlanks`, so after the fix the value is `ok` plus a CR, and `parse_expect` rejects it, while before the fix the CR was stripped and the file passed). Confirm both lines from the first run, then pin them.
Reuse: the fixture layout and `check_problems` helper of the existing cases; `kBlanks` unchanged.
Blocked by: none
Complexity: medium

Check: `ctest -R corpus_lint` passes on `clang-cl-debug` and `gcc-debug`, with both new cases failing before the edit; `corpus_lint` on the real corpus still prints 37 pass, 69 fail and 105 manifest entries; `format-check` and `tidy` clean.

## 5. Regression tests (spec slice 5)

Files (all Modify; no non-test change expected, and a test that finds a real defect stops the step):
- `tests/unit/check_command_test.cpp`:
  - `check_stream` with a `VirtualText` that grows past the limit: NX0002 in text and JSON.
  - A `FailingText` streambuf whose `underflow` sets `errno = EIO` and throws, giving `badbit`: NX0001 with the message of `std::error_code{EIO, std::generic_category()}`.
  - A short read where the stream ends with `errno = EIO` set: NX0001 with that message.
- `tests/unit/text_render_test.cpp`: a later line after a 500-byte first line, an initial LF with a span at offset 0, and a window that runs through four-byte code points.
- `tests/unit/json_render_test.cpp`: a golden test that U+0085 is written raw, and the null-path-with-range case from step 3. Extend the existing `kMutations` table of `JsonSchema.NegativeControlsAreRejected`, which already removes `schema_version`, `help`, `range` and a related `message`, with the missing members (`diagnostics`, `code`, `severity`, `message`, `location`, `related`, `path`, `start`, `end`, `offset`, `line`, `column`, a related `location`), each expecting `schema_errors > 0`. No second table.
- `tests/unit/diagnostic_test.cpp`: `DiagnosticCode::parse` of `NX0301`, `NX0409`, `NX0507`, `NX0608`, `NX9999`, each valid.

Interface: existing helpers only: `VirtualText`, `render_one`, `schema_errors`, `use_checked_in_schema`, `rich_document`.
Reuse: searched the four files; the helpers above exist.
Blocked by: steps 1 and 3 (`check_command_test.cpp` and `json_render_test.cpp`)
Complexity: medium

Check: for each new test, flip the guarded line (set `kMaxCellBytes` to 3, remove the `end > start` guard, cap the digit predicate at `'8'`, or drop a required member from the schema) in a scratch edit and watch the test fail, then revert. Then `ctest -R "CheckCommand|RenderText|JsonRender|JsonSchema|DiagnosticCode"` passes on both presets; `format-check` and `tidy` clean.

## 6a. Ownership rulings (spec slice 6, part 1)

Files:
- Modify `docs/language/reference.md`:
  - **Shared-view mutability.** In the mutable-place paragraph of `Access modes and call sites`, an element reached through a `View<T>` or `str` is never a mutable place, even when the `View` is a `var` binding. A `var` view binding may be reassigned (a rebind). Add three annotated examples: write through a shared view (NX0207), forming a `ViewMut` from a shared view's element (NX0207), and the allowed rebind.
  - **Wrapped views** (user decision: recursive containment). In `Views stored in structs` and `View holders stay local`, a field whose type contains a view, directly or through `Option`, `Result`, an array or another view holder, makes the struct a view holder. The existing holder rules apply to it, `pub` or not, and to return types.
  - **ViewMut returns.** In `Implicit transfer sites` and `Forming a ViewMut`, returning a bare binding that is an `edit` parameter of type `ViewMut<T>` is a move of a value the caller lent (NX0211), distinct from forming a `ViewMut` from an owner at a `return` (the conversion row in `Forming a view`). Two cases stay as they are and the text says so: a local `let` or `var` binding of type `ViewMut<T>` that was formed from an owner (such as `let w: ViewMut<u8> = packet` in `pass/viewmut_reborrow.nex`) holds its own exclusive view and may be returned, where rule 4 allows the result type; and a `take` parameter of type `ViewMut<T>` is not an edit origin, so returning it is already NX0206 at the header under rule 4 and ADR 0006. A returned reborrow is not defined in this version, so the caller never holds two usable exclusive views.
- Modify `docs/decisions/0009-ownership-rulings.md` (a new `## Amendment 15 December 2026` section with three rows for the rulings and the line that no corpus program covers them yet, with the corpus follow-up named)
- Modify `docs/decisions/0006-origin-clause.md` (one sentence under its existing view-holder amendment, pointing to the 0009 amendment)
- Modify `docs/contracts/diagnostic-codes.md` (Meaning of NX0207: an element reached through a shared view; NX0211: returning an `edit` parameter of type `ViewMut<T>`; NX0208: a view holder through a field whose type contains a view. Step 6a owns these three rows. Step 7 adds the other NX0208 wording, `diagnostic-registry-7`, on top)

Interface: none. The labels stay (`Draft` for the new text unless the paragraph it joins says otherwise).
Reuse: the existing example style of `reference.md` (comment `// rejected (NXnnnn): reason`).
Blocked by: step 4 (`corpus_lint` checks the registry's shape, so run it last on this file); no file shared with step 5
Complexity: high (language semantics that later slices implement)

Check:
- `corpus_lint` on the real corpus and `ctest -R corpus_lint` still pass with the same counts.
- `rg -n "View<|ViewMut<|str\b|struct " tests/conformance/pass tests/conformance/fail` lists every program that mentions a view type, a `str` or a struct. Read each against the three rulings, including struct fields of type `Option<View<..>>`, `Result<View<..>>` and arrays of views, and writes through a `var` `View` or `str` binding. Any conflict stops the step: report it to the user, and edit no corpus program, because corpus changes are deferred.
- The reviewer reads the three rulings against lines of the reference they touch for contradictions.

## 6b. Grammar clarifications (spec slice 6, part 2)

Files:
- Modify `docs/language/reference.md`:
  - `Newlines and statement continuation`: the physical-break rule says when a break becomes an `NL`; a leading `.` can suppress the break after `>`; `=>` and `catch` can suppress the break before a brace; the signature rule is about an emitted `NL`; the closed continuation list excludes `!`. Shorten the prose.
  - `Type syntax` and `Structs, enums, interfaces and implementations`: `generics` allows a trailing comma so `fn f<T,` followed by `>() {}` parses, and `type_args` does not.
  - `Lexical and syntax errors`: the NX0103 sentence matches `Statements` (a call, a call followed by `?` or `catch`, a standalone `match`).
  - Align Prototype labels and the reserved-word description (`grammar-wellformed-6`, `-7`, `prose-vs-grammar-4`) and shorten the recursion explanation.
- Modify `docs/decisions/0005-statement-continuation.md` (a `## Amendment 15 December 2026` section; extend `Verification` with the boundary cases: the `generics` trailing comma and the `type_args` rejection, a leading-dot after `>`, `=> {` and `catch {` before a brace, a signature `NL`, and `!`)

Interface: none.
Reuse: the existing `Resolved cases` pattern of ADR 0005.
Blocked by: step 6a (shared file `reference.md`)
Complexity: medium

Check: `ctest -R corpus_lint` unchanged; `rg -n "NX0103" docs/language/reference.md docs/contracts/diagnostic-codes.md` shows the same list of forms in the three places (the registry row at `diagnostic-codes.md` line 38 already agrees and is read, not edited); no sentence claims a lexer or parser exists. The finding text for `grammar-wellformed-1` to `-7`, `prose-vs-grammar-4` and `diagnostic-registry-4` is in the slice 1 review file named at the top.

## 7. Documentation drift (spec slice 7)

Files (Modify):
- `docs/contracts/diagnostic-codes.md`: replace `Status: registry for slice 1`; NX0001 Meaning adds "not a regular file" and the short read; NX0502 notes the `test` block exception; NX0406 adds constant ranges with `a > b`; NX0404 adds ordering and arithmetic on `bool`; NX0208 adds assignment to a place and passing a view holder in any mode (diagnostic-registry-1, -3, -5, -6, -7, consistency-1).
- `docs/decisions/0004-diagnostic-codes.md`: the registry starts at `NX0001` (a dated amendment, diagnostic-registry-1).
- `tests/conformance/README.md`: current build is CMake and CTest, `compile_commands.json` exists, and the two `bat` blocks that lack it (the clang-cl test block near line 31 and the checker block near line 38) get `if not exist build\conformance mkdir build\conformance` as their first line, the form the MSVC block at line 23 already uses (tooling-and-docs-2, -5).
- `docs/contracts/cpp-style.md`: the lines that say no compiler code has been written, "Until slice 2 lands" (line 223) and "Both C++ files" (line 297), and the helper name `check_run`, which becomes `Suite::check_problems` (tooling-and-docs-3, modern-cpp-2). `docs/decisions/0008-cpp-coding-standard.md` gets a dated note on its line 7 statement that `corpus_lint` is the one C++ the repository has now.
- `.claude/rules/cpp.md`: the Gate line names the CMake `format-check` and `tidy` targets, with the README commands as the manual fallback (tooling-and-docs-7).
- `tests/CMakeLists.txt`: the comment says `corpus_lint.hpp` (consistency-6).
- `docs/architecture.md` (line 67): link `cpp-style.md` (consistency-7).
- `tests/unit/json_render_test.cpp`: delete the local `parse_document` (line 53 region) and include `parse_document.hpp` (modern-cpp-1).
- `docs/plans/slice-2-cpp-build.progress.md`: a short dated follow-up that marks the library-link forecast obsolete (consistency-5).
- `.editorconfig`: add `[tests/e2e/fixtures/**]` with the same `unset` lines as the conformance fixtures section (build-system-1, tooling-and-docs-4).

Interface: none.
Reuse: `nex_test::parse_document` in `tests/unit/parse_document.hpp`.
Blocked by: steps 1 to 6b (shared files: `cpp-style.md` with steps 1 and 2, `diagnostic-codes.md` with 6a, `json_render_test.cpp` with 5)
Complexity: normal

Check: every file named above is changed and contains no stale phrase: `rg -in "registry for slice 1|check_run|until slice 2 lands|both C\+\+ files" docs/contracts docs/decisions docs/architecture.md tests .claude` is empty (`docs/plans` and `docs/reviews` are dated records and are left out of the search). `ctest`, `format-check` and `tidy` pass on `clang-cl-debug`; `ctest` passes on `gcc-debug`; `corpus_lint` still prints 37 pass, 69 fail and 105 manifest entries.

## Acceptance criteria to step map

- accented path (two criteria): step 1
- `tidy` with tests off: step 2
- validator and schema: step 3
- `corpus_lint` edge cases: step 4
- regression tests: step 5
- ownership and grammar rulings, no corpus conflict: steps 6a and 6b
- `ctest`, `format-check`, `tidy` on `clang-cl-debug`, `ctest` on `gcc-debug`: every step's Check, and the final verify
- final branch review by an Opus medium reviewer: after verify (see below)

## After the steps

Verify (the Check commands at the top, in full), then a final branch review by a fresh agent on
`claude-opus-5-5` at medium effort, given the spec, this plan and the branch diff against `main`.

## Review focus: inputs and failure modes no step test covers yet

- A path with a byte the active code page cannot map: step 1's `native_path` reports NX0001 through the `MB_ERR_INVALID_CHARS` failure. No test covers it: code page 1252 maps every byte, so none can be written on this machine. Accepted.
- A `coverage.txt` symbolic link: step 4's `symlink_status` call treats it as not regular. The existing nested-link tests cover symbolic links in `pass/` and `fail/`; no new fixture. Accepted.
