# `nex check` performance baseline

**Measured on 23 December 2026. The targets are proposed, not agreed.** Compiler code of `main` at `3b1ef7e`, built with clang-cl 23.1.7 Release from a copy of the sources, on a Ryzen 5 5600 pinned to one CPU. Another session was sometimes building on the machine. The programs are generated and repetitive. The generator and runner are in [bench/compiler](../../bench/compiler); raw rows and the phase instrumentation are not committed.

## Totals

| Program shape | Lines | Time | Peak memory | ms / 10k lines | MB / 10k lines | Time exponent |
|---|---:|---:|---:|---:|---:|---:|
| Mixed ordinary code | 80,800 | 581 ms | 59 MB | 71 | 6.5 | 1.02 |
| Many functions | 208,001 | 1,263 ms | 146 MB | 61 | 6.7 | 1.01 |
| Many types | 176,002 | 734 ms | 92 MB | 42 | 4.9 | 1.06 |
| 800 modules | 89,559 | 709 ms | 76 MB | 78 | 7.6 | 1.00 |
| Locals, views and moves in one function | 56,007 | 364 ms | 97 MB | 65 | 16 | 1.08 |

An exponent of 1.0 is linear: the cost doubles when the program doubles. 2.0 is quadratic.

## Phases, mixed code

Types, including generic bodies, 25%; graph building 20%; graph verifier 17%; loans 13%; names 10%; moves 5%; lexing and parsing together under 5%.

## Growth that is too fast

| Case | Time at 1,000 / 2,000 / 4,000 / 8,000 | Exponent |
|---|---|---:|
| `var` views given to each other inside a loop | 0.11 / 0.37 / 1.37 / 5.36 s | 1.98 |
| Field stores into one view-holding struct, on branches | 0.04 / 0.11 / 0.36 / 1.31 s | 1.98 |

A profile puts 90 to 96% of both in `Matching::find_roots` and `Matching::reach` (`compiler/analysis/ownership/holders.cpp`). The likely reason, not proven, is that holders are handled 64 at a time and each batch walks the whole connected set again. [ADR 0020](../decisions/0020-loan-checking.md) accepts the second case; the first is not in its list.

## Constant costs

- Heap traffic is 38% of the time: 70 allocations per source line, most of them in one place, the verifier.
- `std::map` and `std::set` lookups are another 23%.
- The verifier checks the compiler's own graphs in every Release run, at 17%.
- Dominators, reachability and edge lists are computed more than once per graph.

## Proposed targets

| Measure | Now | Target |
|---|---|---|
| Mixed code, time per 10k lines | 71 ms | 50 ms or less |
| Mixed code, peak memory per 10k lines | 6.5 MB | 5 MB or less |
| One large function, peak memory per 10k lines | 16 MB | 12 MB or less |
| Allocations per line | 70 | 35 or less |
| Whole-run exponent, ordinary shapes | up to about 1.15 | 1.10 or less |
| Any phase over 5% of a run, exponent (loans excluded) | up to 1.42 | 1.25 or less |
| Memory exponent | up to about 1.09 | 1.10 or less |
| Loop of views, 4,000 variables | 1.37 s | 300 ms or less, or a documented limit |
| Any other shape | | no more than 5% worse |

Not covered: loans through call results, which are not checked yet, and the known quadratic cases in the backlog. The targets are a judgement; none is shown to be reachable.

## Target ladder

The owner agreed to the targets above on 23 December 2026, and asked that each be lowered once it is met. The next step for each, chosen then:

| Measure | First target | After it is met |
|---|---|---|
| Time per 10k lines | 50 ms | 40 ms |
| Peak memory per 10k lines | 5 MB | 4 MB |
| One large function, memory per 10k lines | 12 MB | 9 MB |
| Allocations per line | 35 | 20 |
| Loop of views, 4,000 variables | 300 ms | 150 ms, met in round 2 at 125 ms; next 80 ms |

Work on a measure stops when two rounds in a row gain less than 5% on it, or when the next gain needs a design decision. Every round must leave diagnostics and `--emit` output unchanged, pass the tests and pass `format-check`.

