# Slice 4 refactor · execution record

Plan: [slice-4-refactor.md](../plans/slice-4-refactor.md). Audit: [slice-4-audit.md](slice-4-audit.md). Branch `refactor/slice-4`.

## Starting point

- `main` at `4d4f469`. The audited revision `1382f22` is an ancestor. Between the two only `docs/backlog.md` and `docs/roadmap.md` changed, so every code finding of the audit applies unchanged.
- The merge base of this branch and `refactor/slice-3` is `6662994`. Slice 3 is not in `main`, so steps 16 to 25 wait.
- `4261d7f` adds the audit and the approved plan as they were reviewed.
- Every build, probe, capture and measurement is outside the checkout. Builds, tests and tidy run at most three jobs.

## Steps

Paths below use `N` for `compiler/names`, `D` for `tools/nex`, `U` for `tests/unit` and `E` for `tests/e2e`.

### Checks run after every C++ step

clang-cl and MSVC Release builds of the whole tree with the project's warnings as errors (`-j 2`), the whole CTest suite with the slow depth cases and the corpus group (`ctest -j 2`), and the `format-check` target. From step 1 on, every step built with 0 errors and 0 warnings and passed `format-check`. The suite had one failure at every step, the baseline's own (see step 0), and the same four skips: 1,591 tests from step 5 to step 13 and 1,592 from step 14.

