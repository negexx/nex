# Slice 2 C++ refactor

Standard workflow, high complexity. Base `ultraflow/slice-2` at `6077c08`, since main at
`33a8238` had merged only slice 1. No conflict found between the requested rules, cpp-style
and ADR 0008. Preserve all prior ledger decisions and accepted gaps.

## Audit before changes

Line numbers refer to the base. The following are review findings, including unnecessary work
under the ownership and simplicity rules. Timing and layout candidates still require measurement.

* `tools/nex/check.cpp:47,83,185` copies the argument into Request and again into the map.
  Lines 182–195 index even valid files for an empty diagnostic list. Lines 258–270 grow the
  string despite knowing the expected size and embed the chunk size. A size hint must not
  turn a failed or short read into an over-limit allocation. Preserve the independent offset bound.
* `tools/nex/main.cpp:17–18,34,41–44` has stale exit-status prose, a nonthrowing reporter
  without noexcept and an unsized argument conversion loop.
* `compiler/support/source_map.cpp:23–28,68–83,110–112` grows the LF index, scans the line
  prefix per lookup and copies a path per revision. The last copy buys stable views.
  `source_map.hpp:87–94,142` has simple accessors to check for constexpr portability.
* `compiler/support/diagnostic.cpp:14–31` looks up the file repeatedly and locates a point
  twice. `diagnostic.hpp:86` repeats the registry size.
* `compiler/support/text_render.cpp:26` and `json_render.cpp:24` duplicate the encoding
  of U+FFFD. In text_render.cpp, 89 and json_render.cpp:69 use inline control predicates.
  Text lines 124–132,196,202–214,228,255–265,295–315,332–355 allocate intermediate
  strings, copy a path and allocate vectors even for a single span. The window always keeps
  tabs. Lines 148,175,242–247 search backwards, count the whole line and rescan its prefix
  despite a known column. Together with locate this can take quadratic time for one span per
  cell. Lines 160,182 can state noexcept under the substring bounds.
* `compiler/support/json_render.cpp:70,96–110,144–153,162,187–192` creates formatted
  strings for controls, members and positions before appending.
* `tests/unit/text_render_test.cpp:22,79,404` uses vectors for fixed inputs, with a deep
  copy in render_one. Lines 30–45 duplicate a repetition loop. Lines 47–57 overstate the
  test encoder's domain.
* `tests/unit/json_render_test.cpp:45,168,203,228,300–306,358,399,571` uses dynamic
  containers for fixed data. Lines 57–58 copy a JSON tree to read a member, 90–92 copy
  a stream buffer, 131,151–153,305 copy finished inputs. `tests/e2e/nex_json_validate.cpp:50–52`
  has the same buffer copy.
* `tests/unit/check_command_test.cpp:92–99,150–153,416–436` duplicates argument adapters
  and owns literal arguments. Lines 373,400 construct redundant strings or vectors. Lines
  285–287,308–317,391–392,503–504,587–589 use unchecked JSON keys that may be absent on
  regression. Use checked access for a useful test failure.
* `tests/unit/diagnostic_test.cpp:101–108` copies registry lines and rescans them for each
  of three codes. `tests/unit/std_features_test.cpp:52,85` can use constexpr for the visitor
  and fixed storage for the variants. `tests/unit/source_map_test.cpp:184–191,475–483`
  overlap on BOM coverage. Lines 419–421 can iterate with enumerate.
* No independent violation found in the UTF-8 helpers and their test, renderer headers,
  check header or stdio files. Encoding masks, wire values, test literals and named limits
  are intentional. The stdio boundary needs its exact write/error semantics. Keep the existing
  scoped include-cleaner exception. Deleted special members protect snapshot identity and
  the test directory owner. Preserve existing tests even where coverage overlaps.

## Method

The audit and differential drivers received a separate read-only review. Added multiple long
lines, malformed runs and CRLF near the index stride, invalid and stale direct lookups, and an
explicit file comparison on the reviewer's advice. Implementation used Claude Sonnet 5.5
with high effort. All measurement and differential code lives outside Git in the scratch
directory `%LOCALAPPDATA%\Temp\nex-s2-6077c08`. No project flags were changed.

Windows 11 Home 10.0.26300 x64, Ryzen 5 5600 (6 cores, 12 threads), 16,701,488 KiB
visible RAM. Visual Studio 14.51.36231 via `vcvars64.bat -vcvars_ver=14.51`, cl 19.51.36256,
clang-cl/format/tidy 23.1.7, MinGW g++ 15.2.0. The shell initially selected preview 19.52.
The first configure selected Visual Studio's bundled vcpkg and waited for the registry.
Setting VCPKG_ROOT to the local checkout **after** vcvars64 and configuring fresh fixed it.
The project compiler was 19.51 for MSVC. vcpkg independently detected 19.52 for its MSVC
dependencies.

The old build is a local Git clone at `6077c0850278129d09725c8875e6335b4621f403`.
Build scripts run one job per preset, each with its own build tree. Scratch `compile.py`
takes compiler, optimization, language, warning, hardening, CRT and include options directly
from the preset's check.cpp entry in compile_commands.json, excluding build-system dependency
output and module mapping, and links the preset nex_cli and nex_support libraries.