## Round 1

Changes in the control-flow graph code and name scopes; diagnostics and `--emit` output were byte-identical over 486 programs. clang-cl Release, one CPU, medians of 9 runs.

| Program | Time before, after | Allocations per line before, after |
|---|---|---|
| Mixed, 80,800 lines | 583, 521 ms | 70.1, 51.4 |
| Many functions | 1,287, 1,149 ms | 68.2, 47.1 |
| Many types | 732, 689 ms | 44.2, 35.2 |
| 800 modules | 708, 659 ms | 74.7, 55.3 |
| One large function | 368, 292 ms | 47.5, 22.5 |

Peak memory did not move. Quick tests: 1 of 2,358 failed, `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, because this machine's PowerShell policy blocks its script. Slow tests, other compilers and tidy have not run.

## Round 2

On 9982e47, with round 1 kept. `check --json`, text and `--emit` output was byte-identical over 487 programs, and 592 further runs over ownership programs (216 with errors) had no difference. clang-cl Release. Another session was running tidy during the timings, so only times taken side by side compare.

The holders of views are now spread in one order, each before those that it leads to (`SpreadOrder` in `holders.cpp`), instead of last in, first out. One run each:

| Program | 4,000 before, after | 8,000 before, after | 16,000 before, after |
|---|---|---|---|
| `var` views given to each other in a loop | 1.4, 0.18 s | 5.6, 0.34 s | 34, 2.3 s |
| Stores through one `ViewMut` on branches | 1.9, 0.31 s | 7.0, 0.95 s | 34, 3.1 s |

The reports of what outlives its owner gained as much (8,000 views: 3.2 to 0.42 s, and 16.6 to 1.4 s with 8,000 errors, part of that from no longer building a list of sources for each holder). What is left in the loop of views at 16,000 is mostly `Holders::live_at`.

Also kept: the verifier keeps what an instruction takes in one array and builds its payload maps only for graphs that move a payload; `reachable` makes no list per block. Neither moved the time of the mixed program by more than noise.

Tried and not kept:

- Sparse tables for the targets and paths of expressions: peak memory 10% lower for mixed code, 19% for many functions, 9% for one large function. They change files that another change owns for now.
- `shrink_to_fit` on the instruction lists: no change in peak memory.
- One dominator tree for the verifier and the holders: not built. All dominator work is 1.0 to 1.9% of a run, so at most half of that could go.

Peak memory of one large function is held mostly by instructions (112 bytes each), loans, the type tables of expressions and the parsed expressions; of mixed code by those tables, the symbols and uses of names, the parsed tree and the paths. The memory targets need those layouts changed: a design change, not tuning.

Times after round 2, medians of 7 runs (9 for mixed code) side by side:

| Program | 9982e47 | Round 1 | Round 2 | Peak memory, 9982e47 and now |
|---|---:|---:|---:|---|
| Mixed, 80,800 lines | 568 ms | 525 ms | 515 ms | 58, 58 MB |
| Many functions | 1,669 ms | 1,300 ms | 1,311 ms | 145, 144 MB |
| Many types | 1,258 ms | 1,165 ms | 1,131 ms | 91, 91 MB |
| 800 modules | 838 ms | 713 ms | 730 ms | 75, 75 MB |
| One large function | 417 ms | 320 ms | 302 ms | 95, 91 MB |
| Loop of views, 4,000 variables | 1,303 ms | 1,438 ms | 125 ms | 38, 37 MB |

Against the first targets: the loop of views meets 300 ms and the next step, 150 ms. Mixed code is at 64 ms per 10k lines (target 50), 7.2 MB per 10k lines (target 5; 9982e47 itself needs more than the 6.5 of the first baseline) and 47.5 allocations per line (target 35). The large function is at 16 MB per 10k lines (target 12) and 20 allocations per line.

Quick tests of the Release build: only `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails, as before. The `OwnershipScaling` and `FlowScaling` tests and `format-check` pass. tidy and other compilers have not run.

