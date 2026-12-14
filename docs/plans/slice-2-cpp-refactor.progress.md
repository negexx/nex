# Ledger: slice 2 C++ standards refactor and performance pass

Mode: critical (cross-cutting, many invariants, behaviour must not change). Branch `claude/slice-2-cpp-refactor-ddedad`, cut from `ultraflow/slice-2` at 6077c08 (slice 2 is not merged: `main` is at 33a8238, the slice 1 merge). Not pushed, no PR.
Scope: the C++ slice 2 added (`compiler/support`, `tools/nex`, `tests/unit`, `tests/e2e/nex_json_validate.cpp`). Nothing else. The slice 2 ledger rulings and accepted gaps stand and are not reopened.
Harness: outside the repository (scratch directory), old tree = `git archive 6077c08`, new tree = this worktree.

## Baseline (before any change)

clang-cl-debug: configure, build with no warning, ctest 162/162 (CheckCommand.NonRegularFileIsNx0001 skipped on Windows clang-cl, as the slice 2 ledger says).

## Audit against the standards and cpp-style (before any change)

Most of the code already follows cpp-style: `constexpr noexcept` helpers, `string_view` and `span` parameters, `expected`/`optional`/`variant`, `enum class`, designated initializers, defaulted comparisons, `[[nodiscard]]`, RAII only, no raw `new`, no C casts, no macros, no `using namespace` outside a function, one NOLINT pair with a reason. Findings, by standard:

Memory and ownership, no unnecessary copies or allocations
- A1 `tools/nex/check.cpp:258-271` `read_bounded` appends 64 KiB chunks to a `std::string` that is never reserved although `expected_size` is known: the text grows by doubling, so the peak is the file plus a copy during each reallocation. Candidate, measure.
- A2 `tools/nex/check.cpp:259` the chunk is a 64 KiB `std::array` on the stack, and each byte of the file is copied once from the stream buffer to the chunk and once to the string. Candidate (read straight into the string), measure.
- A3 `compiler/support/source_map.cpp:22-30` `line_starts_of` grows by `push_back` with no reserve. Candidate (count first, or reserve), measure.
- A4 `compiler/support/text_render.cpp:332-344` `render_one` returns a `std::string` that `render_text` (`:355`) appends to its own, one extra copy and allocation per diagnostic. `lookup_blocks` (`:202-214`) builds a `std::vector<Block>` with a `std::string` headline per block before printing anything. Candidate, measure.
- A5 `compiler/support/text_render.cpp:228` `pad` builds a string through `std::format("{:{}}", "", count)`; `:304`, `:311`, `:322`, `:327` each build a temporary string through `std::format` before `append_line` copies it again. Candidate (`std::string(count, ' ')`, `std::format_to` into the output), measure.
- A6 `compiler/support/json_render.cpp:96-111` `member` and `position_member` return a `std::string` for every JSON line, `:70` formats an escape through `std::format`, `:198` the document string has no reserved capacity. Candidate, measure.
- A7 `compiler/support/source_map.cpp:110` and `tools/nex/check.cpp:185` copy the path (`replace` copies the path into every revision, `check_text` copies `path` into the map). Small strings, accepted unless a measurement says otherwise.
- A8 `compiler/support/text_render.cpp:241-252` `window_of` counts every cell of the line (`cell_index_of(line, line.size())`) only to learn whether cells follow the window: O(line) per diagnostic where O(span + 240) would do. Hidden cost per diagnostic on a long line. Candidate, measure.

Code quality: no magic numbers, DRY, descriptive names
- B1 `kReplacement` is defined five times: `compiler/support/text_render.cpp:26`, `compiler/support/json_render.cpp:24`, `tests/unit/check_command_test.cpp:43`, `tests/unit/json_render_test.cpp:30`, `tests/unit/text_render_test.cpp:27`. One definition belongs in `utf8.hpp` next to `kByteOrderMark`.
- B2 `tools/nex/check.cpp:259` `64UZ * 1024UZ` is an unnamed number.
- B3 `compiler/support/text_render.cpp:77-90` and `compiler/support/json_render.cpp:69` use code point and control byte numbers in expressions (`0x09`, `0x20`, `0x7F`, `0x9F`, the bidi ranges). They have names only in comments. The bidi table and the C0, DEL, C1 ranges get named constants and predicates.
- B4 `compiler/support/utf8.hpp:24-68` the RFC 3629 table (lead byte ranges `C2..DF`, `E0..EF`, `F0..F4`, second byte limits) is literal. Rulings below.
- B5 `tests/unit/json_render_test.cpp:89-91` and `tests/e2e/nex_json_validate.cpp:50-51` copy a whole file through an `std::ostringstream` and again through `.str()` before parsing. The JSON library parses an `std::istream` directly: fewer copies, fewer includes.
- B6 `tests/unit/check_command_test.cpp:108` and `tests/unit/json_render_test.cpp:50` define the same `parse_document`. Two lines, two files: left alone (a shared test header would be an abstraction two call sites do not need).
- B7 `tests/unit/text_render_test.cpp:31-47` `replacements` and `repeated` are hand-written loops that build a string by `+=`.