Seven fresh processes per implementation per workload. Times in milliseconds show
median, minimum and maximum. MAD is median
absolute deviation divided by median time. Each process peak is Windows
`GetProcessMemoryInfo.PeakWorkingSetSize`, including setup, reported as the median in MiB.
Allocation columns count ordinary C++ new/new[] calls and cumulative requested bytes.
They exclude C runtime allocations and OS buffers, and do not measure retained bytes.
Only the scratch driver replaces those operators. CLI wall time includes launching the real executable with piped streams. Its counts
are a separate single run_check probe for the same arguments, excluding main and stream writes.
Other rows time the operation inside the process, excluding input setup. No cache flush.
Tiny cases and process startup are noisy. Do not infer a speedup from small median differences.

* `cliN-ok/bad` runs `nex.exe check dataN-0.nex` or `nex.exe check dataN-1.nex`.
  N is decimal MB. The repeated 80-byte ASCII record ends in LF or has its final LF replaced
  by FF in the bad file. File contents have no language significance.
* `add1` moves in 100 MB of 80-byte records. `addlines1` moves in ten million x-LF
  pairs. `addlong1` moves in one 5 MB line with é every 97 bytes. `replace10000`
  performs one add and 10,000 replacements with a 200-byte path, keeping all revisions.
* `locate100000` and `lines100000` are 100,000 scattered lookups in the ten million
  lines. `locatelong80` is 80 scattered positions in that 5 MB line.
* `textN` and `jsonN` render N diagnostics on 1,024 lines. Every fifth has a related
  location and help. For N=1 and 1,000 each sample averages 2,000 and 5 renders respectively.
  N=100,000 runs once per process. `textlong8` and `jsonlong8` put eight spans near the
  end of the 5 MB line. Timing excludes map construction, peak includes it.
* Base-only experiments on 100 MB compare UTF-8 validation alone, validation followed by
  map construction and a single loop validating ASCII and collecting LF offsets. The fused
  loop omits snapshot construction and stops early on an invalid byte. It was slower than
  separate passes on clang-cl and GCC even on valid input. Drop it.

## Verification and reproduction

The production changes are in `32e20b1`. Subsequent commits `76b8176`,
`0da9f70` and `1e44d53` address fixed tables and source map tests only. Rechecked the base following the pause. The other
refactor on `claude/slice-2-cpp-refactor-ddedad` at `8a0fad1` was separate.
`ultraflow/slice-2` still pointed at `6077c08` and main lacked slice 2. Kept the
worktrees independent. No push or pull request.

### Behaviour

The initial clang-cl-debug run reported `100% tests passed, 0 tests failed out of 162`
with the non-regular file case skipped. Added 12 characterisation cases covering
multibyte sequences crossing a read boundary, extreme size hints, trailing path
spaces in both formats, BOM and CRLF near checkpoints, multiple long lines, distant
mixed-width positions, tabs and caret alignment, spans ending inside a scalar or at
the last visible cell, trailing blanks and empty help. Exercised these behaviours
against the original implementation. Kept all original test names, expected bytes,
schema cases and fixtures. Retained the overlapping BOM tests.

The separate reviewer checked the audit, differential coverage and implementation.
The differential comparison uses a binary record stream for API results and an exact
comparison of the return code and both output streams for each invocation. Per Release
compiler, results were as follows.

* 152 CLI pairs matched. The four fixtures, missing path, directory, 58 generated inputs
  and four 1 MB / 100 MB data files ran in text and JSON modes, plus 16 argument cases.
  Inputs include BOM, CRLF, lone CR, NUL, empty and unterminated files, split sequences,
  malformed leads, isolated continuations, truncations, overlong encodings, surrogates,
  values beyond U+10FFFF and long lines.
* 394 adversarial texts, 42,360 offset tuples through EOF and one past it, 1,251
  line queries including invalid numbers and 15 extra direct position queries.
  Compared prefix and suffix UTF-8 validation, sequence length, continuation and scalar
  helpers, cell size, index and offset, positions, raw lines and errors.
* 127,082 diagnostic lists rendered in **both** formats. Includes zero-width,
  one-byte and through-end spans at every tested offset, multiline ranges, multiple
  files and revisions, stale, invalid and reversed spans, related locations, empty
  lists, and all byte values in messages, help and paths. Each compiler produced
  `identical 203389201 bytes` across the API comparison. The separate stream probe
  gave `2221 bounded read bytes identical` per compiler. Zero differences.
  The pre-edit stream and all six result streams had identical SHA-256
  `15ba3004a3b6e3f7aed86adb8e37c30f251a37da8b59797ed855bd981a45a4d1`.

### Commands

From the scratch directory, `env.cmd` sets up x64 as above, prepends the LLVM bin
directory and invokes `py -3` (Python 3.14.5). These are the driver invocations for
the measurements and comparisons. The baseline uses the local Git checkout in
`old` and the candidate uses the dedicated worktree. The measurement files append
samples, so use fresh result files for a repeat.

```powershell
.\env.cmd build.py old rel nex
.\env.cmd compile.py old bench
.\env.cmd compile.py old diff
.\env.cmd compile.py old read
.\env.cmd measure.py prep
.\env.cmd measure.py old all clang-cl-release msvc-release
.\env.cmd measure.py old all gcc-release
.\env.cmd extra.py old
.\env.cmd characterize.py
.\env.cmd build.py current rel nex
.\env.cmd compile.py current bench
.\env.cmd compile.py current diff
.\env.cmd compile.py current read
.\env.cmd compile.py current density
.\env.cmd compare.py current
.\env.cmd density.py
.\env.cmd measure.py current all
.\env.cmd extra.py current
.\env.cmd results.py current
.\env.cmd paired.py
.\env.cmd results.py paired-current paired-old
```

