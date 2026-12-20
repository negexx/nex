# Slice 3 front-end refactor

**Approved by the user, 17 December 2026 · critical workflow**

The baseline is `main` at `6662994e46a65f3a46df7ba3de8a1f654e55823d`. Work on
`refactor/slice-3`. Keep the detached checkout at
`%USERPROFILE%\.codex\worktrees\slice-3-baseline\nex` for direct comparisons.
Only the baseline and this plan are complete. No candidate has been built or accepted.

## What the baseline suggests

On the 104,857,606-byte generated program, clang-cl Release took a median 1,351.907 ms
to lex and 2,112.352 ms to parse including lexing. The ratio is 64.0%. The lexer held
484,325,619 bytes for 31,295,911 tokens with a logical payload of 375,550,932 bytes.
A single 10 MiB block comment needed just one 12-byte token. Start with word lookup
and test a density check before reserving token space.

The same parse held 916,030,688 bytes at return (63.32 bytes per node), peaked at
1,682,522,578 counted bytes and reached a median 1,234.25 MiB process working set
(12.34 resident bytes per input byte). These metrics have different scopes. The
smallest observed uncommitted stack margin was 524 KiB on MSVC Debug.
[Baseline details and commands](#baseline-record) follow the plan.

## Boundary and proposed layout

Keep one C++23 `nex_frontend` target with the existing options and support dependency.
Arrows point to dependencies. A layer can use a lower layer directly.

```text
parser -> tree -> token / lexer -> support
       -> recovery -> token
       -> depth
```

The tree needs source locations and can remain independent of lexer state. Recovery
already works on tokens. Keep that narrower dependency. Preserve the existing include
paths, entry points, result types, named accessors and value semantics. Keep
`diagnostic_list.hpp`, `syntax_codes.hpp`, `list_view.hpp`, `tree_storage.hpp`,
`parser_depth.hpp` and `parser_recovery.{hpp,cpp}` in place.

| Under `compiler/frontend/` | Responsibility |
|---|---|
| `token.hpp`, `lexer.hpp` | Token kinds and ranges, options, stats and lexer entry points |
| `lexer.cpp` | Eager character scanning, UTF-8, literals, comments, diagnostic sites and token emission |
| `detail/lexer_words.hpp` | One spelling table and classifier |
| `detail/lexer_lines.hpp` | Pending break, bracket stack, match claims, catch history, continuation rules and rule R |
| `detail/syntax_ids.hpp` | Tree-local IDs, local spans and their conversions |
| `detail/syntax_nodes.hpp` | Paths, expressions, types, statements and patterns with their list kinds |
| `detail/syntax_declarations.hpp` | Imports, attributes, signatures, members, payloads and declarations |
| `syntax.hpp` | Owning tree, marks, typed arenas, list pools and public queries. Move nontrivial method bodies to `syntax.cpp` only if the cost check passes |
| `parser.hpp`, `parser.cpp` | Public parse contract, driver, shared helpers, diagnostics and region bookkeeping |
| `detail/parser_state.hpp`, `detail/parser.hpp` | Cursor including the virtual split of `>=`, scratch scopes, body scope, private parser declaration and state |
| `parser_items.cpp`, `parser_members.cpp` | Items, imports, functions, attributes, then type bodies and members |
| `parser_types.cpp`, `parser_expressions.cpp` | Paths and types, then binary stack, prefix, postfix and primary expressions |
| `parser_patterns.cpp`, `parser_statements.cpp` | Match arms and patterns, then blocks, control flow and statements |

Use the same parser object across grammar areas. Keep tiny helpers visible to callers.
The fallback for costly translation-unit boundaries is separate internal
`detail/parser_<area>.hpp` files with out-of-class inline definitions included by
`parser.cpp`. Each includes the declaration it uses. No class-body includes, macros,
new dependency, virtual interface, independent parser per area or public fragment API.
Register every source for the ordinary build and quality tools.

## Order after approval

Each numbered step may take several small commits. Keep moves separate from logic,
and record a candidate's hypothesis, baseline revision, commands and outcome before
moving on. Discard failed changes locally and keep their evidence.

1. **Freeze the comparison.** Build a throwaway runner and probes outside both
   checkouts. Run the baseline against itself first. Capture current allocation rows,
   public type checks, depth inventory and stack measurements. Verify the runner
   detects a deliberately changed captured token, diagnostic, dump byte, statistic
   and exit status, without altering production code.
2. **Measure the two lexer candidates independently.** Try L1 then L2 below against
   the last accepted version, one change each. Keep the existing word spellings,
   contextual identifiers and underscore handling. Add focused equivalence cases
   before changing the lookup. Preserve byte reads and emission order.
3. **Profile before further changes.** Separate lexer and full-parse samples.
   On each Release build record sampled CPU hot functions or source lines using
   available Windows profiling tools with symbols, and attribute live capacity by
   phase with an external instrumented build. Record tool, sample count, overhead
   and any missing attribution. Keep instrumentation out of the measured binaries.
   If a hotspot cannot be established, leave that optimization out. Do not tune
   error recovery rescans.
4. **Separate lexer responsibilities.** Move the classifier and newline rules in
   separate mechanical commits. Isolate bracket and break state without extra
   allocations. Recheck both rule R settings, LF and CRLF, and the lexer counters.
5. **Separate the tree.** Move ID and node definitions in dependency order, then
   reduce duplication in separate commits. Use a single aggregate `Id<Tag>` with
   a 32-bit `index`, default comparisons and the 12 existing aliases. Check size,
   distinctness, aggregate initialization and invalid cross-kind uses at compile
   time. Share typed arena access where it removes repeated checks. Keep named
   read-only accessors. Use `LocalSpan` and `SpanCodec` for repeated offset pairs
   where layout permits. Leave optional fields and unlike codecs explicit. Check
   all variant indices, list order, file revisions and the single rollback mark
   over 12 arenas and 19 pools. Keep flat copy and destruction and iterative walkers.
6. **Strengthen the source scan before moving parser functions.** Follow the
   inventory protocol below, then extract state and declarations, then move one
   grammar area per commit. Keep recursive call edges, argument lifetimes, the six
   binary levels, one shared counter and the 256-level limit. Measure P1 as areas
   move and again for the full split. Keep recursive functions small.
7. **Run only profile-supported memory trials.** Isolate M1, M2 and M3. Retest
   against the previous accepted build after each change. Review every touched
   C++ file against the [idiom checklist](../contracts/cpp-style.md#review-checklist).
8. **Close against the original baseline.** Repeat the whole matrix, comparison
   and resource measurements. Update `docs/architecture.md` and write the next
   free ADR with status **Proposed** covering the chosen boundaries and alternatives.
   Preserve accepted decisions. Publish before/after rows per preset and per file,
   including losses, rejected trials, unverified cases, commands and run counts.
   No push, pull request or merge.

### Invariants and comparison

[ADR 0010](../decisions/0010-syntax-tree-and-recovery.md) and the
[corrected spec](../specs/2026-12-14-slice-3-lexer-parser.md#corrections-after-approval-16-december-2026)
bind all steps. Keep C++23 with extensions off, existing strict flags, hardening
and diagnostic policies. No LLVM, new suppression or exception for expected failure.
Amended by the user on 18 December 2026: two suppressions of
`misc-anonymous-namespace-in-header` are allowed, one in `detail/parser.hpp` and one
in `detail/parser_state.hpp`, so that the parser stays private to `parser.cpp`.
With external linkage it was confirmed slower.
Amended by the user on 18 December 2026: `parser.cpp` may also mark its six area
includes `IWYU pragma: keep`, with the reason above them. They hold the member
definitions and the file names nothing from them. Every check stays enabled.
Amended by the user on 19 December 2026: `syntax.hpp` may mark its three
`detail/syntax_*.hpp` includes `IWYU pragma: export`, so that users of the tree
keep including `syntax.hpp` alone.
Leave support, the reference, corpus and diagnostic codes untouched.

- Use the same input paths, working directory and bytes for both executables.
  Capture raw stdout, stderr and status separately, with no normalization.
  Compare full `nex_syntax_dump <file>`, `nex check` and `nex check --json`.
  Run both driver forms at default and `--max-errors=0`. The dump CLI takes only
  a path. Use the same test dump writer in the external probe at both limits.
- Link the probe separately to old and new libraries. Serialize every token
  (including EOF), file and offsets, all three `LexStats` and five `ParseStats`
  fields, and all lexical and merged diagnostic fields in order, including severity,
  spans, text, related locations and counts. Check recovery on and off for lexing,
  the shared limit, stable lexical-first ties, and the first omitted diagnostic
  for NX0105. Compare complete values across versions per limit. Validate that
  changing the limit preserves tree, tokens and counters within each version.
- Enumerate all 121 files in `tests/conformance/{pass,fail}` and separately all
  110 other `.nex` fixtures under conformance. Add generated valid programs for
  seeds 1–1,000 in LF and CRLF, deterministic mutations and random byte/token
  soups (1,000 each, record generator and seeds). Include empty input, BOM,
  invalid UTF-8, literal errors, contextual names, match/catch, rule R, split
  `>=`, unclosed bodies, same-line recovery, silent regions and malformed level
  257. Include 255/256/257 levels, error counts 999/1,000/1,001/10,000,
  interleaved lexical and syntax errors, repeated bad items, statements, members,
  unclosed brackets and nested failures. Keep generated dump cases tractable.
  The existing 100,000-term chain tests retain their iterative validator and
  digest per the spec correction. No digest substitutes for a requested full dump.
- Require **zero differences**. Save failing inputs and first differing records
  outside the repository. Compare on all three Release presets and run all six
  full suites. Finite tests cannot establish equivalence for every possible input.

### Depth inventory and stack

The only planned change to existing test logic for the move is in
`tests/unit/depth_inventory_test.cpp`. Its three direct reads of `parser.cpp`, the
combined call graph and the exclusion by filename would otherwise miss or reject
moved functions.

1. Give the scanner one explicit repository-relative parser file list. Fail on
   missing files, duplicate entries and unlisted parser implementation files.
   Scan every file for unsupported constructs. Combine definition and call data
   across files with safe boundaries so edges between grammar areas survive.
   Keep the recovery pair in the graph and independently forbid guards and
   suppressions there. Keep the `parser_depth.hpp` site/table checks. Outside the
   precise inventoried paths, continue checking compiler and tools for stray
   guards or suppressions, including files with duplicate basenames.
2. Keep the current synthetic controls, the planted unlisted recursion, graph
   size checks, five guard sites and one-to-one mapping for all 39 reasoned
   `NOLINTNEXTLINE(misc-no-recursion)` lines. Add cross-file cycle and missing-file
   controls. Check the scanner recognizes qualified definitions and distinguish
   declarations from bodies. Keep the same suppressions adjacent to definitions.
   Update the file list in the [style contract](../contracts/cpp-style.md#nolint-in-use)
   and the inventory comments as definitions move.
3. On actual moved files, temporarily remove one guard and run only
   `ctest --preset clang-cl-debug -R "^DepthInventory"` against the previously
   built source scanner. Require failure naming the guard or site. Restore it.
   Independently delete one suppression in another area and require a failure
   naming its function. Restore byte for byte, require green and record both
   failure excerpts. Never run unguarded recursion.
4. For each recursive change run the full depth tests on all six, including
   the 1 MiB GCC copies, and repeat the probe below. Reject any crash, behavioral
   difference or reproducible loss of more than one 4 KiB page of minimum margin
   per preset versus the starting point. Repeat borderline cases three times on
   each side and compare worst observed margins. Never increase the stack budget.
   Amended by the user on 18 December 2026: the parser split may lose 8 KiB of
   minimum margin on clang-cl Release (752 KiB left, from 760), where
   `parse_expression` takes 32 more bytes a level because a callee is inlined
   into it. The limit is unchanged for every other preset and change.

### Measurement rules fixed before experiments

Run the same preset on the same host, one process at a time away from builds.
For isolated decisions use the immediately preceding accepted build, and at close
also compare to the retained `6662994` checkout. Confirm identical benchmark
sources and workloads in both checkouts. Preserve raw runs outside the repository.

Amended by the user on 18 December 2026: a timing row is a confirmed slowdown
only when it is confirmed slower than both the preceding accepted build and the
`6662994` checkout. A preceding build can be faster on a row by where its code
landed, and losing that alone is not a slowdown. The other vetoes are unchanged.

- For the nine rows below alternate A/B then B/A for ten pairs per Release preset.
  Use seven inner runs of the timing executable per side, separate count runs,
  and one fresh process per side per pair for working set. Report the median of
  process medians and the lowest and highest process medians, plus the working-set
  median and range. Verify count equality across repetitions. No allocator in
  timing or working-set binaries.
- Run the storage comparison on all eight workloads with the same order and the
  script's check rows. Inspect lexer, parser, destruction and total. Treat
  overlapping ranges as noise. A directional result requires disjoint ranges.
  Use total for tiny or unstable phase differences. Repeat an apparent regression
  in an independent alternating series and report both series. No best-run selection.
- Common vetoes for **every** step include an invariant or gate failure, a stack
  failure, any higher pinned allocation count or byte ceiling, more lex or parse
  allocations on a measured input, or a confirmed slower full parse or storage
  total on any preset. Check deterministic peaks and retained bytes on every row,
  including sparse and uncapped inputs. Reject a rise in either or a reproducible
  working-set increase. Preserve exact allocation rows for mechanical changes.
  Tighten only actually reduced bounds in `alloc_count_test.cpp`, by library
  and check mode, with old and new evidence. Never raise a ceiling or add a skip.
- Structural changes must improve separation or remove duplication, with no
  confirmed slowdown in the affected phase. For optimization, a noisy timing alone
  never qualifies. A deterministic memory improvement may stand on its own under
  the stated rule. Report every metric that went the wrong way, including noise.

| Trial | Hypothesis and single change | Additional pass rule |
|---|---|---|
| L1 | Derive constexpr length buckets from the one word table. Search only an exact-length bucket. Preserve `_`, reserved words, contextual words and long misses. | Check every spelling, near misses and all lengths against the old classifier. Run the existing lookup experiment as a control. Require faster actual `valid100` lexing outside spread on at least two presets, no slower lexing on the third or other inputs. |
| L2 | At a growth point after sufficient tokens, use source length and observed bytes per emitted token for a bounded, overflow-safe reserve estimate. No prescan or extra byte reads. | Require fewer growth allocations and lower counted lexer peak on `valid100` on both libraries. Also check 10 and 100 MiB comments, strings and whitespace, a dense prefix followed by each, and a dense suffix. No sparse peak increase in counted bytes or confirmed working set. |
| S1 | Group lexer state, split the tree header and simplify IDs, accessors and codecs in distinct steps. | Each step must preserve sizes, API checks, hardening, counts and rollback. Compare in-header versus moved tree bodies separately if attempted. Retain the simpler visible body when the move costs time. |
| P1 | Separate grammar translation units might lose inlining or change recursive frames. | Compare with the unsplit build on all rows, especially `mixed`, `nested-255-repeated`, `nest` and `valid100`. Reject a confirmed phase or total regression or stack failure. Try the single-translation-unit layout under the identical rule, or leave the affected boundary in place. |
| M1 | A smaller token representation may reduce the simultaneous token and tree peak. Measure layout first. | Preserve both full 32-bit offsets, token kind, eager vector semantics and access without a side allocation. Require actual storage below 12 bytes and lower `valid100` parse peak on both libraries. Reject on paper if a conforming representation cannot meet those constraints. No packed extensions, offset limits or enum-only win. |
| M2 | Scratch stacks or an arena with measured excess capacity may benefit from a different growth decision. Try one container policy at a time. | Attribute size and capacity at growth, rollback and return. Require lower counted peak or retained bytes on `arguments`, `nest` or `valid100` on both libraries. No extra allocation to trim. Preserve pooled list handles and high-water rollback semantics. |
| M3 | Shortening the lifetime of lexer storage after the last cursor and recovery use may lower the peak during diagnostic ordering. | First locate the actual peak. If it precedes the last use, skip and record why. Otherwise require a lower parse peak on `valid100` or `unlimited` on both libraries without changing diagnostic order or keeping an extra copy. |

Do not add another optimization without first recording the profile evidence,
a specific hypothesis, metric and rejection rule. No experiment has yet been
rejected or run. The new ADR, negative controls on moved code, profiles, old/new
comparisons and after measurements all await approval.

## Baseline record

**17 December 2026, Windows 11 Home 10.0.26300 x86-64**, Ryzen 5 5600
(6 cores, 12 threads), 16 GiB installed (15.93 GiB visible). LLVM tools and
clang-cl 23.1.7, MSVC 19.51.36257.0 (14.51.36231), SDK 10.0.26100.0,
MinGW-w64 g++ 15.2.0 WinLibs POSIX SEH UCRT r7. CMake 4.3.3 for clang-cl
and MSVC, 4.3.1 bundled with WinLibs for GCC, Ninja 1.13.2.
Only the slice 3 syntax front end is measured. The [Step 19 record](slice-3-lexer-parser.progress.md#step-19-measurement-record)
informed workload selection. All results below are new runs on the detached base.

### Reproduction and quality gates

Use a Windows x64 developer shell from `vcvars64.bat`. Reset `VCPKG_ROOT` to
`D:\vcpkg` after that script, put `C:\Program Files\LLVM\bin` first on PATH,
and for GCC put the portable `mingw64\bin` next. No g++ was on the host PATH.
WinGet verified the archive for `BrechtSanders.WinLibs.POSIX.UCRT` version
`15.2.0-14.0.0-r7`. The extracted toolchain and local logs are under
`%LOCALAPPDATA%\Temp\nex-6662994-slice3` (toolchain subdirectory, temporary).
Use PowerShell with `$env:PSExecutionPolicyPreference='RemoteSigned'` for local
scripts in the test process. No machine policy change.

```powershell
cmake --preset <p>
cmake --build --preset <p>
ctest --preset <p>
cmake --build --preset <p> --target format-check
cmake --build --preset <p> --target tidy -- -k 0
```

Expand `<p>` as below and omit tidy for GCC. GCC builds used four jobs, tidy
six and CTest the preset's eight. Use these gates for each step, with
`ctest --preset quick-clang-cl-debug` only during development. Include the
complete six-preset run before finishing.

| Preset | Configure / build | Passed | Skipped | Failed | Depth passed | Format exit | Tidy exit / findings |
|---|---|---:|---:|---:|---:|---:|---|
| clang-cl-debug | 0 / 0 | 1145 | 1 | 0 | 92 | 0 | 0 / 0 |
| clang-cl-release | 0 / 0 | 1145 | 1 | 0 | 92 | 0 | 0 / 0 |
| msvc-debug | 0 / 0 | 1145 | 1 | 0 | 92 | 0 | 0 / 0 |
| msvc-release | 0 / 0 | 1145 | 1 | 0 | 92 | 0 | 0 / 0 |
| gcc-debug | 0 / 0 | 1146 | 0 | 0 | 92 | 0 | unavailable |
| gcc-release | 0 / 0 | 1146 | 0 | 0 | 92 | 0 | unavailable |

Each final CTest summary reported `100% tests passed, 0 tests failed out of 1146`.
The one skip was `CheckCommand.NonRegularFileIsNx0001` (no matching character
device). No allocation tests skipped. Windows PowerShell initially blocked
`NexFrontendMeasure.WrapperPassesAPathWithSpaces` on all four MSVC ABI runs.
Reran the entire suites with the process setting above. No test edits.
Build logs showed no warnings. All six format targets ran
`clang-format --dry-run --Werror on every project source`. Each applicable
tidy target completed with no warning or error diagnostics.

### Stack and layout

All six builds measured `Token` 12 bytes, `LocalSpan` 8, `ExprNode`, `StmtNode`
and `DeclNode` 36 each, `PatternNode` 32 and `TypeNode` 28. Original
`depth_test.exe` headers show a 1 MiB reservation on clang-cl and MSVC and
2 MiB on GCC. For both GCC presets also copy the ten test executables containing
`Depth` cases to Temp, apply `editbin /STACK:1048576` to the copies, verify
`llvm-readobj --file-headers` and run each with
`--gtest_filter=*Depth* --gtest_also_run_disabled_tests`. All 92 passed on
each set of copies. Original binaries were untouched.

The temporary `stack.cpp` links the unmodified preset libraries. For each
same-context frame in `tests/unit/depth_nests.hpp`, use the corresponding root
(with `match_patterns` for patterns), `fill` and `end_nest`. Also run
`mixed_nest(256, seed)` for seeds 1 through 16. Require peak 256 and no
diagnostics. Use one fresh main thread per input, 12 pure and 16 mixed cases
per preset. Link with `/STACK:1048576` or `-Wl,--stack,1048576` and verify
the 1 MiB reserve and 4 KiB initial commit with `dumpbin /headers`.

Immediately before and after `parse`, use Windows `VirtualQuery` on a local
variable, then on its stack allocation base. Record the remaining reserved,
uncommitted region there. The table gives minimum remaining space after parsing.
It includes the effects of startup, the probe and guard-page commitment. It
measures page-level headroom, with no claim about exact frame sizes or worst
possible programs. The ADR's historical reservation bisection used another method.

| Preset | Tightest pure case | Committed incl. guard KiB | Remaining KiB | Remaining % | Mixed minimum KiB |
|---|---|---:|---:|---:|---:|
| clang-cl-debug | subscript | 432 | 592 | 57.8 | 732 |
| clang-cl-release | struct field | 264 | 760 | 74.2 | 828 |
| msvc-debug | subscript | 500 | 524 | 51.2 | 664 |
| msvc-release | struct field | 424 | 600 | 58.6 | 728 |
| gcc-debug | subscript | 400 | 624 | 60.9 | 748 |
| gcc-release | block / if / for | 416 | 608 | 59.4 | 664 |

The local probe, runner and test-copy script remain in the temporary log directory.
From the detached root with the matching toolchain on PATH, set `$log` to that
directory and run in a fresh shell per toolchain. The runner changes directory.

```powershell
$presets = 'clang-cl-debug','clang-cl-release','msvc-debug','msvc-release'
& "$log\run-stack.ps1"
# In a fresh shell with GCC
& "$log\depth.ps1"
$presets = 'gcc-debug','gcc-release'
& "$log\run-stack.ps1"
```

### Measurement commands and inputs

Use the three Release presets. Run from the checkout root with `$p` set to the
preset name. Set `$caseArgs` to the pair in the workload list and `$limit` to
`@()` except for unlimited, where it is `@('--max-errors','0')`.

```powershell
cmake --build --preset $p --target parse_storage_bench
$unit = "build\$p\tests\unit"
$timer = "$unit\nex_frontend_measure_timing.exe"
& "$unit\nex_frontend_measure.exe" @caseArgs 7 --phase both @limit
& $timer @caseArgs 7 --phase both @limit
$wsArgs = $caseArgs + @('1','--phase','parse') + $limit
& .\tests\unit\measure_frontend.ps1 -Processes 7 -Exe $timer -Arguments $wsArgs
& "build\$p\bench\parse_storage_bench.exe" 31

# After approval, with the old and new storage executables
.\bench\compare_parse_storage.ps1 -Before $old -After $new -Alternations 10 -Rounds 31 -LogDir $outside
```

- `valid100` and `valid1` use `valid-program 104857600` and `valid-program 1048576`.
  Complete generated programs make the actual sizes slightly larger.
- `capped` and `unlimited` both use `error-in-every-item 100000`. The default limit
  keeps 1,000 plus the note. The other run keeps every diagnostic.
- `arguments`, `nest` and `recovery` use `long-call-arguments 20000`,
  `nesting-under-limit 20000` and `nested-failure 256`.
- `comment` and `string` use `--file <path>` with exactly 10,485,760 ASCII bytes,
  no BOM or trailing newline. Fill between `/*` and `*/` with 10,485,756 copies of
  `a`, or between `const s = "` and `"` with 10,485,748 copies.

An early counting run under memory pressure was stopped and discarded. All
reported samples were collected sequentially after the builds, tests and tidy.
Host background activity was uncontrolled. There is only one code version here.
Use [the comparison procedure](../../bench/README.md#comparing-two-builds) for
later decisions. No speedup is inferred from this baseline.

| Input | Bytes | Tokens | Final nodes | Diagnostics |
|---|---:|---:|---:|---:|
| valid100 | 104857606 | 31295911 | 14466384 | 0 |
| valid1 | 1048731 | 312563 | 144658 | 0 |
| capped | 1900000 | 600000 | 300000 | 1001 |
| unlimited | 1900000 | 600000 | 300000 | 100000 |
| arguments | 60015 | 40008 | 20004 | 0 |
| nest | 160711 | 60158 | 20079 | 0 |
| recovery | 26107 | 19542 | 4 | 256 |
| comment | 10485760 | 1 | 0 | 0 |
| string | 10485760 | 5 | 2 | 0 |

### Time and peak working set

Median [minimum–maximum] of seven runs for each time, and seven fresh processes
for peak working set. Parse includes lexing. The two calls are timed separately.
Treat sub-millisecond samples and wide ranges with care.

| Release | Input | Lex ms | Parse ms | Peak working set MiB |
|---|---|---:|---:|---:|
| clang-cl | valid100 | 1351.907 [1332.291–1404.243] | 2112.352 [2013.157–2222.691] | 1234.25 [1233.97–1234.43] |
| clang-cl | valid1 | 14.260 [14.056–18.406] | 21.573 [21.171–30.414] | 15.98 [15.77–16.17] |
| clang-cl | capped | 19.028 [18.396–27.758] | 36.443 [35.603–36.975] | 26.05 [25.98–26.07] |
| clang-cl | unlimited | 19.284 [18.233–20.734] | 81.859 [77.833–83.987] | 56.33 [56.16–56.64] |
| clang-cl | arguments | 1.518 [1.172–1.574] | 2.743 [2.574–2.914] | 6.14 [6.11–6.66] |
| clang-cl | nest | 1.938 [1.765–3.357] | 3.111 [2.580–4.736] | 6.73 [6.64–6.80] |
| clang-cl | recovery | 0.618 [0.503–0.995] | 18.494 [17.156–27.053] | 5.16 [5.04–5.22] |
| clang-cl | comment | 22.095 [21.633–22.620] | 21.855 [21.551–22.357] | 14.42 [14.40–14.44] |
| clang-cl | string | 6.060 [6.010–6.435] | 6.064 [5.988–7.322] | 14.45 [14.43–14.48] |
| msvc | valid100 | 1561.204 [1538.347–1776.794] | 2481.235 [2462.856–2644.614] | 1234.22 [1233.94–1234.47] |
| msvc | valid1 | 16.251 [15.981–16.782] | 25.730 [25.348–26.560] | 16.07 [15.95–16.18] |
| msvc | capped | 24.826 [24.042–39.689] | 53.540 [48.895–71.210] | 26.02 [26.01–26.16] |
| msvc | unlimited | 24.553 [23.943–32.979] | 95.209 [93.532–104.037] | 56.34 [56.23–56.54] |
| msvc | arguments | 1.294 [1.177–1.434] | 2.591 [2.236–2.783] | 6.63 [6.18–6.82] |
| msvc | nest | 2.338 [2.232–2.865] | 3.507 [3.249–3.735] | 6.66 [6.52–6.83] |
| msvc | recovery | 0.751 [0.650–0.852] | 14.149 [13.866–15.122] | 5.31 [5.23–5.37] |
| msvc | comment | 16.915 [16.863–17.509] | 16.679 [16.628–16.989] | 14.43 [14.42–14.44] |
| msvc | string | 12.319 [11.993–14.581] | 12.402 [12.196–13.978] | 14.46 [14.45–14.48] |
| gcc | valid100 | 1094.113 [1069.800–1120.352] | 2033.486 [1969.162–2071.984] | 1234.16 [1233.98–1234.25] |
| gcc | valid1 | 11.746 [11.132–11.882] | 21.069 [20.403–21.871] | 16.03 [15.74–16.08] |
| gcc | capped | 17.574 [17.256–22.282] | 41.184 [38.937–45.259] | 25.93 [25.82–25.99] |
| gcc | unlimited | 18.189 [17.363–18.795] | 75.455 [74.553–77.909] | 51.41 [51.37–51.46] |
| gcc | arguments | 0.667 [0.604–0.907] | 1.939 [1.764–2.410] | 6.04 [6.02–6.05] |
| gcc | nest | 1.556 [1.492–2.295] | 2.690 [2.515–2.745] | 6.53 [6.52–6.54] |
| gcc | recovery | 0.429 [0.372–0.510] | 16.156 [15.016–17.174] | 5.23 [5.22–5.24] |
| gcc | comment | 12.518 [12.017–15.742] | 12.228 [11.973–14.567] | 14.41 [14.40–14.42] |
| gcc | string | 8.422 [8.394–9.196] | 8.595 [8.367–8.812] | 14.46 [14.45–14.46] |

### Allocations and bytes

The counting executable measures allocations inside each call after the source
map is prepared. Total bytes accumulate requests, live bytes remain at return,
and peak bytes count the maximum simultaneously live requests. All seven samples
agreed in every cell. Each clang-cl row doubles as the MSVC row, verified equal
across all eight metrics. No subtraction of the standalone lexer from parse.

| Release | Input | Lex count | Lex total B | Lex live B | Lex peak B | Parse count | Parse total B | Parse live B | Parse peak B |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| clang-cl | valid100 | 50 | 1452978523 | 484325619 | 807209526 | 720 | 3285052094 | 916030688 | 1682522578 |
| clang-cl | valid1 | 39 | 16799182 | 5599347 | 9332406 | 486 | 32768850 | 7982955 | 14966346 |
| clang-cl | capped | 34 | 25197777 | 8398995 | 13998342 | 1130 | 56301834 | 15412739 | 28039444 |
| clang-cl | unlimited | 34 | 25197777 | 8398995 | 13998342 | 100140 | 128936544 | 41513267 | 62683741 |
| clang-cl | arguments | 28 | 1475332 | 491619 | 819394 | 75 | 4243157 | 1259778 | 2334060 |
| clang-cl | nest | 28 | 2212719 | 737403 | 1229022 | 94 | 4845197 | 1315996 | 2444075 |
| clang-cl | recovery | 41 | 998968 | 327759 | 551377 | 356 | 1227679 | 60678 | 551377 |
| clang-cl | comment | 1 | 12 | 12 | 12 | 1 | 12 | 0 | 12 |
| clang-cl | string | 5 | 192 | 72 | 120 | 8 | 268 | 76 | 148 |
| gcc | valid100 | 30 | 805306596 | 402653184 | 603979904 | 687 | 2637366660 | 916029440 | 1600849024 |
| gcc | valid1 | 24 | 12583140 | 6291456 | 9437312 | 462 | 28547732 | 7981824 | 15657480 |
| gcc | capped | 21 | 25165812 | 12582912 | 18874368 | 1110 | 56093407 | 15404535 | 32209040 |
| gcc | unlimited | 21 | 25165812 | 12582912 | 18874368 | 100115 | 106123048 | 39678720 | 59768904 |
| gcc | arguments | 18 | 1572868 | 786432 | 1179664 | 55 | 4274336 | 1259700 | 2621464 |
| gcc | nest | 17 | 1572852 | 786432 | 1179648 | 83 | 4204472 | 1315840 | 2492948 |
| gcc | recovery | 26 | 802788 | 393216 | 598016 | 329 | 928292 | 58041 | 598016 |
| gcc | comment | 1 | 12 | 12 | 12 | 1 | 12 | 0 | 12 |
| gcc | string | 4 | 180 | 96 | 144 | 7 | 256 | 76 | 172 |

### Storage benchmark

Microseconds per run, median [minimum–maximum] over 31 rotating rounds.
All eight token/node check rows agreed across the three builds. The parser
column subtracts lex time within each round and includes freeing the temporary
tokens. Total includes parse and destruction. Independent medians need not add up.

| Release | Workload | Lex | Parser | Destroy | Total |
|---|---|---:|---:|---:|---:|
| clang-cl | single-name | 1728.0 [1565.9–2172.4] | 507.3 [429.6–705.0] | 39.3 [0.3–109.4] | 2260.9 [2117.3–2763.6] |
| clang-cl | repeated-path | 2565.7 [2360.4–3162.7] | 603.0 [53.7–955.6] | 0.9 [0.6–121.5] | 3146.7 [3013.1–3966.8] |
| clang-cl | mixed | 2837.9 [2653.4–3943.8] | 986.5 [823.6–1374.5] | 1.2 [0.9–139.3] | 3846.7 [3671.2–5055.0] |
| clang-cl | distinct-names | 1796.8 [1652.5–2225.6] | 550.3 [159.3–751.2] | 43.3 [0.4–123.6] | 2407.7 [2231.9–2880.6] |
| clang-cl | import-lists | 4808.3 [4389.6–5817.9] | 1103.8 [520.9–1725.6] | 0.9 [0.6–255.2] | 5874.7 [5494.2–6680.3] |
| clang-cl | nested-255 | 22.6 [21.9–24.0] | 9.8 [9.2–11.4] | 0.1 [0.1–0.2] | 32.3 [31.5–34.4] |
| clang-cl | nested-255-repeated | 1110.0 [1055.9–1359.7] | 370.9 [262.1–650.8] | 23.3 [0.5–58.2] | 1509.4 [1439.0–2049.4] |
| clang-cl | error-in-every-item | 1091.4 [989.1–1337.5] | 1027.2 [871.6–1223.6] | 40.4 [19.5–92.2] | 2141.5 [2056.3–2619.3] |
| msvc | single-name | 2122.9 [1973.9–3616.5] | 996.7 [723.4–1780.9] | 39.8 [0.4–162.8] | 3131.3 [2962.9–4980.9] |
| msvc | repeated-path | 2970.2 [2774.2–4914.6] | 1061.1 [479.9–1881.4] | 1.0 [0.7–143.6] | 4040.4 [3870.5–6377.4] |
| msvc | mixed | 3411.7 [3205.7–5795.0] | 1546.4 [807.8–3568.5] | 1.3 [0.9–252.0] | 5032.1 [4751.4–7961.1] |
| msvc | distinct-names | 2121.7 [1968.6–3613.3] | 1055.6 [795.3–1454.8] | 0.8 [0.4–152.9] | 3152.1 [3015.7–4939.3] |
| msvc | import-lists | 5616.2 [5321.3–9587.7] | 1570.2 [-152.2–2763.4] | 1.2 [0.7–163.0] | 7251.8 [6892.9–11915.9] |
| msvc | nested-255 | 27.1 [25.5–49.0] | 12.6 [11.8–23.9] | 0.2 [0.1–1.4] | 40.0 [37.6–71.5] |
| msvc | nested-255-repeated | 1332.1 [1211.4–2291.7] | 513.0 [350.0–860.1] | 26.3 [0.4–109.9] | 1836.7 [1725.3–3252.3] |
| msvc | error-in-every-item | 1367.0 [1251.0–2503.4] | 1453.8 [1354.0–2314.0] | 35.9 [16.9–114.5] | 2847.2 [2707.3–4931.9] |
| gcc | single-name | 1488.5 [1376.9–2573.6] | 811.6 [646.8–1045.0] | 58.6 [0.5–146.5] | 2347.5 [2220.5–3609.8] |
| gcc | repeated-path | 2079.6 [1946.4–2435.3] | 895.1 [751.8–1346.0] | 32.5 [0.7–148.0] | 2998.3 [2880.8–3685.4] |
| gcc | mixed | 2290.5 [2169.9–2686.9] | 1325.8 [1066.6–1872.1] | 67.0 [1.0–170.6] | 3695.9 [3472.2–4480.0] |
| gcc | distinct-names | 1546.7 [1438.3–1831.8] | 808.9 [524.4–1047.8] | 58.5 [0.4–117.4] | 2393.2 [2232.1–2800.8] |
| gcc | import-lists | 3161.3 [2855.4–3594.3] | 1794.9 [1545.4–2278.3] | 45.1 [0.7–155.2] | 4941.9 [4718.1–5984.3] |
| gcc | nested-255 | 16.0 [15.3–20.8] | 11.3 [10.7–14.6] | 0.1 [0.1–0.3] | 27.6 [26.5–35.4] |
| gcc | nested-255-repeated | 835.2 [813.6–1114.2] | 439.5 [318.0–540.7] | 28.2 [13.7–70.4] | 1319.5 [1263.3–1665.1] |
| gcc | error-in-every-item | 865.2 [794.1–1172.4] | 1353.5 [1200.6–1891.9] | 58.2 [19.2–83.4] | 2269.3 [2162.3–3146.7] |

### File sizes before the split

Physical lines from `Get-Content` per top-level file in `compiler/frontend/`.
Repeat recursively for the after table, including added or removed files.

| File | Lines | File | Lines |
|---|---:|---|---:|
| parser.cpp | 3132 | parser.hpp | 78 |
| syntax.hpp | 1447 | tree_storage.hpp | 155 |
| lexer.cpp | 970 | lexer.hpp | 79 |
| parser_recovery.cpp | 205 | parser_recovery.hpp | 193 |
| parser_depth.hpp | 173 | diagnostic_list.hpp | 157 |
| list_view.hpp | 157 | token.hpp | 105 |
| syntax_codes.hpp | 19 | CMakeLists.txt | 6 |