Modern C++ (11 to 23)
- C1 `tools/nex/main.cpp:41-44` builds the argument vector with a loop and `emplace_back`; `std::ranges::to` does it in one expression (cpp-style, Algorithms row).
- C2 `tools/nex/check.cpp:177` `std::get<std::error_code>(text.error())` after two `get_if` and `holds_alternative` probes; the third alternative can be tested with `std::get_if` like the others.
- C3 `compiler/support/source_map.cpp:24-28` `line_starts_of` is a loop over `views::enumerate` with a cast; the shape depends on A3.
- C4 No `[[likely]]`, no `std::pmr` in project code (`tests/unit/std_features_test.cpp` uses `std::pmr` to check the standard library, not as project code).

Architecture
- D1 No global mutable state, no inheritance except the test and validator error handlers (a library interface), no singleton. `SourceMap::Slot` is a one-member struct around a `std::vector<std::unique_ptr<SourceFile>>`, kept because `slots_` needs a named element and the member documents which revision is current.
- D2 `bool` flag parameters: `append_line(..., bool comma)` in `json_render.cpp:27,142,159,184` and `bool keep_tab` in `text_render.cpp:95,255`. Readable at the call sites because every call has one literal and a name in the comment. Left alone.

Not violations, kept: `errno` in `tools/nex/check.cpp:129-141,261,280` (the only way to get the reason of a failed `ifstream`, needed by an accepted ruling), the two NOLINT lines in `stdio_mode_windows.cpp` (ledger ruling), `std::fputs` in a test destructor's catch block (cannot throw).

### Independent audit review (Sonnet reviewer, wrote its own list first; full list in the session notes)

Added to the audit, each to be checked with a measurement or a test before it is changed:
- E1 Cost per diagnostic is proportional to the line length: `resolve` calls `locate` twice (`source_map.cpp:83`, `cell_index_of` from the line start each time), `line_start_of` (`text_render.cpp:146-150`) scans back with `rfind`, `window_of` (`:241-252`) counts every cell of the line and walks to the span's cell again (`span_cell` equals `begin.column - 1`) and `cell_offset` walks a third time. The reviewer measured, on g++ -O2 and a 1,000,000-byte line, `render_text` at 2.3 ms, 220 ms and 2,199 ms for 1, 100 and 1,000 diagnostics. `nex check` emits at most one diagnostic today, so no user reaches it yet. Without a cell index a span far to the right still needs one prefix walk (UTF-8 cells have variable width), so the honest target is one prefix pass instead of about four, not O(span + 240). This corrects A8.
- E2 `tools/nex/check.cpp:184-185` builds the source map and its line table for every valid file although nothing is rendered when there is no diagnostic. Candidate: add to the map only on the diagnostic path, keeping the `fits_in_offsets` test. Saves a full pass and 4 bytes per line on every successful run.
- E3 `too_large_diagnostic` (`check.cpp:304`, `check.hpp:41`) and `registered_codes` / `kRegistered` with its literal `3` (`diagnostic.hpp:86-92`) are called only by tests. Public API of slice 2, used by the golden tests: kept (removing them is a behaviour and API change outside a refactor), the literal `3` becomes CTAD if the change is free.
- E4 `std::format` inside the catch handlers (`main.cpp:62`, `nex_json_validate.cpp:93`) can throw again on `bad_alloc` and end in `std::terminate` instead of exit 70. Candidate: two `report` calls with no allocation. Judgement, decided with the change.
- E5 `main.cpp:26-34` uses C stdio on purpose (byte-exact output, `std::print` transcodes on a console); the comment says why the indicator is checked but not why `std::print` is not used. Add one sentence.
- E6 Tests: `malformed_at` (`text_render_test.cpp:63`) exists but 17 tests spell the whole `Diagnostic`; `replacements` (`:30`) duplicates `repeated` (`:39`); three copies of the validator setup in `json_render_test.cpp:521-558`; hand index loops (`json_render_test.cpp:126,479,490`); `at()` is defined in both `diagnostic_test.cpp` and `source_map_test.cpp`; unnamed exit codes 1 and 2 in `nex_json_validate.cpp:72,81,91,94`; `64 * 1024` repeated in `check_command_test.cpp:464,521`.
- E7 `std::unexpected(std::string{"..."})` wrappers in `parse_request` (`check.cpp:56,66,69,75,81`); `std::unexpected("...")` converts. `DiagnosticCode::parse` could use `std::from_chars` (constexpr in C++23; g++ proved it, `cl` and `clang-cl` not verified).
- E8 `use_binary_mode` also ignores SIGPIPE on POSIX; the header says so, the name does not. Public signature of slice 2, left alone.

Corrections to this audit: `json_render_test.cpp:90-92` and `nex_json_validate.cpp:50-52` (B5), `parse_document` is at `json_render_test.cpp:52` (B6); A2 (read straight into the string) must keep the pinned "at most one chunk beyond the limit" behaviour (`check_command_test.cpp:520-534`) and `resize_and_overwrite` is not on the cpp-style verified list, so only the reserve (A1) is safe by default; A5 and A6 overstate `format_to`, because `append_line` trims trailing blanks so a line must be complete first (only `pad` is a clear win, the rest needs a measurement); C2 leaves a non-exhaustive chain, so it is judgement, and `std::get` cannot throw there; the `errno` resets are also at `check.cpp:147,221`.

Already optimal, a cleanup would make it worse: `add` and `replace` take the string by value and move it, so text is never copied; `SourceFile` is immovable inside a `unique_ptr`, which keeps the addresses of the views stable; `window_cells` reserves and the carets and padding are bounded by the 240-cell window; `utf8_sequence_size` takes the ASCII path first; the 64 KiB chunk loop keeps the one-chunk bound.