For each of `clang-cl-release`, `msvc-release` and `gcc-release`, the build steps
were `cmake --fresh --preset <preset>` for fresh configuration and
`cmake --build --preset <preset> -j 3 --target nex` for the CLI and libraries.
Each API command is `<tag>-<preset>-bench.exe <kind> <N> data<N>-0.nex` with
`kind` and `N` from the row name. The CLI allocation probe uses kind `cli` and
the corresponding good or bad file. The differential uses
`<tag>-<preset>-diff.exe <tag>-<preset>.bin` and `<tag>-<preset>-read.exe`.
The measurement driver records milliseconds, peak bytes, allocation count, requested
bytes and checksum for each sample in JSON Lines.

The initial series measured the baseline before production edits. There was a long
pause between series. In particular, baseline clang-cl 1 MB valid startup plus I/O
changed from 36.37 ms to 9.68 ms on the same executable. To avoid crediting the
change in conditions to the patch, repeated all 63 comparisons, alternating the old
and new order between samples. These paired medians are the comparison below.
The original unpaired series is in `current-table.md` in scratch. The scripts
regenerate the large data files and comparison streams.
Some initial runs and the first part of the paired run overlapped a build or a tidy
process. The full six-preset gate ran after timing. Treat overlapping ranges with
care, especially single renders, short-line queries and 1 MB CLI runs.

## Decisions and review by standard

* **Language.** Code stays within the project's C++23 mode. Reused the standard library,
  including ranges and format_to. Kept the standard C stream operations where short
  writes, flushing, binary mode and ferror are observable. The MinGW link requirement
  for std::print stays as documented. Added no dependency on it.
* **Memory and ownership.** A request borrows its argument until run_check returns.
  Diagnostic data and the snapshot path remain owned. Content moves into a snapshot
  when needed. The map retains every revision by unique_ptr for stable views.
  Preserved the identity restrictions on SourceFile and the existing RAII test
  directory. No manual allocation, shared ownership or mutable cache in the product.
  A stream can shrink after measurement. Reserving the measured in-range capacity can
  then consume more memory before TextEndedEarly, while an out-of-range hint is ignored.
* **Modern C++ and const correctness.** Applied constexpr to suitable accessors and
  predicates, used projected upper_bound, enumerated views, zip, ranges::to, std::array,
  to_array, std::span, string_view and stream views. Kept expected, optional, scoped
  enums, variants, designated initialisers and nodiscard for checked results.
  Kept explicit byte loops where advancement depends on the decoded scalar length.
  A visit on a valueless variant can throw, so its test helper has no noexcept promise.
* **Architecture.** Snapshot indexing is private and immutable. No new public lookup
  API, flags, feature hooks, global state, polymorphism or allocators. Both renderers
  share the replacement character. Separate append functions preserve their different
  control and escaping rules. The common text case avoids allocating a primary span list.
  Related locations still need one resolution per entry to align the gutter.
* **Quality and safety.** Named the chunk, stride and density threshold. Preserved
  exact byte limits, line terminators, the BOM exception, malformed cell semantics,
  the 80/240-cell bounds, sanitisation and the established handling of trailing blanks.
  Checked JSON reads in tests, retained deliberate mutations of JSON test objects,
  and used fixed storage for fixed tables. The registry test borrows one stream buffer
  and checks anchored rows for each of the three codes. No claim of a runtime gain in
  test code. No new suppressions, pragmas, unchecked pointer arithmetic, C-style casts,
  branch hints, SIMD or manual storage management.
* **Project checklist.** Reviewed naming, includes, ownership lifetimes, ranges, errors,
  output, result attributes and comments. Public headers describe the non-obvious
  indexing, resolution, rendering and bounded-read costs. A checkpoint originally
  carried a redundant line field and a method. The first tidy iteration caught mixed
  data and behaviour in that type and ran across changing headers. Keeping two
  plain 32-bit fields addressed the finding. The next iteration reported cognitive
  complexity 59 against 25 and two precedence findings in the new source map tests.
  Grouped the repeated scalar checks and made the order of arithmetic explicit.
  The first full run still reported 27 for the new helper on all four tidy targets.
  A table of the same seven expected columns now covers the last ASCII byte before
  the scalar, its four bytes, the following letter and LF. Kept the independent
  line-length and next-line checks.

## Performance rulings

The table below gives the before and after values for each workload. The CLI includes
reading and validation. Render times include lookup and output. These are grouped
changes, so the timings do not isolate the cost of each individual source edit.
Line costs include header comments and are relative to the base.

* **CLI, +11 net lines.** Reserve the measured size within the caller and 32-bit
  limits, keep the 64 KiB chunk and actual read limit, borrow the argument and avoid
  building a map on valid input. Retain the independent size check for custom limits.
  On 1 GB valid input the clang-cl median fell from 2,619.4 to 1,395.9 ms and peak
  from 1,877.45 to 958.40 MiB. The instrumented check went from 71 to 2 allocations.
  The corresponding invalid case still builds the index and peaked at 1,006.16 MiB
  after the change. All six 1 GB comparisons have disjoint observed timing ranges.
* **Line and column indices, +81 net lines.** Count LF and reserve the exact count
  plus one. Prefer a simple scan for dense LF and find for longer records. Ten million
  short lines on MSVC used 45 allocations and 143,505,052 requested bytes before,
  5 and 40,000,227 after. Peak fell from 86.57 to 61.94 MiB. Keep line_text as a
  direct zero-allocation view. Its timing varies and no speed improvement is claimed.