Next after round 2: the sparse tables once the files are free; loan evidence and `live_at`, which lead the runs with many errors and with large loops; file reading, 15% of the mixed profile; then the layouts above.

## Round 3

On 9982e47, with rounds 1 and 2 kept. Less heap traffic in the control-flow lowering, the verifier, the type and Result checks and the name walk. The verifier takes the lists of a small graph from a buffer on the stack. Nothing changed in ownership, which slice 8 part 3 is editing.

clang-cl Release, medians of 9 runs side by side, no other build running:

| Program | 9982e47 | Round 2 | Round 3 | Allocations per line | Peak memory, round 2 and 3 |
|---|---:|---:|---:|---:|---:|
| Mixed, 80,800 lines | 568 ms | 503 ms | 459 ms | 34.0 (was 47.5) | 57.9, 58.1 MB |
| Many functions | 1,239 ms | 1,076 ms | 956 ms | 26.0 | 144.5, 144.5 MB |
| Many types | 705 ms | 644 ms | 597 ms | 23.4 | 91.0, 91.1 MB |
| 800 modules | 694 ms | 618 ms | 573 ms | 37.3 | 74.9, 74.9 MB |
| One large function | 349 ms | 274 ms | 270 ms | 16.8 (was 20) | 91.4, 91.3 MB |
| Loop of views, 4,000 variables | 1,206 ms | 114 ms | 113 ms | 31.7 | 37.3, 37.4 MB |

Mixed code meets the first target for allocations (35) and is at 57 ms per 10k lines (target 50). Peak memory did not move, for the third round, so work on the memory targets stops until a layout changes.

The 15% that the earlier profile gave to reading the source file was mostly the antivirus scan of a file that had just been written. A later run reads and lexes 1.7 MB of comments in about 15 ms, so the loader was left alone.

`check --json`, text and `--emit` output was byte-identical to 9982e47 over 3,409 runs and 592 runs over ownership programs. Release tests without the `slow` label: only `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails, as before. The scaling tests and `format-check` pass. tidy and other compilers have not run.

## Round 4

On 71e5bc9, which adds the exact-instance cut, with rounds 1 to 3 kept. The sparse tables for the targets and paths of expressions, from round 2, are in.

clang-cl Release, 71e5bc9 against round 4, medians of 9 runs side by side (15 for mixed code):

| Program | Time, 71e5bc9 | Time, round 4 | Peak memory, 71e5bc9 | Peak memory, round 4 |
|---|---:|---:|---:|---:|
| Mixed, 80,800 lines | 563 ms | 443 ms | 57.7 MB | 52.0 MB |
| Many functions | 1,227 ms | 871 ms | 144.5 MB | 117.6 MB |
| Many types | 707 ms | 595 ms | 91.0 MB | 86.0 MB |
| 800 modules | 672 ms | 564 ms | 74.8 MB | 72.5 MB |
| One large function | 377 ms | 268 ms | 95.1 MB | 86.2 MB |
| Loop of views, 4,000 variables | 1,249 ms | 114 ms | 37.5 MB | 35.2 MB |

Mixed code is at 55 ms per 10k lines (target 50) and 6.4 MB per 10k lines (target 5). The large function is at about 15 MB per 10k lines (target 12). Allocations were not counted in this round.

`check --json`, text and `--emit` output was byte-identical to 71e5bc9 over 3,416 runs and 592 runs over ownership programs. Release tests without the `slow` label: only `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails, as before. `format-check` passes. tidy and other compilers have not run.

## On 858616a, with slice 8 complete

Rounds 1 to 4 apply to 858616a with one conflict, between two sets of added tests. Output is byte-identical to 858616a over 3,521 runs and 592 runs over ownership programs; Release tests without the `slow` label fail only the known PowerShell policy test; `format-check` passes. This is the baseline for the layout changes.