## Conflicts between the stated standards and cpp-style or ADR 0008

- "No magic numbers" against cpp-style's table of disabled checks: `readability-magic-numbers` is off because "a named constant for each would hurt a three-line predicate", and "tests and tables are literal by nature". This is a tool setting, not a rule that forbids names, so the stricter reading wins and costs no conflict: numbers that mean something get a name (B2, B3); the RFC 3629 table in `utf8_sequence_size` (B4) and test data stay literal, with the RFC rule beside each number as now. Reported to the user in the final summary. No document is edited.
- Nothing else in the standards contradicts cpp-style or ADR 0008 (checked: language level, `std::format`/`std::print` list, `[[nodiscard]]` exemptions, enum size, pmr, `reinterpret_cast`).

## Rulings

- Rulings of the slice 2 ledger (UTF-8 and cell rules, columns, sanitised text, the 80 and 240 cell window, exit codes 0, 1, 2, 70, the single NOLINT pair in `stdio_mode_windows.cpp`, the Windows ANSI path limit, usage errors echoing the raw argument, libc++ hardening deferred) were not reopened. No behaviour changed; the differential harness is the proof (below).
- The audit's B1 (five `kReplacement`), B2/B3 (unnamed numbers), B5/B6/B7 and E6 (test duplication), C1 (`ranges::to`), E4 (catch handlers), E5 (comment on C stdio), E7 (`unexpected("...")`) were done. B4 (the RFC 3629 table), D1/D2 (bool flag parameters), E3 (test-only API kept), E8 (`use_binary_mode` name) were left, as decided in the audit. E7's `from_chars` parse of `DiagnosticCode` was skipped: the function is in `diagnostic.hpp`, outside the files named for this task, and the 2+4 length check, the prefix check and the consumed check would remain, so it would not be simpler.
- The audit statement that `nex_json_validate.cpp` has unnamed exit codes 72, 81, 91, 94 was wrong: those were line numbers; the file returns 0, 1 and 2. They are now an `enum class ExitStatus`.
- A2 (the `find` loop) is kept on clang-cl numbers alone, because after A1 it only runs on the diagnostic path of `nex check`, and a library user who adds large files to a `SourceMap` gets the full gain. It is re-measured on MSVC and g++ in the final table.
- The reviewer's one major finding, accepted as a known gap and recorded here: the `fits_in_offsets(text->size())` half of the early return in `check_text` has no test, because only a text of 4 GiB or more reaches it and there is no seam. It was equally untested before the change (the old path was `SourceMap::add` failing for the same reason). The condition is the same predicate `add` uses, so the NX0002 branch below it is unchanged.
- `line_offset` in `text_render.cpp` takes a line's start as the pointer difference of the `line_text` view and the `text` view of the same snapshot. The alternative, a `SourceFile` accessor for a line's start, changes a public API for a few percent, so it was not done; the precondition is stated in the comment.
- A ring buffer for the 80 cells before the span (about 18 percent faster on a 5 MB line) needs an indexed `std::array` access that `cppcoreguidelines-pro-bounds-constant-array-index` rejects; no suppression was added, the trailing-cursor version is kept.
- The headline-string and block-vector removal in the text renderer cut allocations 4 times but was 8 to 10 percent slower on rich output (reproduced four times, cause not found), so it was dropped.
- `kFirstPrintableAscii` exists in `json_render.cpp` (as `char`) and in `text_render.cpp` (as `std::uint32_t`): two types for one number in two private scopes; sharing it through `utf8.hpp` would put a renderer concern in the UTF-8 header. Left.
- `kReadChunkSize` exists in `check.cpp` and in `check_command_test.cpp`: the test pins the documented 64 KiB bound on purpose and should fail if the tool's chunk changes.
- cpp-style says "from slice 3 on" and "until slice 2 lands" in places; the prose is stale. Docs are out of scope, so it is only reported.

## Measured results

### Baseline (OLD = 6077c08, Release, hardening macros on; harness outside the repo)

Machine: AMD Ryzen 5 5600 (6 cores, 12 threads), 15.9 GiB RAM, Windows 11 (10.0.26300). Compilers: clang-cl 23.1.7, MSVC cl 19.51, MinGW g++ 15.2. Each scenario is its own process, 9 runs (3 for the capped single-long-line scenarios); median shown, then spread = (max - min) / median; peak working set (WS) in MiB of the process. Command: `python <scratch>\harness\bench.py --label baseline[-msvc|-gcc] --tree old --compiler clangcl|msvc|gcc --runs 9`. Raw runs of every scenario and the allocation counts (calls, bytes, live high-water) are kept in the scratch results folder.