* **Long lines.** The previous prefix scan per position could be quadratic across
  all cells. Each long line now contributes checkpoints at whole cells at least 4,096
  bytes apart. Each stores a byte offset and a preceding cell count, both 32-bit.
  At most two binary searches and one bounded scan suffice. On MSVC the 5 MB line
  cost 2.4934 → 6.1287 ms to add and 164 → 38,721 allocated bytes excluding input.
  In exchange 80 scattered queries took 195.72 → 0.1638 ms, with zero allocations.
  One-off long-line creation got more expensive on all three paired medians.
* **Text, −42 net lines.** Use the resolved column and examine at most 328 preceding
  and 968 following bytes around the offset. Move to a cell boundary and keep at most
  80 preceding cells and 240 visible cells. Append sanitised bytes, carets and padding
  into the result, removing the window cell vector. MSVC 100,000 diagnostics took
  351.23 → 156.23 ms and 2,039,545 → 20,034 allocations. GCC time fell from 205.21
  to 100.92 ms and cumulative requests from 230,643,560 to 64,194,551 bytes, but
  peak **rose** from 42.69 to 55.52 MiB. Retain the change for its bounded work,
  time and allocation gains. Total allocated bytes and peak working set measure
  different things.
* **JSON, +18 net lines.** Write members and positions directly into the result.
  With 100,000 diagnostics MSVC took 205.86 → 142.50 ms and 940,036 → 36 allocations.
  Peak was 82.96 MiB in both runs. The small clang-cl JSON medians went up within
  overlapping ranges. No speed claim there. Neither renderer guesses a reserve size
  from the diagnostic count, which does not bound the variable strings or related lists.
* **Resolution and common constants.** Net zero lines in diagnostic and +3 in utf8.hpp.
  Resolve point spans once. Keep id validation ahead of range errors. Reuse the UTF-8
  replacement bytes. These simplify the rendering path. No separate timing credit.
  Overall production sources and headers are +411/−340 lines. Tests and their validator
  are +343/−122 lines, including characterisation cases.
* **Layout.** Release sizeof in bytes agreed across toolchains for Diagnostic (144),
  Span (16), Location (40) and LineColumn (16) and these sizes stayed unchanged.
  The owning string alternative dictates Location storage. A one-based line or column
  can reach 2³². Retain 64-bit results and 4-byte line starts. SourceFile grew from
  96 to 120 bytes for the checkpoint vector. The 10,001 retained snapshots cost
  240,024 more requested bytes per run even without long lines. GCC replacement time
  rose from 1.9549 to 2.1452 ms. Sharing the path across revisions would complicate
  lifetime management. Keep independent ownership.
* **Executable sizes.** Release nex.exe in bytes, clang-cl 343,552 → 325,632,
  MSVC 302,592 → 294,400 and GCC 3,189,104 → 3,194,884. There is no uniform
  reduction in binary size.

## Paired release measurements

### clang-cl-release

| Workload | Base ms [min, max] | New ms [min, max] | MAD % base → new | Peak MiB base → new | Allocations / bytes base → new |
|---|---:|---:|---:|---:|---:|
| cli1-ok | 9.6811 [9.0365, 13.931] | 8.7124 [7.801, 13.405] | 5.8% → 9.1% | 7.71 → 5.93 | 37 / 4502155 → 2 / 1000087 |
| cli1-bad | 9.5552 [9.253, 11.558] | 8.9317 [8.1451, 11.213] | 2.0% → 8.8% | 7.69 → 5.82 | 63 / 4506358 → 15 / 1051458 |
| cli100-ok | 201.22 [195.64, 276.39] | 143.7 [123.51, 175.99] | 2.8% → 6.7% | 170.96 → 100.10 | 59 / 406165396 → 2 / 100000087 |
| cli100-bad | 239.33 [199.57, 278.1] | 150.36 [121.37, 200.13] | 7.5% → 19.3% | 170.97 → 104.94 | 85 / 406169677 → 15 / 105001458 |
| cli1000-ok | 2619.4 [2254.4, 2934.8] | 1395.9 [1167.5, 1516.3] | 8.4% → 6.3% | 1877.45 → 958.40 | 71 / 4628503140 → 2 / 1000000087 |
| cli1000-bad | 2563 [2252.7, 2844.6] | 1477.1 [1311.1, 1788.5] | 2.4% → 10.9% | 1877.43 → 1006.16 | 96 / 4628507318 → 15 / 1050001458 |
| add1 | 76.595 [46.674, 85.206] | 12.077 [11.431, 15.217] | 11.2% → 5.0% | 110.02 → 104.84 | 40 / 18898601 → 5 / 5000227 |
| addlines1 | 36.422 [29.263, 44.351] | 31.063 [21.071, 33.146] | 18.9% → 6.7% | 86.53 → 61.92 | 45 / 143505052 → 5 / 40000227 |
| addlong1 | 2.7025 [2.1745, 5.1684] | 5.4455 [2.5066, 5.7455] | 19.5% → 5.5% | 9.46 → 9.48 | 5 / 164 → 24 / 38721 |
| replace10000 | 2.9258 [2.0657, 3.2088] | 2.3393 [2.2106, 2.9581] | 9.7% → 5.5% | 8.53 → 8.62 | 30028 / 3372020 → 30028 / 3612044 |
| locate100000 | 20.689 [19.05, 34.294] | 17.196 [16.546, 32.19] | 7.9% → 0.8% | 86.52 → 61.92 | 0 / 0 → 0 / 0 |
| lines100000 | 1.3525 [1.137, 2.1316] | 2.1751 [1.1889, 2.7217] | 14.7% → 25.1% | 86.51 → 61.92 | 0 / 0 → 0 / 0 |
| locatelong80 | 83.088 [81.939, 136.76] | 0.1178 [0.0707, 0.1228] | 1.4% → 0.8% | 9.46 → 9.47 | 0 / 0 → 0 / 0 |
| textlong8 | 169.36 [104.9, 204.67] | 0.105 [0.0655, 0.1095] | 20.8% → 4.3% | 9.55 → 9.53 | 231 / 82438 → 14 / 12046 |
| jsonlong8 | 76.692 [38.663, 79.971] | 0.071 [0.0485, 0.0793] | 4.3% → 11.7% | 9.52 → 9.52 | 84 / 15406 → 13 / 11982 |
| text1 | 0.0046766 [0.0023672, 0.0052316] | 0.0020738 [0.0011903, 0.0024718] | 11.9% → 13.6% | 5.24 → 5.21 | 18 / 2073 → 5 / 415 |
| text1000 | 4.1943 [2.7425, 5.3962] | 1.6798 [1.1241, 2.2764] | 27.9% → 29.9% | 5.32 → 5.29 | 20417 / 2966006 → 223 / 706566 |
| text100000 | 339.73 [252.24, 480.88] | 155.94 [106.12, 180.28] | 4.6% → 12.7% | 57.64 → 51.18 | 2039545 / 313467202 → 20034 / 61258472 |
| json1 | 0.0021611 [0.0019275, 0.0043758] | 0.0024339 [0.0014509, 0.0029783] | 10.8% → 16.8% | 5.21 → 5.21 | 16 / 1917 → 8 / 1533 |
| json1000 | 1.6705 [1.574, 2.8802] | 1.7659 [1.0817, 2.0963] | 5.8% → 14.7% | 5.81 → 5.80 | 9425 / 2015001 → 25 / 1560601 |
| json100000 | 190.34 [155.37, 260.2] | 137.21 [106.79, 168.66] | 17.9% → 12.2% | 82.92 → 82.94 | 940036 / 180390632 → 36 / 134950632 |