| Program | Time, 858616a | Time, rounds 1 to 4 | Peak memory, 858616a | Peak memory, rounds 1 to 4 |
|---|---:|---:|---:|---:|
| Mixed, 80,800 lines | 577 ms | 459 ms | 57.9 MB | 52.1 MB |
| Many functions | 1,241 ms | 883 ms | 144.5 MB | 117.7 MB |
| Many types | 712 ms | 590 ms | 91.1 MB | 86.1 MB |
| 800 modules | 704 ms | 584 ms | 74.9 MB | 72.5 MB |
| One large function | 358 ms | 254 ms | 96.0 MB | 87.7 MB |
| Loop of views, 4,000 variables | 1,259 ms | 112 ms | 38.3 MB | 36.1 MB |

## Round 5

On 858616a, with rounds 1 to 4 kept. This round changes data layouts.

- A callee, the subject of a case test and the name of an open case moved from the instruction and the block into lists of the graph. An instruction is 64 bytes (was 120) and a block 80 (was 136). The verifier checks each place in the new lists.
- `CompactOptional` (`compiler/support/compact_optional.hpp`) keeps an optional ID in the four bytes of the ID. It is used in the graph, the targets and expression types, the symbols and the accesses of the loan checker.
- The ownership edges are two arrays for a graph instead of two vectors for each block. A live view is 8 bytes (was 16). The list of reads is freed once it is merged into the list of all accesses.

clang-cl Release, medians of 9 runs side by side, no other build running:

| Program | Time, 858616a | Time, rounds 1 to 4 | Time, round 5 | Peak memory, 858616a | Peak memory, rounds 1 to 4 | Peak memory, round 5 | Allocations per line, round 5 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Mixed, 80,800 lines | 580 ms | 460 ms | 441 ms | 57.9 MB | 52.0 MB | 50.4 MB | 35.3 |
| Many functions | 1,238 ms | 886 ms | 822 ms | 144.5 MB | 117.7 MB | 112.6 MB | 24.5 |
| Many types | 708 ms | 592 ms | 579 ms | 91.2 MB | 86.1 MB | 83.4 MB | 23.7 |
| 800 modules | 700 ms | 584 ms | 574 ms | 74.9 MB | 72.4 MB | 70.4 MB | 40.0 |
| One large function | 356 ms | 253 ms | 230 ms | 96.0 MB | 87.8 MB | 71.9 MB | 15.7 |
| Loop of views, 4,000 variables | 1,277 ms | 111 ms | 107 ms | 38.3 MB | 36.1 MB | 31.4 MB | 33.7 |

| Target, per 10k lines | Before | After | Goal |
|---|---:|---:|---:|
| Mixed code, peak memory | 6.4 MB | 6.2 MB | 5 MB |
| Mixed code, time | 57 ms | 55 ms | 50 ms |
| One large function, peak memory | 15.7 MB | 12.8 MB | 12 MB |