| scenario | clang-cl | MSVC | g++ |
|---|---|---|---|
| `nex check` 1 MB valid | 36.4 ms ±9.9% | 37.4 ms ±27% | 34.4 ms ±15% |
| `nex check` 100 MB valid | 265 ms ±5.1%, WS 171 | 306 ms ±2.0%, WS 171 | 176 ms ±5.9%, WS 134 |
| `nex check` 1000 MiB valid | 2.43 s ±8.0%, WS 1877 | 2.86 s ±1.7%, WS 1877 | 1.40 s ±2.9%, WS 1070 |
| `nex check --json` 1000 MiB, bad byte at the end | 2.42 s ±2.8%, WS 1877 | 2.87 s ±9.1% | 1.39 s ±3.0% |
| `read_bounded` 1000 MiB (in process) | 1.30 s ±2.1%, WS 1877 | 1.28 s ±2.6% | 479 ms ±2.6%, WS 1030 |
| `SourceMap::add` 100 MB / 1000 MB | 56.8 ms / 561 ms | 56.4 ms / 559 ms | 34.3 ms / 339 ms |
| `SourceMap::add`, 10 M short lines | 96.7 ms | 100.6 ms | 83.3 ms |
| `render_text` 1,000 diagnostics, plain | 3.00 ms ±3.8% | 3.76 ms | 2.56 ms |
| `render_text` 100,000 plain / rich | 275 ms / 729 ms | 361 ms / 929 ms | 244 ms / 602 ms |
| `render_json` 100,000 plain / rich | 141 ms / 371 ms | 190 ms / 500 ms | 151 ms / 374 ms |
| `render_text`, one diagnostic on a 1 MB line, per diagnostic | 13.0 ms | 27.8 ms | 11.8 ms |
| `render_json`, same | 3.68 ms | 7.06 ms | 3.85 ms |
| 5 MB single line, `render_text` span at the end | 21.0 ms | 45.3 ms | 19.9 ms |
| 5 MB single line, `render_json` span at the end | 7.39 ms | 14.1 ms | 7.72 ms |
| `locate` over 10 M lines | 320 ms ±6.0% | 299 ms ±28% | 226 ms |
| `line_text` over 10 M lines | 41.3 ms | 140.8 ms ±13% | 52.3 ms |

Findings that drive the work:
- The peak working set of `nex check` is about 1.9 times the file with MSVC STL (1877 MiB for a 1000 MiB file) and about 1.07 times with libstdc++, because the text string grows by appending 64 KiB chunks.
- 23 percent of `nex check` is a source map and line index that nothing uses when the file is valid (`add` is 561 ms of 2.43 s on clang-cl).
- The 100,000-diagnostic render allocates 2.06 M blocks and 360 MiB for the plain case (about 20 allocations per diagnostic), 5.2 M and 906 MiB for the rich case.
- One diagnostic on a long line costs time proportional to the line, and the 1,000-diagnostic render is a thousand times that.
- Type sizes (bytes): Diagnostic 144, Span 16, Location 40, ResolvedSpan 56, LineColumn 16, FileId 8, RelatedLocation 48, SourceFile 96, SourceMap 24. Nothing padded wastefully enough to matter.

After-change numbers are added per change below.

### Change A1: reserve in `read_bounded`, no source map for a valid file (`tools/nex/check.cpp`)

Code cost: +1 named constant, +1 `reserve` line, +4 lines (early return and its comment) in `check_text`; four tests added that pin the old behaviour first (all passed on the old code). Differential quick run, OLD vs NEW, clang-cl Release, seeds 1 to 5: 0 differences in 100.5 M cases. Command per compiler: `bench.py --label after-A1-<compiler> --tree new --compiler <compiler> --runs 9 --only nex- --only readbounded --only checkstream`. Medians of 9, spread in brackets, peak working set in MiB.

| scenario | clang-cl before | clang-cl after | MSVC before | MSVC after | g++ before | g++ after |
|---|---|---|---|---|---|---|
| `nex check` 100 MB valid | 265 ms (5.1%) WS 171 | 172 ms (1.9%) WS 105 | 306 ms (2.0%) WS 171 | 190 ms (1.2%) WS 105 | 176 ms (5.9%) WS 134 | 119 ms (1.3%) WS 105 |
| `nex check` 1000 MiB valid | 2.43 s (8.0%) WS 1877 | 1.44 s (7.2%) WS 1005 | 2.86 s (1.7%) WS 1877 | 1.63 s (5.2%) WS 1005 | 1.40 s (2.9%) WS 1070 | 885 ms (4.4%) WS 1005 |
| `nex check` 1000 MiB bad byte at end | 2.42 s (1.6%) WS 1877 | 1.74 s (3.4%) WS 1097 | 2.85 s (1.9%) WS 1877 | 2.16 s (0.5%) WS 1097 | 1.40 s (2.0%) WS 1070 | 1.23 s (1.4%) WS 1070 |
| `read_bounded` 1000 MiB | 1.30 s (2.1%) WS 1877 | 824 ms (2.4%) WS 1005 | 1.28 s (2.6%) WS 1877 | 825 ms (3.2%) WS 1005 | 479 ms (2.6%) WS 1030 | 313 ms (5.1%) WS 1005 |
| `nex check` 1 MB valid | 36.4 ms (9.9%) | 35.6 ms (12.7%) | 37.4 ms (27%) | 33.5 ms (66%) | 34.4 ms (15%) | 34.3 ms (178%) |

Every change at 100 MB and above is many times the noise; the 1 MB case is process start and is within noise on all three. Peak memory of a valid 1000 MiB file drops from 1.88 to 1.00 GiB (MSVC STL). Kept.

### Change A2: `line_starts_of` finds the LFs with `string_view::find` (`compiler/support/source_map.cpp`)

Code cost: the 4-line `views::enumerate` loop becomes a 4-line `find` loop, and `<ranges>` is no longer included. Three tests added (only-LF texts, lone CRs, 5000 mixed lines checked against an independent expectation); all passed on the old code first. Differential quick, OLD vs NEW, seeds 1 to 5: 0 differences. clang-cl Release, 9 runs (`--label A2find-clangcl`):