### msvc-release

| Workload | Base ms [min, max] | New ms [min, max] | MAD % base → new | Peak MiB base → new | Allocations / bytes base → new |
|---|---:|---:|---:|---:|---:|
| cli1-ok | 12.337 [9.4032, 17.663] | 9.6717 [8.2155, 13.468] | 13.9% → 8.6% | 7.72 → 5.95 | 37 / 4502155 → 2 / 1000087 |
| cli1-bad | 12.296 [9.7726, 13.735] | 10.328 [8.7947, 11.601] | 3.3% → 2.9% | 7.69 → 5.82 | 63 / 4506358 → 15 / 1051458 |
| cli100-ok | 363.75 [246.16, 424.88] | 202.59 [132.54, 225.15] | 4.1% → 11.1% | 170.97 → 100.12 | 59 / 406165396 → 2 / 100000087 |
| cli100-bad | 290.9 [258.07, 354.23] | 189.12 [171.86, 257.48] | 10.4% → 8.1% | 170.98 → 104.94 | 85 / 406169677 → 15 / 105001458 |
| cli1000-ok | 2929.8 [2776.6, 3463.3] | 1745.7 [1564.5, 1933.7] | 5.2% → 5.7% | 1877.44 → 958.42 | 71 / 4628503140 → 2 / 1000000087 |
| cli1000-bad | 2991.8 [2412.6, 3481.8] | 1610.7 [1370.9, 1989.6] | 6.0% → 14.9% | 1877.45 → 1006.16 | 96 / 4628507318 → 15 / 1050001458 |
| add1 | 52.792 [51.406, 74.888] | 12.92 [11.517, 14.226] | 2.6% → 5.4% | 109.66 → 104.86 | 40 / 18898601 → 5 / 5000227 |
| addlines1 | 31.155 [30.942, 33.987] | 27.604 [27.394, 28.177] | 0.3% → 0.3% | 86.57 → 61.94 | 45 / 143505052 → 5 / 40000227 |
| addlong1 | 2.4934 [2.1658, 2.6012] | 6.1287 [6.0442, 11.807] | 4.3% → 1.4% | 9.48 → 9.50 | 5 / 164 → 24 / 38721 |
| replace10000 | 2.2147 [2.0648, 3.3926] | 2.256 [2.2291, 2.581] | 5.0% → 1.2% | 8.55 → 8.65 | 30028 / 3372020 → 30028 / 3612044 |
| locate100000 | 15.325 [15.131, 16.55] | 14.291 [13.855, 14.762] | 1.1% → 0.9% | 86.55 → 61.95 | 0 / 0 → 0 / 0 |
| lines100000 | 1.3927 [1.3819, 1.6055] | 1.4307 [1.415, 1.4835] | 0.2% → 0.5% | 86.54 → 61.94 | 0 / 0 → 0 / 0 |
| locatelong80 | 195.72 [194.86, 201.82] | 0.1638 [0.1324, 0.1708] | 0.4% → 4.3% | 9.49 → 9.51 | 0 / 0 → 0 / 0 |
| textlong8 | 335.2 [333.61, 338.91] | 0.1235 [0.1, 0.1248] | 0.2% → 1.1% | 9.55 → 9.55 | 231 / 82438 → 14 / 12046 |
| jsonlong8 | 91.47 [91.252, 92.56] | 0.0786 [0.0694, 0.0845] | 0.2% → 7.5% | 9.54 → 9.55 | 84 / 15406 → 13 / 11982 |
| text1 | 0.0034361 [0.0032253, 0.0037984] | 0.0016484 [0.0016193, 0.0020194] | 1.0% → 1.8% | 5.25 → 5.23 | 18 / 2073 → 5 / 415 |
| text1000 | 3.8246 [3.7403, 3.8443] | 1.8244 [1.6764, 1.8475] | 0.5% → 1.2% | 5.36 → 5.30 | 20417 / 2966006 → 223 / 706566 |
| text100000 | 351.23 [349.9, 358.64] | 156.23 [153.46, 158.15] | 0.4% → 0.9% | 56.84 → 51.19 | 2039545 / 313467202 → 20034 / 61258472 |
| json1 | 0.0023341 [0.002261, 0.0025487] | 0.0018445 [0.0018013, 0.0022062] | 3.1% → 2.3% | 5.24 → 5.22 | 16 / 1917 → 8 / 1533 |
| json1000 | 2.2525 [2.1371, 2.3915] | 1.6644 [1.5686, 1.8802] | 4.7% → 5.4% | 5.80 → 5.82 | 9425 / 2015001 → 25 / 1560601 |
| json100000 | 205.86 [203.62, 265.03] | 142.5 [141.41, 174.69] | 0.7% → 0.4% | 82.96 → 82.96 | 940036 / 180390632 → 36 / 134950632 |