None of the three is met. `check --json`, text and `--emit` output was byte-identical to 858616a over 3,521 runs and 592 runs over ownership programs. All Release tests, the slow ones among them, pass but `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, as before. `format-check` passes. tidy and other compilers have not run.

Where the memory is now, from a count of live heap bytes at the peak:

- Mixed code: the symbols, the parsed tree, the name uses and the type tables. None of them is more than a fifth, so 5 MB needs several of them to change. Symbol names as views of the source would shrink one, but changes how long a `Resolution` may outlive its sources.
- One large function: the instructions, the working state of `Holders::live_at`, the parsed tree, and the holders with a vector for each use and definition list.
- A `Span` of 12 bytes (was 16) would need a narrower file index and revision. By the sizes of the structs it gains little, and it was not built.

## Round 6

On 858616a, with rounds 1 to 5 kept.

- The lists of the holders (the holders they have views of, their uses and their definitions) and of the locals share arrays (`Rows`, `compiler/support/rows.hpp`), so a holder is 24 bytes and has no allocation of its own. The hold sets of the roots and the events of the move checker share arrays in the same way.
- What waits to be spread while the views of an access are matched takes a place only while it waits.
- Fewer allocations that did no work: an empty `std::map` for each instruction of a graph with views, a list for what each instruction consumes, and the step-by-step growth of a few lists.
- A constant's evaluation slot exists only for the symbols that are asked about (`SparseRuns`).

clang-cl Release, medians of 9 runs side by side, no other build running:

| Program | Time, 858616a | Time, round 5 | Time, round 6 | Peak memory, 858616a | Peak memory, round 5 | Peak memory, round 6 | Allocations per line, round 6 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Mixed, 80,800 lines | 599 ms | 461 ms | 447 ms | 57.9 MB | 50.5 MB | 49.5 MB | 31.2 |
| Many functions | 1,266 ms | 841 ms | 822 ms | 144.4 MB | 112.7 MB | 110.1 MB | 21.5 |
| Many types | 715 ms | 586 ms | 578 ms | 91.3 MB | 83.5 MB | 80.9 MB | 22.3 |
| 800 modules | 719 ms | 601 ms | 585 ms | 74.8 MB | 70.1 MB | 69.3 MB | 35.8 |
| One large function | 361 ms | 234 ms | 214 ms | 96.0 MB | 72.4 MB | 66.6 MB | 6.8 |
| Loop of views, 4,000 variables | 1,266 ms | 108 ms | 99 ms | 38.3 MB | 31.5 MB | 26.7 MB | 9.4 |

| Target, per 10k lines | Round 5 | Round 6 | Goal |
|---|---:|---:|---:|
| One large function, peak memory | 12.8 MB | 11.9 MB | 12 MB, met |
| Mixed code, peak memory | 6.2 MB | 6.1 MB | 5 MB |
| Mixed code, time | 57 ms | 55 ms | 50 ms |
| Mixed code, allocations per line | 35.3 | 31.2 | 20 |

The times of mixed code moved between 429 and 447 ms from one run to another, so only those taken side by side compare.

`check --json`, text and `--emit` output was byte-identical to 858616a over 3,521 runs and 592 runs over ownership programs. All Release tests, the slow ones among them, pass but `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, as before. `format-check` passes. tidy and other compilers have not run.

Tried or measured, and not kept:

- A cheaper order for the key of the declaration index in name resolution: no change in time (25 runs).
- Symbol names as views of the source: by count, 43,256 symbols of 88 bytes would become 64, about 1.0 MB (2%) of the mixed program. No name in it is long enough to allocate. About 90 places read or make a name, and a `Resolution` could then not outlive its sources. Not built.
- A name use without its file: 96,000 uses of 28 bytes would become 20, about 0.8 MB (1.5%). Not built.
- A narrower `Span`: not built, as in round 5.

What is left:

- Mixed memory is mostly the parsed tree, the symbols, the name uses and the type tables. The two changes above give about 5.9 MB per 10k lines together; 5 MB needs the tree and the type tables laid out anew.
- Allocations are now spread over the whole checker, and the largest single place has about 2%. 20 per line needs the working state of a graph, in lowering, verification and ownership, to come from storage that is kept from graph to graph.
- Time has no single hot spot. The verifier, about 14% of a sampled profile, stays.

## The slice 5 refactor