| scenario | before (old, or A1 for `nex-`) | after |
|---|---|---|
| `SourceMap::add` 1 MB | 0.604 ms (26.8%) | 0.198 ms (34.8%) |
| `SourceMap::add` 100 MB | 56.8 ms (1.9%) | 16.1 ms (0.8%) |
| `SourceMap::add` 1000 MB | 561 ms (0.7%) | 154 ms (0.6%) |
| `SourceMap::add`, 10 M short lines | 96.7 ms (0.4%) | 57.3 ms (0.8%) |
| `nex check` 1000 MiB, bad byte at the end | 1.74 s (3.4%) | 1.56 s (3.7%) |
| `nex check` 100 MB, bad byte at the end | 207 ms (6.4%) | 188 ms (2.3%) |
| `locate`, `line_text` lookups | unchanged, within noise | |

Rejected variant of A2: the same loop with the vector reserved from `ranges::count(text, '\n') + 1`. Faster only on the 10 M short-line case (50.3 ms against 57.3 ms) and slower on every realistic size: `add` of 100 MB 17.7 ms (7.8%) against 16.1 ms, 1000 MB 172 ms (2.6%) against 154 ms, because the counting pass costs more than the growth it saves. Not kept.

### Experiment A3: `first_invalid_utf8` left as it is (`compiler/support/utf8.hpp` unchanged)

Baseline on 1000 MiB of realistic text (a multi-byte character about every 25 bytes), median of 9: clang-cl 531 ms mixed and 234 ms pure ASCII, MSVC 926 / 682 ms, g++ 535 / 229 ms. It is about 40 percent of `nex check` on a valid file after A1 and A2. Variants measured on clang-cl, 1000 MiB mixed / ASCII: (V1) a tight ASCII-skip loop 547 / 229 ms; (V2) an 8-byte word test through `std::bit_cast` of a `std::array<char, 8>` 697 / 52 ms; (V2b) V2 plus a byte-skip loop 596 / 52 ms; (V3) a length-or-zero helper in place of `optional` 547 / 229 ms. None wins on mixed text, which is the realistic case: V1 and V3 are 3 percent slower, V2 is 31 percent slower on mixed text and 4.5 times faster on pure ASCII. The cost on mixed text is about 7 ns per multi-byte character (branch mispredictions at each transition and lead-byte class), which a word test makes worse. A faster scan would need a lead-byte table or SIMD, which this task excludes. The rule was: keep only a change that wins on all three compilers; none was kept, and MSVC and g++ were not run for variants that already lost on clang-cl. Only a test was added, pinning the function at ASCII runs of 0 to 20 bytes followed by each class of tail, at runtime and at compile time; it passed on the old code. This is a case of "already near the best that plain code gives; a cleanup would make it worse".
### Changes B, B2, C: text and JSON renderers append in place, named constants, `main.cpp` and validator tidy-ups

Code cost: `text_render.cpp` and `json_render.cpp` each replace a family of string-returning helpers (`pad`, `append_line`, `sanitised`, `render_one`; `member`, `position_member`) by helpers that append to the output (`end_line`, `append_gutter`, `append_sanitised`, `append_diagnostic`; `append_member`, `append_position`). The window search in `window_of` is one prefix walk with a trailing cursor. Eleven code point constants and `kIndentWidth`, `kDiagnosticBytes` are named. C is naming only (`unexpected("...")`, `views::drop(1) | ranges::to`, three-piece writes in the catch handlers, `enum class ExitStatus`). Tests added first and green on the old code: 12 text golden tests, 1 JSON golden test. Differential, OLD vs NEW, reported 0 differences after each batch.

### Final matrix: OLD (6077c08) against the final tree, Release, 9 runs per scenario

Machine: AMD Ryzen 5 5600 (6 cores, 12 threads), 15.9 GiB RAM, Windows 11 10.0.26300. Compilers: clang-cl 23.1.7, MSVC 19.51, MinGW g++ 15.2. Flags: the presets' own Release flags, including `_MSVC_STL_HARDENING=1` (cl, clang-cl) and `_GLIBCXX_ASSERTIONS` (g++). Commands: `bench.py --label baseline[-msvc|-gcc] --tree old --compiler <c> --runs 9` before, `bench.py --label after-final-<c> --tree new --compiler <c> --runs 9` after (nothing else running), `bench.py --compare <baseline label> after-final-<c> --compiler <c>`. "Within noise" means the change is no larger than the larger of the two run spreads. Full tables: `results/cmp-clangcl.txt`, `cmp-msvc.txt`, `cmp-gcc.txt` in the scratch directory (not in the repository). Medians; allocations are the harness's counted heap calls and bytes of the operation.