### gcc-release

| Workload | Base ms [min, max] | New ms [min, max] | MAD % base → new | Peak MiB base → new | Allocations / bytes base → new |
|---|---:|---:|---:|---:|---:|
| cli1-ok | 9.6814 [9.3432, 14.776] | 9.2188 [8.6868, 13.047] | 2.2% → 5.8% | 6.75 → 6.01 | 25 / 2167025 → 3 / 1004209 |
| cli1-bad | 9.8993 [9.6296, 11.729] | 9.6894 [9.2866, 12.235] | 2.3% → 4.2% | 6.75 → 5.93 | 45 / 2170861 → 14 / 1055468 |
| cli100-ok | 111.74 [109.73, 133.93] | 63.249 [61.434, 66.27] | 1.0% → 1.5% | 133.86 → 100.19 | 39 / 285151500 → 3 / 100004229 |
| cli100-bad | 119.29 [113.77, 145.91] | 88.874 [86.734, 114.33] | 4.5% → 2.4% | 133.87 → 105.05 | 59 / 285155348 → 14 / 105005488 |
| cli1000-ok | 972.68 [961.36, 1244.8] | 541.47 [531.06, 749.41] | 1.2% → 1.6% | 1029.86 → 958.49 | 45 / 2281640217 → 3 / 1000004239 |
| cli1000-bad | 975.79 [961.85, 1201.4] | 787.66 [777.51, 890.93] | 1.4% → 1.3% | 1029.86 → 1006.27 | 65 / 2281644076 → 14 / 1050005498 |
| add1 | 26.085 [25.83, 26.563] | 24.17 [23.976, 24.611] | 0.8% → 0.6% | 108.62 → 104.74 | 26 / 16777363 → 5 / 5000179 |
| addlines1 | 23.408 [23.348, 25.332] | 20.349 [20.231, 20.564] | 0.2% → 0.5% | 88.57 → 61.83 | 29 / 134217875 → 5 / 40000179 |
| addlong1 | 1.0955 [1.0805, 1.3847] | 3.1914 [3.1723, 3.7929] | 1.4% → 0.2% | 9.37 → 9.39 | 5 / 155 → 17 / 32939 |
| replace10000 | 1.9549 [1.8984, 2.0215] | 2.1452 [2.1012, 2.4006] | 1.0% → 1.8% | 8.37 → 8.50 | 30019 / 3272461 → 30019 / 3512485 |
| locate100000 | 14.41 [14.195, 14.894] | 13.745 [13.307, 19.519] | 1.1% → 2.8% | 88.32 → 61.83 | 0 / 0 → 0 / 0 |
| lines100000 | 1.386 [1.3149, 1.6409] | 1.4033 [1.3419, 2.0064] | 3.3% → 3.7% | 88.32 → 61.83 | 0 / 0 → 0 / 0 |
| locatelong80 | 107.4 [94.782, 115.5] | 0.1089 [0.07, 0.118] | 7.5% → 8.4% | 9.37 → 9.39 | 0 / 0 → 0 / 0 |
| textlong8 | 130.24 [126.16, 147.8] | 0.1087 [0.0633, 0.1401] | 2.4% → 28.9% | 9.46 → 9.47 | 182 / 80466 → 9 / 7722 |
| jsonlong8 | 54.136 [47.185, 66.363] | 0.0862 [0.0548, 0.0914] | 12.3% → 6.0% | 9.45 → 9.46 | 79 / 10897 → 8 / 7658 |
| text1 | 0.0022399 [0.0020873, 0.0036965] | 0.0017955 [0.001154, 0.0024099] | 6.8% → 18.4% | 5.19 → 5.19 | 14 / 1731 → 4 / 454 |
| text1000 | 2.7412 [2.5847, 4.0094] | 1.5094 [1.0604, 2.1391] | 5.7% → 10.4% | 5.22 → 5.37 | 15013 / 2511070 → 214 / 504304 |
| text100000 | 205.21 [198.38, 268.93] | 100.92 [98.579, 133.19] | 3.3% → 2.3% | 42.69 → 55.52 | 1500503 / 230643560 → 20021 / 64194551 |
| json1 | 0.0018586 [0.0018463, 0.0022221] | 0.0014877 [0.0014777, 0.0015869] | 0.7% → 0.7% | 5.19 → 5.18 | 13 / 1281 → 5 / 935 |
| json1000 | 1.8466 [1.7868, 1.9211] | 1.4469 [1.3253, 1.9662] | 2.7% → 4.8% | 5.84 → 5.84 | 9415 / 1400611 → 15 / 983025 |
| json100000 | 167.77 [166.47, 168.4] | 125.8 [124.46, 128.62] | 0.4% → 0.9% | 85.51 → 85.50 | 940022 / 167593994 → 22 / 125829112 |