The pinned tidy pass is not run per step. It runs once, at the end (see [verification](#verification)).

### Step 0 · Frozen comparison

- **Harness** — outside the checkout: a fixture generator, a runner that records the status and both streams of the driver and a field-wise snapshot of the library result (modules, symbols, uses, outcomes, deferrals, edges, signature rejection, diagnostics), and a comparer.
- **Baseline** — `4261d7f`, both compilers, 0 warnings, 1,574 tests. One failure, `NexFrontendMeasure.WrapperPassesAPathWithSpaces`: this machine's PowerShell execution policy refuses to run scripts. It is environmental and the policy was not changed; see [the environmental failure](#the-environmental-failure). Four skips: `CheckCommand.NonRegularFileIsNx0001` and three `PackageCommand` symbolic link tests (no privilege).
- **Frozen set** — 1,195 fixtures, 16,711 recorded results, and three fixtures of 100,000 files that are compared once.
- **Stability** — a second baseline run: 0 differences. clang-cl against MSVC: 0 differences.
- **Negative controls** — 23 altered copies (one per field class, two diagnostics swapped, one interface byte, one exit status): all detected, and 0 differences on the unaltered copy. Three controls first escaped because their patterns did not match the indented JSON. The patterns were fixed and the set rerun.

### Correctness fixes (steps 1 to 5)

Each new test was run against the code before the fix and failed, and passed after it.

| Step · commit | Files | Failing first | Approved delta | Verdict |
|---|---|---|---|---|
| 1 · C2 · `e7e2285`, `d560eb7` | `N/declared_types.cpp`, `U/names_declared_type_test.cpp` | `ResultOfAStaticSignatureIsKnownAsOfAFunction`, `…KeepsTheVisibilityOfItsFields`, `ResultOfAThrowingStaticSignature`: the member miss, the private field and the throwing result were not reported. From the branch review: `NestedResultOfAStaticSignatureIsKnownAsOfAFunction` | A call resolved to an interface signature has its declared type, so NX0301 and NX0302 now appear on its members. A `T` result stays unknown | Accepted |
| 2 · C1a · `77fe8a0` | `N/{declared_types.cpp,declared_types.hpp,bodies.cpp}`, `U/names_declared_type{,_depth}_test.cpp` | `MemberOfAnInferredConstantInAnOperandIsCheckedInEitherOrder`, `InferredConstantsReachedThroughOperandsAndImports`, `…ThroughEverySourceAreReadByAnEarlierOperand`: no diagnostic. The two 100,000-element depth cases are guards | A bad member of an inferred constant is reported wherever it is used, in either declaration order | Accepted |
| 3 · C1b · `3123fe8` | `N/{bodies.cpp,bodies.hpp,context.hpp}`, `U/names_signature_test.cpp` | `MemberOfAnInferredConstantInASignatureLengthRejectsTheSignature` (body diagnostics instead of the header's) and `…Resolves` (a deferral left) | A member miss in a signature length is reported and rejects the signature, so no body is walked | Accepted |
| 4 · C4 · `14e8e11` | `N/collect.cpp`, `U/names_collect_test.cpp` | `TheMembersOfADuplicateTypeAreNotCollected`: a second NX0303 and no body diagnostic | A duplicate type's members are not collected; later symbol IDs shift in those invalid packages only | Accepted |
| 5 · C5 · `9805fff` | `D/{native_path.hpp,native_path_windows.cpp,native_path_posix.cpp,package_load.cpp}`, `U/package_command_test.cpp` | `StandaloneModulePathLeavesTheDriveOut` and `DriveRelativeFileIsTheModuleOfItsStem`: module `C:stem` | On Windows a drive is no part of a standalone module name. Diagnostic paths keep the argument's bytes | Accepted |

### Behaviour-preserving refactors (steps 8 to 15)

Each is accepted on B and G. The performance guard is reported under [measurements](#measurements).

| Step · commit | Files | What changed, and the step's own check |
|---|---|---|
| 8 · `98d48ce` | `N/{bodies,context,imports,signatures,types}.cpp`, `N/{body_walker,context,signatures}.hpp`, `U/names_generic_test.cpp` | Direct includes of `generic_scope.hpp`; `declare_generics` and `resolve_signature` return their results; the generic scopes and the path store are passed as what is added to; `module_scope` is `constexpr noexcept` with a `static_assert`; `std::unreachable` for a closed switch. No suppression added |
| 9 · `dc59d9a` | `N/cycles.cpp` | The entry order travels with its DFS frame and the distance with its BFS queue entry; a plain loop pops a component. Tarjan and the reverse BFS stay iterative; the ring, tie, path and depth tests are unchanged and pass |
| 10 · `7468745`, `cc3522e` | `E/corpus_double.cpp` | Verdict, wrong diagnostics and wrong answer are separate functions; `from_chars`, `std::print`, the declaring header of `_dupenv_s`. A 530-line matrix of modes and inputs gave identical bytes and statuses on both compilers. One intended difference: a line that is no number exits 64 where it threw. The review replaced a hidden suppression with a visible one on `<stdlib.h>`; the merge of `main` then took the smaller one of `main`, `misc-include-cleaner` on the `_dupenv_s` call |
| 10b · `9c601ad` | `U/names_{body,collect,diagnostic,generic_depth}_test.cpp` | Builders and per-case assertions extracted; hand-marked offsets and limit ranges unchanged; the same test names |
| 10c · `5d4729e` | `U/names_{declared_type,generic,import}_test.cpp`, `U/package_command_test.cpp` | Guarded optionals, size-typed products, `constexpr` expected lists with mutable copies, all 720 permutations in plain loops; the same test names |
| 11a · `4104ad1` | `N/{messages.hpp,messages.cpp,context.cpp,pending.hpp,CMakeLists.txt}` | Message formatting moved out of `context.cpp` |
| 11b · `b935bf9` | `N/{report_list.hpp,report_list.cpp,context.cpp,context.hpp,CMakeLists.txt}`, `U/names_diagnostic_work.hpp` | One owner of retention, order and limit. The signature gate is still set before retention, and only kept reports are written as messages. The 100,000-repeat depth tests pass unchanged |
| 12 · `eca8072` | `N/{lookup.hpp,lookup.cpp,types.cpp,body_names.cpp,declared_types.cpp}` | One `is_type` and one `bound_declaration`. A poisoned import stays distinct from an absent name; precedence and privacy stay with the callers |
| 13 · `b4aa174` | `N/{alias_chain.hpp,types.hpp,types.cpp,signatures.cpp,render.cpp}` | One rule for following and ending an alias chain, used by the resolver and the interface printer, each with its own cache; no mutable table exported |
| 14 · `975758a` | `N/{resolve.cpp,context.hpp}`, `U/names_{generic,diagnostic}_work.hpp`, `U/names_diagnostic_test.cpp` | `detail::run_stages` is the one order of the stages up to final ordering. New control `ACycleAndARejectedSignatureLeaveTheBodiesUnread`; the work counters are unchanged. `U/names_body_test.cpp` keeps its own replay on purpose: it observes the bodies of a package whose signature is rejected, which the runner never walks |
| 15a · `0441df5` | `D/{source_input.hpp,source_input.cpp,check.hpp,check.cpp,package_load.hpp,package_load.cpp,CMakeLists.txt}`, `U/check_command_test.cpp` | The bounded read and its errors are below the command and the loader. The loader no longer includes `check.hpp`; one byte cap; the test seams are the same |
| 15b · `d7d2ed9` | `D/{package_root.hpp,package_root.cpp,package_load.cpp,CMakeLists.txt}` | Finding the source root is apart from enumerating and reading it; same order and diagnostics |

### The owner's rulings (steps 6 and 7, C7 to C9)

The owner ruled on all seven open choices on 19 December 2026. The rulings are in [ADR 0011](../decisions/0011-names-and-modules.md). Each behaviour change is its own commit with a test that failed first.

| Step · commit | Failing first | Behaviour change |
|---|---|---|
| 6 · C6 · `7df1d25` | `NamesBodies.TheThrowExceptionReachesOneCallAndNoFurther` | The `throw` exception covers the thrown path or one call of it, through parentheses. A member miss further in, as in `throw E.nope()()`, is now NX0301 |
| 7 · C3, E2 · `7179b43` | The `nex_linked_*` cases of `tests/e2e/run_linked_dirs.cmake` | A linked folder anywhere in the default or configured source path is NX0003 at that component, with no line. A dangling component is NX0003 `source root does not exist`. Linked folders below the root are skipped by both standard libraries, so libstdc++ no longer enters a junction. A linked argument and linked files are read as before. The platform code is in `D/native_path_*`. It is not confinement: a link made during the walk is not guarded against |
| C8, E1 · `125199c` | The new lint and runner controls | None in the driver. The corpus can expect NX0306 at a path alone: one error, that path, a null range, exit 1. Real case `fail/file_name_not_identifier`; 107 cases in 122 files. The pinned digest of the recovery fuzz test was recorded again, because the corpus is its input |
| C9, E4b · `1fb9090` | `NamesBodies.AGenericParameterShadows…`, two tests | A generic parameter shadows a package type, import or built-in of its name in expressions, after locals, parameters and receiver fields. What was NX0301, or a lookup in the shadowed type, is now deferred |
| C7, C9 E3, E4a, E4c · `8d57413` | Not a change: the new tests pin current behaviour | None. Built-in parameter types wait for slice 5 and modes for slice 8; interface values stay deferred until slice 5; array `impl`s stay outside the member namespace until slice 5, a temporary limitation |
| 7, measurement · `bbf457a` | The end-to-end time of `modules1000` and `imports1000`, 23 to 26% slower | None. `7179b43` asked about a link once for every source file. A regular file is no link, which the MSVC library knows from the folder listing, so only other entries are asked about |
| Review of the above · `5f1b13e`, `ff40a14` | `PackageCommand.SourceRootNameThatNoDirectoryCanHaveDoesNotExist` | Restores NX0003 for `source = "a*b"` and the like, which `7179b43` had turned into NX0001. The walk now asks about links only for folders and `.nex` names; no test can make that query fail for another file |

### The environmental failure

`NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails on the baseline and on every build since. The test is registered with `find_program(nex_powershell NAMES powershell pwsh)`, so it runs Windows PowerShell 5.1. On this machine every execution policy scope of that host is `Undefined`, which means `Restricted`, and it runs no script. PowerShell 7 here has `LocalMachine RemoteSigned`, and the same script with the same arguments under `pwsh` exits 0 and prints its summary. So the script and the harness work, and the test picks the stricter host. Nothing was changed: the registration is in `tests/unit/CMakeLists.txt`, which waits for slice 3, and the policy is a system setting. After the merge, `NAMES pwsh powershell` would make the test pass here.

### Link coverage

Junctions need no privilege, so the `nex_linked_*` and `nex_dangling_*` cases run on clang-cl, MSVC and MinGW GCC. They cover a linked default and configured root, a linked first and middle component, a linked argument, a link below the root, cycles, dangling links and a folder that cannot be listed. Symbolic links are **not** covered: creating one needs Developer Mode or elevation, neither is on, and neither WSL nor Docker is installed. The seven symbolic link unit tests skip, so directory and file symbolic links, on any library, and everything on Linux are unverified.

### Differential comparison

1,195 fixtures, 16,711 results each, compared byte for byte with the previous accepted version.

| Compared | Fixtures that differ | What differs |
|---|---|---|
| baseline → step 1 | `c2static`, `c2throws` (case and file) | The newly reported members of a static signature result, and the statuses that follow |
| step 1 → step 2 | `c1before` | The member of an inferred constant used before its declaration |
| step 2 → step 3 | `c1signature`, `c1length`, `c1imported` | The header diagnostic replaces the body ones; one deferral is resolved |
| step 3 → step 4 | `c4dup`, `c4enum`, `c4iface`; three unit fixtures | No second NX0303 and the body diagnostics are back. The three unit fixtures differ in the library snapshot only: the discarded members are no longer symbols, so later IDs shift |
| step 4 → step 5 | none | No fixture uses a drive-relative argument |
| step 5 → step 15 | none, after the rerun below | |
| step 15 → reviewed head `cc3522e` (clang-cl) | none | No fixture in the set has a nested `Result` on a static signature; its test is the evidence |

**Final version.** `bbf457a` against `cc3522e`, clang-cl: 150 results differ, all in three of the fixtures, each as a directory and as a file. Each is a ruling:

| Fixture | Ruling | Before → after |
|---|---|---|
| `c6bang`: `throw E.nope()()` | C6 | clean → NX0301 |
| `c6paren`: its `throw (E.nope())(1)` | C6 | clean → NX0301; the direct and one-call forms in the same file stay clean |
| `e4b`: `T.nope` where `T` is both a struct and a generic parameter | C9 E4b | NX0301 → clean, deferred |

clang-cl against MSVC, and both against the earlier build on the three fixtures of 100,000 files: no difference. No frozen fixture has a linked folder, so C3 is shown by its own tests only.

**Per step.** After the rulings, the steps that changed product code were built again from their commits and compared one by one with clang-cl: step 5, 8, 9, 11a, 11b, 12, 13, 14 and 15, on every fixture but the three of 100,000 files. No pair differs. Steps 10, 10b and 10c changed only tests and the corpus double.

**One result that depends on the machine.** The unit fixture with 100,000 duplicate members of a long name renders about 10 GB when the limit is off, so both builds end with status 70. In the step 15 run, made while other work held most of the memory, and again when the per-step captures ran three at a time, results said `internal error: bad allocation` where step 5 said that standard output could not be written. Rerun with memory free, step 5 and step 15 gave the same status and messages in turn. The behaviour is the same before and after the refactor and is listed under [remaining risks](#remaining-risks).

## Measurements

Three versions, built in Release with clang-cl and MSVC: the baseline `4261d7f`, the corrected version after step 5 (`9805fff`) and the final one (`e9f4166`). The six largest workloads of the audit, one warm-up, nine paired runs in alternating order, three allocation runs, and 95% bootstrap intervals of the median paired difference. Another session was building on the machine at times; a workload that a build overlapped was discarded and run again in a quiet gap. The check for builds runs between iterations, so a very short one cannot be ruled out.

Each cell is baseline / corrected / final, medians.

| Workload | Compiler | End-to-end, ms | Peak working set, MiB | Allocations in a run | Resolver heap peak, MiB |
|---|---|---|---|---|---|
| `names20000` | clang-cl | 55.7 / 57.7 / 57.1 | 18.48 / 18.50 / 18.46 | 180450 / 180450 / 180451 | 10.11 / 10.11 / 10.11 |
| `names20000` | MSVC | 60.4 / 61.9 / 63.0 | 18.47 / 18.49 / 18.44 | 180450 / 180450 / 180451 | 10.11 / 10.11 / 10.11 |
| `short20000` | clang-cl | 48.3 / 48.6 / 48.3 | 16.60 / 16.79 / 16.73 | 140449 / 140449 / 140450 | 8.89 / 8.89 / 8.89 |
| `short20000` | MSVC | 53.5 / 54.6 / 54.5 | 16.56 / 16.75 / 16.80 | 140449 / 140449 / 140450 | 8.89 / 8.89 / 8.89 |
| `modules1000` | clang-cl | 115.5 / 113.0 / 115.1 | 6.76 / 6.76 / 6.78 | 57552 / 57552 / 57553 | 0.86 / 0.86 / 0.86 |
| `modules1000` | MSVC | 113.8 / 115.7 / 113.4 | 6.77 / 6.75 / 6.75 | 57552 / 57552 / 57553 | 0.86 / 0.86 / 0.86 |
| `imports1000` | clang-cl | 104.4 / 105.7 / 104.0 | 6.73 / 6.71 / 6.73 | 51647 / 51647 / 51648 | 0.87 / 0.87 / 0.87 |
| `imports1000` | MSVC | 105.2 / 106.9 / 104.7 | 6.71 / 6.71 / 6.71 | 51647 / 51647 / 51648 | 0.87 / 0.87 / 0.87 |
| `errors20000` | clang-cl | 28.4 / 28.9 / 28.7 | 16.71 / 16.73 / 16.71 | 21417 / 21417 / 21418 | 10.84 / 10.84 / 10.84 |
| `errors20000` | MSVC | 29.9 / 29.9 / 29.7 | 16.84 / 16.75 / 16.72 | 21417 / 21417 / 21418 | 10.84 / 10.84 / 10.84 |
| `line2000` | clang-cl | 21.4 / 20.6 / 20.5 | 7.16 / 7.18 / 7.98 | 4396 / 4396 / 4397 | 1.20 / 1.20 / 1.06 |
| `line2000` | MSVC | 30.9 / 32.0 / 29.3 | 7.14 / 7.38 / 8.04 | 4396 / 4396 / 4397 | 1.20 / 1.20 / 1.06 |

- **No end-to-end time is more than 5% slower with confirmation,** in either block, and no improvement in speed is claimed.
- **Refactors (corrected to final).** End-to-end times are within noise. A run makes one more allocation (the report list's index). The resolver's heap peak is equal everywhere except `line2000`, where it fell from 1.20 to 1.06 MiB because the reports are freed once they are ordered. Peak working set on `line2000` first read higher for the final build (MSVC +9.4%, interval 1.1 to 13.1). That figure has two levels, about 7.3 and 8.2 MB, in all three versions; the repeat gave +0.8% and +0.7% with intervals across zero, so it is treated as noise.
- **Corrections (baseline to corrected).** The constant types are now found before the signature lengths, so the lengths phase costs more and the body phase less. On the constant-heavy `names20000` and `short20000`, which C1 is about, resolver time rose about 5% on MSVC (4.6% on `names20000` in the repeat; 5.2% on `short20000` in the first run, interval 3.7 to 6.9) and 2 to 5% on clang-cl. End to end it was +1 to +3% in the first run and +2 to +9% in the repeat (`short20000` MSVC +9.0%, interval 0.9 to 17.8, against +3.1% the first time), so a regression over 5% is not confirmed. Allocation counts, resolver heap peak and retained bytes are unchanged.
- **One unexplained phase figure.** Reading `errors20000` with MSVC took about 10 to 15% longer from the corrected version on, in both runs, about 0.15 ms of a 29 ms run. No code on that path changed in the corrections. It is not an acceptance metric and the end-to-end time does not move.
- **After the review fix.** A type read from a signature now carries one more flag, which raises the resolver's heap peak by 190 KB on `names20000` (+1.8%) and `short20000` (+2.0%) with the same allocation count. Counted with clang-cl; times were not measured again.
### Per step

The guard was then run for each step against the one before it: the same six workloads, both compilers, one warm-up, nine paired runs and three allocation runs, in one batch of eleven versions from step 5 to the version with the rulings.

| Compared | End-to-end, ms, range of the 12 median deltas | Over the 5% guard with an interval that excludes zero |
|---|---|---|
| step 5 → 8 | -2.9 to +4.0% | none |
| 8 → 9 | -13.0 to +3.3% | none |
| 9 → 11a | -4.4 to +1.7% | none |
| 11a → 11b | -7.5 to +4.1% | none confirmed; see below |
| 11b → 12 | -2.5 to +1.2% | none |
| 12 → 13 | -1.1 to +5.5% | `line2000`; see below |
| 13 → 14 | -2.9 to +1.6% | none |
| 14 → 15 | -2.8 to +1.3% | none |
| 15 → `cc3522e` | -1.9 to +5.8% | `line2000` and two phase peaks; see below |
| `cc3522e` → the rulings | -5.9 to +25.8% | `modules1000`, `imports1000`: fixed in `bbf457a` |

- **The folder walk.** `modules1000` and `imports1000` were 23 to 26% slower with the rulings, on both compilers. After `bbf457a`, measured again, they are -0.7 to +2.2% from `cc3522e` and -0.7 to +0.7% from step 5, every interval across zero.
- **`line2000`, 30 ms a run.** With MSVC its time moves between about 35.5 and 38.5 ms from one version to the next, down as often as up. Step 13 read +4.9% and then +5.9% (interval 1.6 to 8.4) in a repeat; clang-cl read +5.5% and then -1.4%. From step 5 to the version with the rulings it is -5.1% with MSVC and -1.3% with clang-cl, so nothing accumulates. It is recorded as unexplained and not acted on.
- **`line2000` peak working set** at step 11b has the two levels described above; the repeat gave +2.7% with an interval across zero.
- **Release phase.** From step 11b the release phase frees much less, because the reports are already freed by then.
- **Phase peaks after `cc3522e`.** The flag of `d560eb7` raises the peak inside the lengths or body phase by 14%, 8 to 160 KB. The peak of the whole resolve phase rises by 1.1 to 2.0%. It is the cost of a correctness fix.

## Rejected experiments

None. No optimization was tried: all of them wait for slice 3.

## Owner decisions

All seven choices are ruled and applied; see [the owner's rulings](#the-owners-rulings-steps-6-and-7-c7-to-c9).

One hypothesis stays apart, with nothing changed. By reading the code only: package counts narrow to 32 bits, which needs more than 4 billion entries, and an enumeration error is one NX0001 at the source root, whichever entry failed. No synthetic ID boundary or error double was built, because each needs a new seam in the product. No limit and no diagnostic was added. If wanted, decide the failure code first and add the seam with the checked narrowing.

## Merge of `main`

On 20 December 2026, on the owner's word, `main` (`8025000`) was merged into this branch. It holds slice 3 (pull request 10) and a `clang-tidy` fix (pull request 11). Twelve files conflicted, because pull request 11 and this branch had fixed the same findings in their own ways.

| Files | Resolution |
|---|---|
| `compiler/names/bodies.cpp` | The parameter order of `main` for `generics_of` |
| `compiler/names/{context,cycles}.cpp` | The branch's. The code that `main` fixed in `context.cpp` had moved to `messages.cpp` and `report_list.cpp` |
| Seven test files under `tests/unit` | The branch's. The changes of `main` there are refactors of the same code and one added assertion that the branch also has; no test name is lost |
| `tests/e2e/corpus_double.cpp`, `docs/contracts/cpp-style.md` | The branch's functions, with the suppression and the documentation of `main` |

| Check on the merged tree | Result |
|---|---|
| Debug and Release with clang-cl, MSVC and GCC | 0 warnings. 1,636 tests (the 1,627 of the branch and 9 new ones of `main`), 1 failure (environmental), 8 skips, 7 with GCC |
| Tests off | Configures and builds |
| `format-check` | Passes |
| `tidy`, full pass | No finding. `clang-tidy` ran out of memory on `depth_test.cpp` while a capture of the 10 GB fixture ran beside it; that file passed on its own |
| Outputs against the version before the merge | Identical on the 1,195 frozen fixtures with clang-cl and MSVC, and on the large ones with clang-cl (the MSVC large ones were not repeated). The only differences were on the 10 GB fixture, which runs out of memory when anything runs beside it; run alone, the versions before and after agree |
| Review of the resolution, fresh Claude Sonnet 5.5 agent, read-only | Nothing lost and no semantic conflict; two stale sentences of this record, corrected |

The measurements above are of the branch before the merge. The plan asks for a new baseline after slice 3, which comes before any optimization.

## Steps 16 to 25

Not started. Slice 3 is now in the branch, so it no longer blocks them: the test registration and file splits (16), the frontend-facing headers and the shared NX0105 wording (17), the optimization experiments (18 to 24) and the close (25).

## Branch review

Two reviews, each by a fresh Claude Sonnet 5.5 agent, read-only. The second, of the commits for the rulings, found that `source = "a*b"` had started to give NX0001 and that the walk asked about files that do not matter (`5f1b13e`), and stale sentences in the documents (`ff40a14`).

The first covered the whole branch up to then. The project routes this to Codex, which has no command line on this machine. It found nothing important and two minor issues, both fixed above: a `Result` inside a `Result` on a static signature lost its type (`d560eb7`), and the corpus double wrapped a standard header (`cc3522e`). It did not read the body, collect and generic test diffs of steps 10b and 10c line by line.

## Verification

At `bbf457a`, after the last code change. Every build and test tree is outside the checkout.

| Check | Result |
|---|---|
| clang-cl Debug and Release, warnings as errors | 0 warnings. 1,627 tests, 1 failure (environmental, see step 0), 8 skips |
| MSVC Debug and Release | 0 warnings. 1,627 tests, the same failure and skips |
| GCC 15.2 (MinGW) Debug and Release | 0 warnings. 1,627 tests, the same failure, 7 skips |
| Tests off (MSVC Release, no vcpkg) | Configures and builds, 0 warnings |
| `format-check` | Passes |
| `tidy`, pinned 23.1.7 | A full pass after the rulings and their review fixes: no findings. `bbf457a` came later and changes one file, which passed on its own |
| Corpus and gate controls | Run inside every CTest run above; all pass |
| Differential of the final version | See [differential comparison](#differential-comparison) |

An earlier full `tidy` pass, before the rulings, found 8 findings (the audit had 54), fixed in `e9f4166`.

Not covered: the symbolic link tests (no privilege on this machine), the test that the execution policy stops, and Linux.

## Remaining risks

- **Slice 5 overlaps.** `ultraflow/slice-5` starts from the same `main` and changes 28 files that this branch also changes, 14 of them in `compiler/names`. Whichever merges second has conflicts to resolve, and some of its code now lives in new files (`messages`, `report_list`, `alias_chain`).
- **Unbounded output.** With `--max-errors=0` the output is built in memory, about 10 GB for 100,000 diagnostics with very long names, and ends with status 70. It did before this work and was not changed.
- **Symbolic links** are unverified on every library (C3).
- **Measurement harness.** The first copy of the external tools was deleted by something outside this work on 20 December 2026. They were written again from the session log, and the per-step figures come from the rewritten ones.