| scenario | clang-cl before / after | MSVC before / after | g++ before / after |
|---|---|---|---|
| `nex check` 100 MB valid, text | 265 / 174 ms | 306 / 192 ms | 176 / 121 ms |
| `nex check` 1000 MiB valid, text | 2.43 / 1.40 s | 2.86 / 1.60 s | 1.40 / 0.878 s |
| `nex check` 1000 MiB bad byte at end | 2.42 / 1.55 s | 2.85 / 1.76 s | 1.40 / 1.14 s |
| `nex check` 1 MB (process start) | within noise | within noise | within noise |
| `read_bounded` 1000 MiB | 1.30 / 0.825 s | 1.28 / 0.832 s | 479 / 308 ms |
| `SourceMap::add` 100 MB | 56.8 / 16.4 ms | 56.4 / 16.3 ms | 34.3 / 27.7 ms |
| `SourceMap::add` 1000 MB | 561 / 154 ms | 559 / 155 ms | 339 / 273 ms |
| `SourceMap::add` 10 M short lines | 96.7 / 58.4 ms | 100.6 / 59.0 ms | 83.3 / 99.5 ms (+19%, spread 1.6%) |
| `render_text` 1000 diagnostics, plain / rich | 3.00 / 1.84 ms, 7.66 / 4.23 ms | 3.76 / 2.56 ms, 9.56 / 6.02 ms | 2.56 / 1.81 ms, 6.30 / 3.95 ms |
| `render_text` 100000 plain / rich | 275 / 169 ms, 729 / 394 ms | 361 / 242 ms, 929 / 579 ms | 244 / 161 ms, 602 / 373 ms |
| `render_json` 100000 plain / rich | 141 / 96.5 ms, 371 / 273 ms | 190 / 148 ms, 500 / 400 ms | 151 / 131 ms, 374 / 347 ms |
| one diagnostic, 5 MB line, text, span at start | 4.88 ms / 3 us | 10.4 ms / 5 us | 3.67 ms / 3 us |
| same, span in the middle / at the end | 12.9 / 7.3 ms, 21.0 / 15.2 ms | 27.8 / 18.3 ms, 45.3 / 36.7 ms | 11.8 / 7.6 ms, 19.9 / 15.2 ms |
| one diagnostic, 5 MB line, JSON | 3.69 / 3.34 ms (mid), 7.39 / 7.38 ms (end, within noise) | within noise | within noise |
| `locate`, `line_text` lookups | within noise | within noise (two rows +0.4% and +0.8%, spread under 1%) | within noise (+0.7% on one row, spread 0.2%) |

Allocations (all three compilers move the same way, clang-cl numbers): `render_text` 100000 plain 80.5% fewer calls and 30.9% fewer bytes, rich 82.6% and 35.4%; `render_json` 100000 plain 100% fewer calls (one allocation for the whole output), 77.2% fewer bytes; `check_stream` of a valid 1000 MiB text 98.6% fewer calls and 77.3% fewer bytes; `read_bounded` 1000 MiB 96% fewer calls.

Peak working set: a valid 1000 MiB file drops from 1877 to 1005 MiB (clang-cl, MSVC; -46.5%), g++ from 1070 to 1005 MiB; 100 MB from 171 to 105 MiB.

Regressions the matrix shows, reported as they are:
- **g++, `SourceMap::add` of 10 M short lines: 83.3 to 99.5 ms (+19.4%, spread 1.6%).** The `find` loop of A2 pays one `memchr` call per line, which loses to the old byte loop on lines of a few bytes with libstdc++. The same change is 19% faster at 100 MB and 1000 MB of ordinary lines on g++ (34.3 to 27.7 ms, 339 to 273 ms) and 70% faster on clang-cl and MSVC at every size, so it is kept; only g++ with a file of ten million tiny lines gets slower. No variant that wins on both was found (the `reserve` variant is slower at realistic sizes).
- **Peak working set of `render_text` with 100000 diagnostics: +10.2% (plain) and +8.3% to +8.9% (rich) on clang-cl and MSVC, +21.5% on g++ for rich; `render_json` rich +16.3% on g++.** About 6 MB on a 60 MB process; the total bytes allocated fall 25 to 35% and the time 33 to 46%. The cause was not isolated (the output string is the same size; the growth steps of the one big string land differently without the many short-lived temporaries of the old code). Not changed: making the renderer reserve from an estimate would be a guess without a measurement of its own, and no limit in the spec bounds this. A user with 100000 diagnostics in one render is the only case; one diagnostic per render is unaffected.
- `render_text` 100000 diagnostics on a 1 MB line: bytes allocated +35.5% (clang-cl), +15.6% (MSVC), +3.5% (g++), calls -65 to -70%, time -33 to -43%.

### Differential, final tree (harness outside the repository; OLD = `git archive 6077c08`)

The harness runs both trees on the same generated inputs and compares byte for byte: the real `nex.exe` (stdout, stderr, exit code), `render_text`, `render_json`, `SourceMap` lookups (`locate`, `line_text`, `line_count`), `window_cells`, `first_invalid_utf8`, `check_stream` and the public API surface. Seeds 1 to 5.

| run | cases | differences |
|---|---|---|
| clang-cl Release, full: check 12,817; render 2,466,792; lookup 94,493,850; cells 20,011,081; firstinvalid 173,688,245; checkstream 460,817; api 22,800 | 291,155,402 | 0 |
| quick: clang-cl Debug, MSVC Debug, MSVC Release, g++ Debug, g++ Release (each: check 1,611; render 1,987,982; lookup 5,844,270; cells 2,281,165; firstinvalid 90,280,245; checkstream 89,524; api 22,800) | about 100.5 M each | 0 |