## Other experiments

**Scan fusion on the base.** These three rows per compiler came from the initial
seven-sample series. The fused probe tests the valid ASCII case only. The existing
validator already has a fast path and the driver now needs no LF index for valid
input, so there is no product case for retaining a second decoder.

| Compiler | Workload | Median ms [min, max] | MAD | Peak MiB | Calls / bytes |
|---|---|---:|---:|---:|---:|
| clang-cl-release | validate1 | 21.774 [21.747, 23.784] | 0.1% | 100.06 | 0 / 0 |
| clang-cl-release | both1 | 48.038 [47.407, 50.98] | 1.0% | 110.02 | 40 / 18898601 |
| clang-cl-release | fused1 | 97.526 [96.288, 100.02] | 0.4% | 110.02 | 36 / 18898441 |
| msvc-release | validate1 | 86.71 [86.507, 91.413] | 0.2% | 100.08 | 0 / 0 |
| msvc-release | both1 | 142.89 [139.44, 149.21] | 2.2% | 109.66 | 40 / 18898601 |
| msvc-release | fused1 | 120.53 [118.43, 122.53] | 1.2% | 110.05 | 36 / 18898441 |
| gcc-release | validate1 | 21.804 [21.743, 22.304] | 0.3% | 99.96 | 0 / 0 |
| gcc-release | both1 | 47.796 [47.661, 48.077] | 0.2% | 108.63 | 26 / 16777363 |
| gcc-release | fused1 | 154.72 [153.91, 155.95] | 0.4% | 108.85 | 22 / 16777212 |

**Choosing between LF searches and a byte scan.** Isolated the two loops over
12 MB in `current-<preset>-density.exe` after counting LF and reserving the same
vector. Each column gives seven timings after one warm-up, alternating the loops.
At a width of 2 the scan wins on all three. At 80 find wins. Sixteen bytes is
a crossover heuristic, with compiler differences and overlapping ranges near
the crossover. No exact optimum is implied. Both use the same preallocated
storage and add zero allocations inside the measured section.

| Preset | Bytes per LF | find ms [min, max] | scan ms [min, max] |
|---|---:|---:|---:|
| clang-cl-release | 2 | 25.398 [25.300,28.341] | 5.281 [5.252,10.042] |
| clang-cl-release | 4 | 13.911 [12.775,13.971] | 7.965 [3.923,8.013] |
| clang-cl-release | 8 | 6.365 [6.306,7.163] | 3.259 [3.240,6.941] |
| clang-cl-release | 12 | 4.229 [4.225,4.628] | 3.029 [3.024,6.574] |
| clang-cl-release | 16 | 3.460 [3.146,3.893] | 3.624 [2.918,6.322] |
| clang-cl-release | 24 | 2.114 [2.113,2.129] | 2.813 [2.805,2.834] |
| clang-cl-release | 32 | 1.587 [1.550,1.941] | 2.935 [2.913,3.652] |
| clang-cl-release | 48 | 1.328 [1.119,1.644] | 6.086 [2.809,6.255] |
| clang-cl-release | 80 | 0.988 [0.972,0.999] | 6.039 [5.996,6.059] |
| msvc-release | 2 | 28.119 [26.511,30.167] | 11.858 [7.314,12.515] |
| msvc-release | 4 | 14.807 [13.351,14.914] | 12.083 [7.148,12.432] |
| msvc-release | 8 | 7.366 [7.065,7.853] | 11.691 [7.347,11.857] |
| msvc-release | 12 | 4.285 [4.279,4.441] | 5.412 [5.398,8.508] |
| msvc-release | 16 | 3.430 [3.190,3.658] | 10.474 [5.678,12.247] |
| msvc-release | 24 | 2.444 [2.430,2.469] | 11.498 [10.501,12.055] |
| msvc-release | 32 | 1.604 [1.585,1.857] | 7.495 [5.439,11.614] |
| msvc-release | 48 | 1.368 [1.210,1.403] | 11.398 [8.069,11.558] |
| msvc-release | 80 | 0.935 [0.901,0.976] | 12.268 [9.865,12.351] |
| gcc-release | 2 | 28.196 [22.307,32.221] | 7.083 [4.133,7.215] |
| gcc-release | 4 | 15.166 [9.268,19.014] | 6.305 [3.628,6.999] |
| gcc-release | 8 | 10.958 [5.200,11.003] | 6.023 [4.636,6.155] |
| gcc-release | 12 | 6.346 [4.373,7.834] | 3.776 [2.959,6.030] |
| gcc-release | 16 | 3.042 [2.761,3.895] | 4.707 [3.306,6.345] |
| gcc-release | 24 | 2.167 [2.166,2.342] | 3.034 [2.706,3.195] |
| gcc-release | 32 | 1.625 [1.623,1.663] | 2.986 [2.914,3.260] |
| gcc-release | 48 | 1.928 [1.239,1.940] | 5.348 [2.807,6.011] |
| gcc-release | 80 | 1.563 [0.951,1.632] | 5.817 [3.111,6.594] |

**Reserving renderer output.** A scratch copy tried initial capacities of 20 bytes
per text diagnostic and 200 per JSON diagnostic. Compared 100,000 typical diagnostics
and 100,000 path-only diagnostics with empty path and message, no related locations
and no help. Seven alternating pairs with the same allocation and process counters.
Four tidy jobs were running, so timing here is exploratory. Requested bytes increased
for typical text with the Microsoft library and typical JSON with MinGW. The latter
peak rose from 85.52 to 101.58 MiB. Drop these guesses despite fewer growth steps.