27 and 28 December 2026, on 765a180, with slice 9 in. Type checking only: the interner, written types, paths, sources, result handling, the tables of bindings and signatures, and the facts on views ([plan and results](../plans/2026-12-26-slice-5-refactor.md#results), [ADR 0031](../decisions/0031-type-checking-tables.md), proposed). Measured with another tool than the rounds above: the lowest of three runs for each side, 30 pairs in turn, on one CPU of a quiet machine. So compare the two sides of a row, not these times with earlier ones.

| Program | Time, 765a180 | Time, now | Peak memory, 765a180 | Peak memory, now | Type checking alone |
|---|---:|---:|---:|---:|---:|
| Mixed, 81,608 lines | 576 ms | 512 ms | 49.9 MB | 45.7 MB | -31.7% |
| Many functions | 1,066 ms | 898 ms | 109.9 MB | 98.9 MB | -47.2% |
| Many types | 754 ms | 629 ms | 80.8 MB | 74.6 MB | -45.1% |
| 800 modules | 726 ms | 670 ms | 69.1 MB | 64.8 MB | -29.5% |

| Target, per 10k lines | Before | After | Goal |
|---|---:|---:|---:|
| Mixed code, time | 70.6 ms | 62.7 ms | 50 ms |
| Mixed code, peak memory | 6.1 MB | 5.6 MB | 5 MB |

Neither is met. Type checking of mixed code allocates 5.7 times per line (was 10.5); allocations of a whole run were not counted. The whole-run exponents of the four programs are 0.99 to 1.01. One large function and the loop of views were not measured at the sizes used above; 41 other shapes were, and all are faster.

Three goals of the refactor are missed, each by little: the peak and the retained memory of type checking on mixed code (15.56 MB for 15.5, 9.03 MB for 8.5), and three small shapes whose peak working set is up to 0.1 MB higher.

Output is byte-identical to 765a180 over 32,285 runs. The state of the tests, `tidy` and MSVC is in the plan.

What is left in type checking: the memory that stays after it is mostly the tables that later stages read. A smaller `ExprInfo` could save 4 bytes for each expression, but it changes readers in `flow/` and `compiler/lower/`. `generic_signature` belongs to the slice 6 refactor.

## The slice 7 refactor

29 to 31 December 2026, on a0de373. Lowering and the verifier of the control-flow graphs only: storage kept from one body to the next, operand lists read in place, the verifier's short-lived lists on the stack, and the verifier split into files ([plan and results](../plans/2026-12-29-slice-7-refactor.md)). Measured in pairs, both sides in turn, on a quiet machine. Compare the two sides of a row only.

| Program | Lowering | Verification | Both | `nex check` | Peak memory, a0de373 to now |
|---|---:|---:|---:|---:|---:|
| Mixed, 81,608 lines | -10.6% | -6.4% | -9.0% | -2.6% | 45.7 to 45.7 MB |
| Many functions | -11.4% | -7.7% | -10.0% | -3.4% | 99.0 to 99.0 MB |
| Many types | -13.1% | -6.5% | -11.2% | -1.3% | 74.7 to 74.7 MB |
| 400 modules | -10.7% | -6.6% | -9.1% | -2.3% | 36.3 to 36.3 MB |

Allocations on mixed code: lowering 426,685 to 295,015 (-31%), verification 121,200 to 88,880 (-27%).

43 shapes were measured. The time exponents, from each shape and twice its size, are those of a0de373 within 0.06 (most are below 1 because start-up weighs on small shapes; the largest is 1.05, one function full of short-lived locals). Output, graph dumps and verifier problems are byte-identical over 31,344 runs.

Missed or not shown:

- Lowering and verification together on mixed code are 9.0% faster; the goal was 10%.
- Lowering of one large struct literal (`big_struct`) is about 3% slower (interval 1.2 to 4.1% on the repeat), under 0.2 ms of a 50 ms run. The whole run is unchanged.
- Lowering of a long `else if` chain and of views in a loop could not be judged: the phases take about 2 ms or less. On the repeat the worst statistic of the runner reaches a loss of 6.5% and 11.8%, so a loss over 5% is not ruled out (the same statistic reaches 10.4% on `big_struct`); the paired medians are +1.9% and -7.6%. Whole runs are unchanged.
- Peak live bytes of a phase are higher by 4, 64 and 640 bytes on three shapes.

Not measured: `constants` and the five `err_*` shapes that stop before a graph is built.

After merging `main` at a6906c5 (31 December 2026), against that `main`: 0 of 34,291 runs differ. On mixed code lowering is 10.7% faster, verification 7.7%, both 9.6% and `nex check` 3.1%; functions, short-lived locals, results and views in a loop gain 7% to 11% in both phases together. Lowering of `big_struct` was 1.7% slower in one run (at least 2.4% by the runner's strictest statistic) and unchanged in a second (+0.2%, interval -0.6 to +1.5%). The `else if` chain could not be judged in either. The other shapes were not timed again.