Exit codes seen in the old binary: 0, 1, 2 and 70 (all four). The "not a regular file" branch is not reachable on Windows (the harness's probe family of paths never produced that message in the old or the new binary), so it is compared only by the unit test, which is skipped here.
Self-test of the harness: 38 deliberately broken variants of the new tree (one per behaviour: window edges, cell widths, columns, escapes, exit codes, bound, NX0101 offset and so on); all 38 were caught, none equivalent.

### Gate on the final tree

All six presets (clang-cl, MSVC, g++, Debug and Release): configure, build with warnings as errors and no warning, `ctest` 183 of 183 pass (the count was 162; 21 tests added, none deleted or weakened; `CheckCommand.NonRegularFileIsNx0001` is skipped on Windows, as before), `format-check` clean. `tidy` at 23.1.7 on the four clang-cl and MSVC presets: all 17 files, no diagnostic. No NOLINT, pragma, flag or `.clang-tidy` change was added.

### Review per standard (final diff, independent reviewer plus my own pass)

- Modern C++23, `constexpr`, `enum class`, `optional`/`expected`, `[[nodiscard]]`, const correctness: new helpers are `constexpr` where pure, `ExitStatus` is an `enum class` through `std::to_underlying`, `main.cpp` arguments are a `const std::vector<std::string_view>` from `views::drop` and `ranges::to`. Finding: none open.
- RAII, Rule of Zero, no `new`/`delete`/`malloc`/`free`, no `reinterpret_cast`, no C casts, no globals: none introduced; the only `static_cast`s are the existing, checked narrowing to `uint32_t` after a `fits_in_offsets` or window bound. Finding: none.
- Value semantics, `span` and `string_view` for read-only parameters: unchanged or improved; appenders take `std::string&` as the single out parameter by design (an in-place append is the reason for the speed-up). Finding: one deliberate out-parameter family, documented above.
- No magic numbers: eleven code points, indent width, diagnostic size estimate and chunk size named. Left literal on purpose: the RFC 3629 table in `utf8_sequence_size`, test data. Finding: the weak conflict with cpp-style (reported to the user).
- DRY: five copies of the replacement character, three test helpers (`parse_document`, `line_column`, `malformed_at`) and three repeated sizes folded. Left duplicated, with a reason: `kFirstPrintableAscii` in two private scopes, `kReadChunkSize` in the test.
- KISS, YAGNI, no speculative abstraction: no new class, flag or option. Rejected for cost: ring buffer, block-vector removal, `reserve` in A2, the word-at-a-time UTF-8 scan.
- Comments: one misleading comment removed (`end_line`), comments for the precondition of `line_offset`, for C stdio in `write_bytes`, for the written-in-pieces catch handlers. No commented-out code.
- cpp-style idiom table: `views::repeat` and `views::join` are not on cpp-style's verified list; they compile and pass on all three compilers.
- Behaviour: differential 0 differences (above).

### Not verified, and not claimed

- Linux is not verified. `stdio_mode_posix.cpp` is not built or run here (nothing on this machine builds it).
- The `ferror` path of the final write has no test (as before).
- The e2e script was checked on CMake 3.29.6, not a 3.28.
- The "not a regular file" branch of `check` cannot be reached on Windows; its unit test is skipped.
- The `fits_in_offsets` branch for a text of 4 GiB or more cannot be tested here.
- `gate.ps1` did not capture the exit code of each preset; the result rests on the logs (no `warning:`, `error:` or `FAILED` line in any, ctest summary lines 183 of 183).
- Tidy was not run on the two g++ presets (it reads the clang-cl or MSVC compile database by design).
- Benchmarks are one machine, one session, nothing else running; spreads above are from the same 9 runs.

## Merge with the Codex refactor (`ultraflow/slice-2-refactor`, tip 0e724bf)

Both refactors start at 6077c08 and rewrite the same files, so they cannot both land as they are. This branch (`claude/slice-2-refactor-merged`) is Codex's tip with the parts of the work above that Codex does not have, ported on top. Its own ledger is `docs/plans/slice-2-refactor.progress.md`.

Why Codex is the base. A paired run, old against each refactor, three rounds each with the trees rotated, clang-cl Release, showed (medians; the three rounds agree within about 1 percent):

| scenario | old | this ledger's first refactor | Codex |
|---|---|---|---|
| `render_text` 100000 plain | 282 ms | 168 ms | 137 ms |
| `render_text` 100000 rich | 737 ms | 397 ms | 342 ms |
| `locate` on a 5 MB line | 1.69 ms | 1.70 ms | 1.5 us |
| one diagnostic mid-line on a 5 MB line, text | 11.6 ms | 7.3 ms | 7.5 us |
| `SourceMap::add` 1000 MB | 346 ms | 154 ms | 178 ms |
| `SourceMap::add` of a 5 MB line | 1.14 ms | 0.08 ms | 3.9 ms |
| `nex check` 1000 MiB valid | 2.35 s | 1.37 s | 1.37 s |

Codex's sparse column index (a checkpoint every 4096 bytes of a long line) and its bounded snippet window make the lookups on a long line logarithmic. In exchange adding a file with a long line costs more. A probe (scratch, 728 texts, 646,560 `locate` calls around the checkpoints, with BOM, CRLF and 2, 3 and 4 byte characters) gave a hash identical to the old code.

Ported from the first refactor: `std::unexpected("...")`, named code points in `text_render.cpp`, named constants and the output `reserve` in `json_render.cpp` (peak working set of 100000 plain diagnostics 81 to 61 MiB in the first refactor), the `main.cpp` catch handler written in pieces and the validator's direct stream parse and `enum class` exit status, and the tests: 12 text, 1 JSON, 3 source map, 4 `check_command`, 1 `utf8` (plus one that pins the bytes of `kReplacementCharacter`, so the tests use the production constant instead of three copies), and the two shared test headers.

Not ported, measured (clang-cl Release, 9 runs): replacing Codex's line index, which counts the LFs, reserves exactly and then searches, by a plain `find` loop (alone, and with the long-line detection in the same pass). `SourceMap::add` of ten million short lines 77.0 to 64.8 ms (61.4 ms fused), 100 MB and 1000 MB within noise (spreads 3.5 to 27.8 percent), peak working set of the ten million lines 119 to 143 MiB, allocations 10 times more. Not kept: it wins only on tiny lines and costs memory.

Review of the merge diff by an independent reviewer: three missing includes in the tests (`<vector>`, `<algorithm>`, `<sstream>`, which `tidy` also reported on the first gate), a duplicate U+FFFD constant in the tests, one comment and one test name. All fixed.

### Merged tree against its parents (clang-cl Release, 9 runs per scenario, 2 rounds with the three trees rotated; median of the two round medians; the spread of the 9 runs inside one round is up to 20 percent for `render_text` plain and under 10 percent for most other rows, so differences under about 10 percent are not claimed)

Command per tree and round: `bench.py --label pair2-<tree>-r<round> --tree <tree> --compiler clangcl --runs 9 --only <the scenarios below>`; old is `git archive 6077c08`, merged is this branch at 932d84e, Codex is its tip 0e724bf.

| scenario | old | merged | Codex | merged vs Codex | peak working set old / merged / Codex (MiB) |
|---|---|---|---|---|---|
| `nex check` 1000 MiB valid | 2398 ms | 1423 ms | 1430 ms | -0.5% | 1877 / 1005 / 1005 |
| `nex check` 1000 MiB bad byte at the end | 2404 ms | 1602 ms | 1610 ms | -0.4% | 1877 / 1066 / 1066 |
| `SourceMap::add` 1000 MB | 355 ms | 184 ms | 182 ms | +0.7% | 1097 / 1066 / 1066 |
| `SourceMap::add` 10 M short lines | 85.6 ms | 78.4 ms | 78.0 ms | +0.5% | 143 / 119 / 119 |
| `SourceMap::add` of a 5 MB line | 1.14 ms | 3.92 ms | 4.01 ms | -2.4% | 10 / 10 / 10 |
| `render_text` 100000 plain | 286 ms | 136 ms | 144 ms | -5.9% | 57 / 62 / 62 |
| `render_text` 100000 rich | 749 ms | 331 ms | 354 ms | -6.7% | 122 / 133 / 133 |
| `render_json` 100000 plain | 151 ms | 84.4 ms | 99.3 ms | -15.0% | 81 / 61 / 81 |
| `render_json` 100000 rich | 387 ms | 254 ms | 272 ms | -6.7% | 241 / 211 / 241 |
| one diagnostic mid-line on a 5 MB line, text | 11.8 ms | 7.6 us | 7.6 us | +0.1% | 10 / 10 / 10 |
| one diagnostic mid-line on a 5 MB line, JSON | 3.40 ms | 5.2 us | 5.6 us | -6.4% | 10 / 10 / 10 |
| `locate` on a 5 MB line | 1.70 ms | 1.54 us | 1.55 us | -0.2% | 24 / 24 / 24 |

The merge keeps everything Codex measured: equal within 1 percent where the merge changed nothing. The one difference beyond the spread is `render_json`, 15 percent faster on 100000 plain diagnostics (rounds 84.0 and 84.8 ms against 101.5 and 97.1 ms) with 25 percent less peak memory, which is the up-front `reserve`. The 6 to 7 percent in `render_text` is inside the run-to-run spread, and the only change to `text_render.cpp` is the named constants, so it is not claimed. Costs that remain, both inherited from Codex: adding a 5 MB line takes 3.9 ms against 1.1 ms (the column index), and the peak working set of `render_text` with 100000 diagnostics is 62 MiB against 57.

### Verification of the merged tree (932d84e)

- Six presets (clang-cl, MSVC, g++, Debug and Release): build with warnings as errors, no warning; `ctest` 196 of 196 (one skip on Windows); `format-check` clean; `tidy` at 23.1.7 on the four clang-cl and MSVC presets, 17 of 17 files, no diagnostic. The first run of this gate found three missing includes in the merged tests, which are fixed in this commit.
- Differential, old (6077c08) against this tree, harness outside the repository: full run on clang-cl Release, seeds 1 to 5, 0 differences in 291,155,402 cases (check 12,817; render 2,466,792; lookup 94,493,850; cells 20,011,081; firstinvalid 173,688,245; checkstream 460,817; api 22,800). Quick runs (about 100 M cases) on clang-cl Debug, MSVC Release and g++ Release: 0 differences each. MSVC Debug and g++ Debug were not run: they repeat the same sources under other code generation and were stopped on purpose.
- Still not verified: Linux and `stdio_mode_posix.cpp` (not built here), the `ferror` path of the final write, the e2e script on a real CMake 3.28 (checked on 3.29.6), the unreachable "not a regular file" branch on Windows, the 4 GiB branch of `fits_in_offsets`, and benchmarks on MSVC and g++ for the merged tree (only clang-cl was measured for it).