```powershell
.\env.cmd reserve.py prepare
.\env.cmd compile.py current noreserve
.\env.cmd compile.py current reserve
.\env.cmd reserve.py run
```

| Workload | Default ms [min, max] | Peak MiB | Calls / bytes | Reserved ms [min, max] | Peak MiB | Calls / bytes |
|---|---:|---:|---:|---:|---:|---:|
| clang-cl-release text regular | 129.49 [111.89, 151.92] | 51.17 | 20034 / 61258472 | 156.76 [132.94, 207.51] | 54.30 | 20007 / 65624494 |
| clang-cl-release text minimal | 15.15 [13.89, 17.93] | 29.09 | 29 / 7898900 | 14.17 [13.95, 24.64] | 29.15 | 2 / 5000117 |
| clang-cl-release json regular | 115.27 [100.64, 146.07] | 82.93 | 36 / 134950632 | 117.99 [110.84, 136.76] | 82.54 | 3 / 95000190 |
| clang-cl-release json minimal | 37.33 [28.97, 46.46] | 51.18 | 34 / 59978472 | 31.26 [29.81, 54.76] | 44.01 | 1 / 20000055 |
| msvc-release text regular | 212.27 [158.24, 232.74] | 51.16 | 20034 / 61258472 | 210.93 [153.87, 245.29] | 54.35 | 20007 / 65624494 |
| msvc-release text minimal | 20.30 [16.99, 23.32] | 29.09 | 29 / 7898900 | 26.86 [15.88, 32.06] | 29.17 | 2 / 5000117 |
| msvc-release json regular | 176.16 [147.16, 235.32] | 82.95 | 36 / 134950632 | 153.50 [119.74, 162.40] | 82.59 | 3 / 95000190 |
| msvc-release json minimal | 52.61 [39.33, 72.07] | 51.17 | 34 / 59978472 | 31.33 [30.51, 47.78] | 44.04 | 1 / 20000055 |
| gcc-release text regular | 159.40 [101.76, 167.38] | 55.50 | 20021 / 64194551 | 167.59 [127.64, 205.30] | 55.80 | 20005 / 63280005 |
| gcc-release text minimal | 29.16 [17.94, 30.49] | 29.27 | 18 / 7864308 | 26.49 [23.50, 32.76] | 29.09 | 2 / 6000002 |
| gcc-release json regular | 159.72 [134.73, 201.63] | 85.52 | 22 / 125829112 | 188.49 [149.71, 237.30] | 101.58 | 3 / 140000003 |
| gcc-release json minimal | 34.33 [32.93, 55.54] | 55.48 | 21 / 62914551 | 35.41 [34.25, 41.72] | 43.96 | 1 / 20000001 |

## Final gate and limits

Ran `.\env.cmd build.py final2 all test tidy` in scratch, dispatching six parallel
jobs. Each preset ran the following sequence in the worktree using CMake 4.3.3.
The last line applies to the two clang-cl and two MSVC configurations.

```text
cmake --build --preset <preset> -j 2
ctest --preset <preset>
cmake --build --preset <preset> --target format-check
cmake --build --preset <preset> --target tidy
```

The check.cpp entries in all six compile databases contain the expected strict
settings. clang-cl and MSVC have `/WX -std:c++23preview` and
`_MSVC_STL_HARDENING=1`. GCC has `-Werror -std=c++23` and `_GLIBCXX_ASSERTIONS`.
No project build file or warning policy changed. The final logs contain no
compiler warnings or errors. Selected output lines follow.

```text
[2/3] Linking CXX executable tests\unit\source_map_test.exe
100% tests passed, 0 tests failed out of 174
[0/2] clang-format --dry-run --Werror on every project source
[0/2] clang-tidy on every project source of this platform
```

| Preset | Build exit | CTest exit | Passed | Skipped | Format exit | Tidy exit |
|---|---:|---:|---:|---:|---:|---:|
| clang-cl-debug | 0 | 0 | 173 | 1 | 0 | 0 |
| msvc-debug | 0 | 0 | 173 | 1 | 0 | 0 |
| gcc-debug | 0 | 0 | 174 | 0 | 0 | — |
| clang-cl-release | 0 | 0 | 173 | 1 | 0 | 0 |
| msvc-release | 0 | 0 | 173 | 1 | 0 | 0 |
| gcc-release | 0 | 0 | 174 | 0 | 0 | — |

Compared CTest names from the original run against each final log. Each contains
all 162 originals plus 12 new tests. The only skip on the four Microsoft ABI
presets was `CheckCommand.NonRegularFileIsNx0001`. The test skips if no candidate
is recognised as a character device. Both GCC configurations exercised it.
The final baseline-library characterisation rerun reported 45, 37 and 31 tests
passed across the three suites and the same one skip.

Windows only. No Linux build or test. The POSIX stdio translation unit was neither
compiled nor run nor tidied. The ferror write failure path has no test. The
4 GiB limit was exercised through size and stream seams, without a physical 4 GiB
file. No true CMake 3.28 verification. The earlier slice's 3.29.6 binary with 4.3
Modules remains its documented check. Windows ANSI paths, raw argument echoes,
the existing Windows stdio NOLINT and its rationale, exit statuses 0/1/2/70
and deferred libc++ hardening remain as ruled. The CLI exercises argument,
file, encoding and diagnostic behaviour only. No Nex language checking is involved.
