# Slice 8 refactor: plan

**Status** · Approved, 29 December 2026: the owner said to accept the spec and plan without a further stop. Revised after an independent design review. Steps 1 to 7 and the code and document parts of step 8 are built and checked (29 December 2026): see [Results](#results). The measurement (M) found no case slower than the limit, and an independent review of the branch found no code defect: see the [change record](../changes/slice-8-refactor.md). Spec, with the open questions: [2026-12-29-slice-8-refactor](../specs/2026-12-29-slice-8-refactor.md).

## Approach

Pin the thin behaviour. Then freeze the baseline and prove that the inputs can see a fault. Then move shared types and small rules to one place, find the facts of a graph once, and split the two large files along the parts that they already have. Each step moves code or changes it, but not both where that can be avoided.

Rejected:

- **One generic solver for the five walks.** They differ in direction, stop rule and queue, and a mistake there accepts an unsafe program.
- **One walk for mutability, moves and loans.** It changes the ranks and the order of findings, which are contracts.
- **Split first, build the comparison later.** The tests alone do not pin the exact cleanup plan or every tie.
- **Take in `flow/` or `compiler/lower/`.** Slice 7 owns the first. Leaving the second alone shows that the interface held.
- **Split `cleanup.cpp`, or rewrite `Matching` for speed.** There is little gain in the first and no measurement for the second.

## Constraints

- Release presets only. `clang-cl-release` with `-j 2`, as slice 7 builds at the same time. At most 6 jobs over all sessions. Debug, GCC or every preset needs the owner's yes.
- `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails before this work. Any other failure is ours.
- No push or pull request without the owner's yes. Never a bare `git stash`.
- No new `NOLINT`; `ownership/` has none today.
- `compiler/analysis/CMakeLists.txt` and `tests/unit/CMakeLists.txt` are shared with slices 6 and 7. Change only the `ownership` lines.

## Contracts

**B, same bytes.** Run the baseline and the candidate `nex` on every input and compare stdout, stderr and the exit code.

- Modes: text and `--json`, each at `--max-errors` 1, 2, 3, with no option (the default) and with no limit. At least one input has more errors than the default. Also `--emit=interface`, `--emit=cfg` and `--emit=ir`.
- Inputs: the conformance corpus, both revisions of a case included; every shape of `bench/compiler/gen.mjs` at a small size; the programs of the seven `ownership_*` tests; and new programs for the shapes that `gen.mjs` lacks: stores through a `ViewMut`, storing calls, `x = f(x)`, and packages of several modules.

**D, same dump.** One tool, built from the same source against each tree. It uses only `analysis.hpp`, `flow/flow.hpp`, `ownership.hpp` and `cleanup.hpp`. For each package it prints:

- the result of `check` at limits 1, 2, 3, 5 and none, with the end of each span
- both counters of `count_rejections`, and its diagnostics
- for each graph of an accepted package, generic bodies and field defaults included: `before` and `old_value` at every point, and `flagged`

D also prints how many packages reached `ownership::check`, the diagnostics for each code and the number of accepted graphs, so that a package that stops at an earlier stage does not pass as "no difference".

D is needed as `--emit=ir` does not show the plan of a generic body or of a function that is not lowered.

Neither B nor D sees the hand-built `Draft` graphs of the unit tests, which no source text lowers to (`ownership_moves_test.cpp:763` onward, `ownership_places_test.cpp:300-343`, `ownership_cleanup_test.cpp:750-841`). Those tests are a required check of step 4 (`cleanup.cpp`, a run entered twice) and step 5 (`check_moves`).

**G, gate.** A build with no warning, `format-check`, the tests named in the step, then `ctest --preset clang-cl-release -j 2 -LE slow`. The full suite and `tidy` run once, in step 8.

**M, measurement.** Slice 5's method: the two trees in turn on one pinned CPU, at least 15 pairs, thread cycles, paired differences. Only on a quiet machine, agreed with the other sessions.

Any difference in B or D rejects the step. It is reverted, not explained away. After a merge from `main` or slice 7, build the baseline again from the merge base plus that merge, without the steps of this plan, and repeat B and D.

## Steps

Costs are relative: S, M, L. Unless a step says otherwise, its check is B, D and G, and it is undone by reverting its commit.

### 1. Baseline and comparison · M

- **Prerequisites:** approval and step 2, so that the new test programs are among the inputs. The tools may be written earlier.
- **Writes:** nothing in the repo. Tools, inputs, binaries and results go to a folder of their own outside it.
- **Exclusive:** the build directory; the machine while M runs.
- **Change:**
  - Look first at slice 7's tools in the shared notes folder and slice 6's in `bench/compiler/`. Reuse what compares output. `run.mjs` and `runq.mjs` only time, and need builds that are not committed.
  - Keep binaries of a clean tree of a0de373, with none of the changes that step 2 makes and undoes. Build the tools of B and D.
  - Export the programs of the unit tests with their helpers. `tests/unit/analysis_fixture.hpp` is where they all pass, so a copy of it outside the repo can write them out. That file was not read for this plan; confirm it.
  - Record the baseline of M for whole runs and for `ownership::check` alone, and the smallest effect that M detects.
- **Check:** baseline against baseline is identical. Each of these controls must be caught, from a throwaway build or an edited output:
  - one byte of a message; two diagnostics swapped; a changed exit code
  - the end of one span; the count of a note
  - one counter
  - one `Held` value, two drops swapped, one flagged item missing
  - one `Outlived` finding suppressed in the checker
  - a candidate made slower on purpose, for M

  Those controls test the comparer. To test the inputs, plant one fault at a time in a throwaway build; B or D must catch each on the real input set:
  - `Liveness`: the comparison of a definition with a use (`holders.cpp:109`)
  - `Maker`: one meeting version dropped
  - `Matching`: the `stored` edge (`:1214-1217`), and the bindings-first partition (`:1149`)
  - `Spreading`: the `first == kBatch` guard (`:1651`)
  - `NextUses`: `has_def_after`
  - `Cover`: `overlaps_any`, and the step to the next batch
  - `MovedAnalysis` and `HeldAnalysis`: a wrong bit past value 64
  - `DropOrder`: one sort key

  Where a fault survives, add an input before the step that touches that code.
- **Stop:** if a control or a planted fault is missed, no later step starts.
- **Result (29 December 2026):** every comparer control was caught. Inputs: 1,417, of which 1,351 packages reach `ownership::check`. Four planted faults are caught by nothing, and are judged, by reading the code and without proof, to give the same output for every source program:
  - `Liveness` with `>` for `>=`: in the tracks of a local, a use and a definition are never at one point.
  - `has_def_after` false, or with `>=`: a view that is live at an access has no new value before its next use.
  - `DropOrder` without `+ joined`: the drop that the tie concerns is empty, and left out of the plan.

  A stronger fault at each of the three places is caught, so this does not stop the plan. `has_def_after`, the comparison in `Liveness` and `made_by` are moved unchanged or not touched, which review checks. D also needs the parser, name resolution and the package loader; B runs the unit programs through `nex::run_check`. The baseline of M is recorded in step 8, on a quiet machine.

### 2. Pin the thin behaviour · M

- **Prerequisites:** approval. It comes before step 1, in the same worktree, so the two never run at once.
- **Writes:** `tests/unit/ownership_loans_test.cpp`, `tests/unit/ownership_places_test.cpp`, `tests/unit/ownership_cleanup_test.cpp`. No new file, so `tests/unit/CMakeLists.txt` is not touched.
- **Change:** read the seven tests in full, then add a test for each gap of the spec that is real:
  1. Two modules, with errors of different checkers in different functions, at limits 1, 2 and none: order, count and place of the note. The order inside one module is pinned already (`ownership_moves_test.cpp:725-747`).
  2. One function with NX0201, NX0202, NX0205 and NX0209: every message and related place, with no limit and at a limit that cuts between them.
  3. Two findings that begin together and end apart, at the limit: the whole span of the note. If no program can do this, record that instead.
  4. Over 256 conflicts and moves at limit 1: the count.
  5. A plan of 130 values, held, maybe held and empty: all of `before` and `flagged`, at both sides of 64 and 128. Not slow.
- **Check:** the tests pass on the unchanged compiler. Each fails with a small change made in the code that it guards, which is then undone. G. A test that fails on the baseline is a finding for the owner; its expectation is not bent.

### 3. Shared types in `findings.hpp` · S

- **Prerequisites:** 1, 2.
- **Writes:** create `compiler/analysis/ownership/findings.hpp`; modify `compiler/analysis/ownership/{moves.hpp,moves.cpp,places.hpp,places.cpp,loans.hpp,loans.cpp,mutability.hpp,mutability.cpp,events.hpp,events.cpp,ownership.cpp}`, `tests/unit/ownership_{moves,places}_test.cpp`.
- **Change:** move `Violation`, `Findings`, `keep_first` and `ViewTypes` as they are. Move `leave_out` (`moves.cpp:488`) beside `keep_first`, with a comment that says why the two are not one. `moves.hpp` includes the new header. The two tests that name `Findings` or `Violation` include it directly too, or `misc-include-cleaner` fails them in step 8. Fixes problem 3.
- **Check:** as usual, with `-R "^Ownership"`.

### 4. Small rules, once · S

- **Prerequisites:** 3.
- **Writes:** modify `compiler/analysis/ownership/{walk.hpp,findings.hpp,ownership.cpp,events.cpp,holders.cpp,loans.cpp,moves.cpp,mutability.cpp,roots.hpp,roots.cpp,cleanup.cpp}`.
- **Change:**
  - `Point` gets a defaulted `<=>`, which orders by block and then by place, as the pairs do now.
  - `walk.hpp` gets the key of a span, the batch size, `bit_of` (locals named `bit` exist at `moves.cpp:105` and `cleanup.cpp:467`) and the path through an element.
  - `mutability.cpp` uses `is_shared_view` of `roots.hpp`. It must not include `holders.hpp`, whose `detail::Access` clashes with `flow::Access`.
  - `findings.hpp` gets the name of a callee.
  - Fixes problems 5 to 8.
- **Limits:** compare both copies for every input before joining them. Where they differ in any case, keep both and note it. Do not touch a sort: stable stays stable, and `unique` keeps the first. Do not join `Roots::kind_at` with `type_of` (`mutability.cpp:145`); one gives a kind and the other a type.
- **Check:** as usual, with the `Draft` test of `OwnershipCleanup`. In review, each changed sort key has its old and new order side by side.

### 5. The facts of a graph, once · S

- **Prerequisites:** 4.
- **Writes:** `compiler/analysis/ownership/{walk.hpp,walk.cpp,ownership.cpp,loans.hpp,loans.cpp,moves.hpp,moves.cpp,mutability.hpp,mutability.cpp}`.
- **Change:** a `GraphFacts` in `walk.hpp` with the reached blocks and the edges. `findings_of` makes it once and hands it to the three checkers, and `Loans` keeps a reference.
  - This adds no work to a check: `Loans` always finds both today (`loans.cpp:1029-1034`), even for a graph with nothing to report.
  - The four-argument `check_moves`, which the tests call, builds the facts and passes them on. It may then find edges that it does not need, on test graphs only.
  - `plan_cleanup` keeps finding its own. It runs in another command stage, on another walk of the graphs.
  - Fixes problem 4.
- **Limits:** the facts outlive every checker in `findings_of`. `ownership.cpp:144-175` keeps its statements and their order.
- **Check:** as usual. Then the slow tests once, `-R "^OwnershipScaling"`, as this is the one step that changes what is computed.
- **Conflict:** textual with slice 7 only if it changes `flow::reachable` or takes up `flow::Checker` at `ownership.cpp:151`.

### 6. Split `holders.cpp` · M

- **Prerequisites:** 5.
- **Writes:** create `compiler/analysis/ownership/{liveness.hpp,liveness.cpp,versions.hpp,versions.cpp,spread_order.hpp,matching.hpp,matching.cpp,next_uses.hpp,next_uses.cpp,handovers.hpp,handovers.cpp}`; modify `compiler/analysis/ownership/{holders.hpp,holders.cpp}`, `compiler/analysis/CMakeLists.txt`.
- **Change:** move whole classes along the marks in the file.

| New file | From `holders.cpp` |
|---|---|
| `liveness` | `Liveness` (91-172) |
| `versions` | `frontiers_of`, `Maker` (179-921) |
| `spread_order.hpp` | `SpreadOrder` (929-984), whose constructor is a template |
| `matching` | `Bits`, `Reach`, `Matching` (989-1388) |
| `next_uses` | `NextUses` (1393-1560) |
| `handovers` | `Spreading` (1566-1721) |
| `holders.cpp` | The members of `Holders`, `Way`, `Ways` and the evidence (1727-2006) |

  Each new header offers as little as its users need. `Matching`, `Spreading` and `Maker` stay in unnamed namespaces behind a function; that of `Maker` returns its five results in a struct. `next_uses.hpp` offers `Start` and `NextUses`, which `Holders::next_uses` keeps across batches. `in_track`, `in_block` and `is_exit` have users in several files, so they go beside `Track` in `holders.hpp`. `Liveness` has two users, so it is a class in its header, with its small queries inline. The types in `holders.hpp` stay there. Fixes problem 1.
- **Limits:** a pure move: no renamed member, no changed loop. These orders decide which holder is reported and must survive: insertion of holders, bindings before others (`holders.cpp:1149`), the lowest bit (`:1357`, `:1704`), and the nearest evidence first (`:1844-1868`, `:1889-1962`).
- **Check:** as usual, with `-R "^Ownership"` and the slow scaling tests once. `git diff --color-moved=dimmed-zebra` shows only moved lines, headers and wrappers; the reviewer reads the rest.
- **Conflict:** with slice 7 if it renames anything in `dominators.hpp` or `mentions.hpp`.

### 7. Split `loans.cpp` and type `Late` · M

Two commits, so that a move and a change are reviewed apart.

- **Prerequisites:** 5. Does not need 6, as `holders.hpp` keeps its interface.
- **Writes:** create `compiler/analysis/ownership/{loan_scan.hpp,loan_scan.cpp,loan_cover.hpp,loan_cover.cpp,loan_reports.hpp,loan_reports.cpp}`; modify `compiler/analysis/ownership/{loans.hpp,loans.cpp}`, `compiler/analysis/CMakeLists.txt`.
- **7a, move:** `loan_scan` takes `Loan`, `Clash`, `Passed`, `Scan` and their helpers (55-481). `loan_cover` takes `Cover` and `Nested` (487-744). `loan_reports` takes `name_of`, `rank_of` and `Reports` (748-920). `loans.cpp` keeps what outlives its owner, `apart_from_views` (922-952) and `Loans`. `instruction_at`, `contains` and `name_of` are used across these files, so a header declares each. Fixes problem 2.
- **7b, types:** `Late` holds a `std::variant` of the handover and the ended block, in place of two optionals. Fixes problem 10. Problem 9 is left: a typed index would still make `explain` choose by code (`loans.cpp:1237-1243`), and would put a detail of loans into `findings.hpp`.
- **Limits:** `late_` is filled in the order other origins, handovers, ended blocks (`loans.cpp:1083-1111`), and the reports in that order too. `Scan::take_all_accesses` works once, before `accesses` is read. `explain` runs only on what the merge keeps, as it is linear in the graph.
- **Check:** as usual after each commit, with `-R "^Ownership"`. Gap test 2 of step 2 covers 7b directly. If 7b does not read better in review, drop it alone.

### 8. Close · M

- **Prerequisites:** 6, 7.
- **Writes:** `docs/architecture.md` (the `nex_analysis` row and the `ownership/` files), `docs/decisions/0035-ownership-checker-structure.md` (number to confirm), `docs/changes/slice-8-refactor.md`, the results in this plan; and fixes that `tidy` asks for in the files of steps 2 to 7.
- **Exclusive:** the build directory; the machine while M runs.
- **Change:** documents, then the final checks on the final tree:
  1. B and D over all inputs, at larger sizes of the `gen.mjs` shapes too.
  2. `cmake --build --preset clang-cl-release -j 2 --target tidy -- -k 0`, then G again if it led to a change.
  3. `ctest --preset clang-cl-release -j 2`, slow tests included, once.
  4. The tests of `clang-cl-native`, if that toolchain is set up. Without it, equal IR is the proof, as the native backend is not changed, and the report says that native output was not run.
  5. M against the baseline. For a loss over the limit, compare the commits of steps 5, 6 and 7 to find the cause, and fix or revert that one.
  6. An independent review of the branch in critical mode, with probe programs in both directions: unsafe ones stay rejected and valid ones stay accepted.
- **Check:** the acceptance list of the spec.

## Order and groups

```text
2 ── 1 ── 3 ── 4 ── 5 ─┬─ 6 ──────┬─ 8
                       └─ 7a ─ 7b ┘
```

- 6 and 7 write different sources and share only `compiler/analysis/CMakeLists.txt`. In parallel they need two worktrees, one writer for that file at the merge, and shared job limits. One after the other is simpler and is recommended.
- 6 and 7 must be checked together once both are in, with B, D and the scaling tests. A split can change what is inlined in each.
- Everything else runs in order.

## Risks

| Risk | How it shows | Way back |
|---|---|---|
| An unsafe program is accepted | B and D over the rejecting cases and unit programs; the control with a suppressed finding; probes in step 8 | Revert the step. Steps 6 and 7 revert on their own; 3 to 5 in reverse order, after 6 and 7 |
| Another holder, span or tie is chosen | D compares whole spans at several limits; gap tests 2 and 3 | Revert, and pin the case before trying again |
| The cleanup plan changes, so a value is dropped twice or never | D over every point; `OwnershipCleanup`; equal IR | Revert the step. Only steps 4 and 8 may touch `cleanup.cpp` |
| The error path for a graph that does not verify breaks, with no test to show it | Review of `ownership.cpp:144-175` in steps 3 to 5 | Revert |
| A reference outlives the shared facts | Review of `findings_of` in step 5; no sanitizer run is planned, as it needs another preset | Revert step 5 alone |
| Slice 7 changes numbering, order or spans | B and D after the merge, with the baseline frozen again | Report to slice 7; do not adapt here silently |
| Conflicts in the shared `CMakeLists.txt` or `architecture.md` | The merge | Keep to the `ownership` lines; architecture only in step 8 |
| Slower code after a split | Scaling tests in 5 and 6; M in step 8 | Put the small query back inline, or revert the split |
| Output that no input shows changes | Not detected. The inputs are the limit of B and D | Reduced by pure moves and by review of what is not a move |

## Decisions that need an ADR

One: the structure of the ownership checker (step 8). If the owner prefers none, `docs/architecture.md` says the same in a paragraph, and the reason that the walks stay apart goes in `walk.hpp`.

## Results

Checked on 29 December 2026 on Windows x86-64, on the code of commit a054739, with at most 2 jobs. The baseline is a0de373.

| Check | Result |
|---|---|
| B and D, the inputs of step 1 | 1,417 packages, of which 1,351 reach `ownership::check`. D: none different or abnormal. B: 18,421 runs, none different or abnormal |
| B and D, larger sizes | 71 packages from `gen.mjs`: the shapes that the checker walks at 500 and 1,000, the others at 100 or less (`deep` 10, `nested` 6, `mixed` 60, `modules` 30). 67 reach `ownership::check`. D: none different. B: 923 runs, none different |
| Build and `format-check`, `clang-cl-release` | Passed |
| `tidy` | One run over every source reported seven findings in files of steps 2 to 7: four unused includes, one static member read through an instance, and two tests over the complexity limit. All are fixed with no `NOLINT`, and the changed files were checked again |
| `ctest --preset clang-cl-release -j 2`, slow tests included | 3,168 tests: one failed, `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, which failed before this work. Nine skipped |
| `ctest` of `clang-cl-native` | 3,442 tests: the same one failed. Eight skipped |

No file under `compiler/analysis/flow/` or `compiler/lower/` changed, and no line of a test that the baseline had was changed or removed.

The ADR is [0040](../decisions/0040-ownership-checker-structure.md), not 0035: on this machine other checkouts hold uncommitted records numbered 0035 to 0039.
