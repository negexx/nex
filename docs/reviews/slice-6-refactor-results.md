# Slice 6 refactor · execution record

Plan: [slice-6-refactor](../plans/slice-6-refactor.md). Spec: [slice 6 refactor](../specs/2026-12-26-slice-6-refactor.md). Branch `claude/refactor-slice-6-generics-880729`.

## Step 1 · Harness and frozen reference

**State, 27 December 2026, after the independent review.** Every negative control is detected. The noise floor is **not complete**: the 12 baseline programs have one quiet pass, and the worst cases have none. No compiler source changed.

### Reference

| What | Value |
|---|---|
| Sources | `b1741e0`; its `compiler/` and `tools/nex/` are those of 765a180 |
| Build | preset `clang-cl-release`, tests on, `-j 2` |
| `build/slice6-reference/nex.exe` | SHA-256 `6669729eb74fa7df35f090dc8aa2226aad5a39c0dfdbcbf85972dfa46d88c58d`, 2,893,312 bytes |
| `nex_count.exe` beside it | SHA-256 `f96805684ede3323aca8d99ce1f1924806fc4789af4f822dbd405315b2cbf436` |
| `nex_dump.exe` beside it | SHA-256 `3fee22cc4869cbca751a1bc1141b299e8562ea9163e27d73d943f85361bd3b88` |
| Tools | clang-cl and lld-link 23.1.7, MSVC toolset 14.50.35717, CMake 4.2.3, Node 24.14.1, Python 3.14.4 |
| Machine | Windows 11 26200, Ryzen 5 5600 |

`build/` is not committed, and a clean build of the folder deletes these files. The spec makes the merged slice 5 the reference of the dump, so `nex_dump.exe` must be built again then.

### Comparison and negative controls

`small` is 498 inputs: 293 corpus files, 32 corpus packages, the 8 programs of `bench/compiler/inputs/`, and 55 shapes at sizes 1, 7 and 40. `full` adds the 12 baseline programs and the three worst cases.

| Reference against | Command | Runs | Exit 0 / 1 | Different | Verdict |
|---|---|---:|---:|---:|---|
| Itself | `full` | 3,576 | 1,884 / 1,692 | 0 | equal |
| Itself, one byte flipped | `small --control` | 3,486 | 1,810 / 1,676 | 1, the flipped run | detected |
| Two diagnostics swapped | `small` | 3,486 | 1,810 / 1,676 | 56 | detected, exit 1 |
| Instances reversed, driver | `small` | 3,486 | 1,810 / 1,676 | 0 | invisible, as the spec says |
| Instances reversed, `nex_dump` | `small --dump` | 498 | 389 / 109 | 28 | detected, exit 1 |
| List numbers changed, `nex_dump` | `small --dump` | 498 | 389 / 109 | 30 | detected, exit 1 |
| Itself, `nex_dump` | `full --dump` | 510 | 401 / 109 | 0 | equal |
| Itself, `nex_dump`, one byte flipped | `small --dump --control` | 498 | 389 / 109 | 1, the flipped run | detected |

The exit codes are those of the reference. The four run totals are constants in `compare.mjs`: any other number of inputs stops it, so whoever adds a corpus file must change them.

The altered builds came from a copy of the sources outside the repository:

- **Diagnostics:** the first two entries of `Analysis::diagnostics` are swapped at the end of `order_diagnostics`.
- **Instances:** `Analysis::instances` is reversed after `list_instances`.
- **List numbers:** the first list of one type is preceded by the list of the next type. In a program of one function that takes a `u8`, a `u16`, a `View<u8>` and a `View<u16>`, that swaps lists 1 and 2 and changes nothing else. The first version of `nex_dump` gave equal output there; the present one, which prints the list of each type and every list node, shows it. In other programs the change can also add a list.

A run also fails, whatever the other side gives, when it ends in anything but 0 or 1, or in 1 with nothing printed. Checked with two pairs of equal programs that are not nex: `false.exe`, which exits 1 and prints nothing, and `nex_dump.exe` called as the driver, which exits 2. Each pair failed all 3,486 runs.

**The shapes do what they are meant to.** The 44 shapes without `err_` in their name are accepted at all three sizes. The 11 `err_` shapes each give one code: `err_syntax` NX0102, `err_name` and `err_oneline` NX0301, `err_type` NX0401, and the other seven NX0201 to NX0203. So only `err_syntax`, `err_name` and `err_oneline` never reach the analysis, and they are meant not to.

### Allocations

One run of `nex_count` for each program. In thousands they agree with the baseline of the spec.

| Program | Calls | Program | Calls |
|---|---:|---|---:|
| mixed_800 | 2,524,788 | instances_2500 | 907,603 |
| gmix_1000 | 2,352,281 | impls_4000 | 1,145,807 |
| gbodies_1200 | 1,146,386 | constants_10000 | 1,280,925 |
| gtypes_1600 | 2,309,349 | array_lengths_8000 | 2,465,291 |
| gresults_4000 | 2,793,958 | receivers | 8,356,239 |
| gconform_2500 | 3,876,898 | instances_each | 10,448,211 |
| gneeds_3000 | 2,519,437 | uses | 19,167,208 |
| generic_chain_9000 | 2,179,794 | | |

### Noise floor

The reference against itself with `bench.py`, interleaved, 9 runs of each side (3 for the worst cases). A cell is the difference of the two medians.

- **Quiet:** pass 1 of the 12 baseline programs. No other build seen, machine load 17 to 24%.
- **Busy:** all three worst cases, and all of pass 2. Other sessions ran clang-cl, clang-tidy, ninja and once ctest, load 48 to 78%. The script waited up to 60 minutes in all, then measured anyway. It reads the names of running tools only before and after each program; the load covers the time between.

| Program | Quiet, ms | Quiet | Busy |
|---|---:|---:|---:|
| mixed_800 | 586 | 0.0% | -0.1% |
| gmix_1000 | 528 | -0.5% | -0.9% |
| gbodies_1200 | 418 | +0.3% | -4.8% |
| gtypes_1600 | 502 | -1.4% | +3.5% |
| gresults_4000 | 507 | +0.6% | +0.7% |
| gconform_2500 | 744 | +2.3% | -3.1% |
| gneeds_3000 | 450 | -5.1% | -1.5% |
| generic_chain_9000 | 380 | -0.3% | -3.3% |
| instances_2500 | 210 | -1.0% | -6.2% |
| impls_4000 | 214 | +1.1% | +5.1% |
| constants_10000 | 185 | +0.6% | +0.6% |
| array_lengths_8000 | 344 | +0.7% | +1.1% |
| receivers | none | none | +7.6%, +0.1% |
| instances_each | none | none | -3.9%, +5.5% |
| uses | none | none | +21.1%, +8.8% |

What follows from it:

- **No time limit may be set from this table yet.** A second quiet pass of the 12 programs and two of the worst cases are still needed, before the first optimization is judged. Taking the busy column as the floor would let real losses through.
- `constants_10000`: the quiet runs were 182 to 200 ms and 183 to 231 ms, with no two separate groups. The two modes of the baseline were not seen again, so they are not recorded. Step 3 is decided on allocations, as the plan allows.
- Peak working set differed by at most 0.8% between the two sides in the quiet pass. In `uses` it does not repeat on a busy machine: medians of 587 to 659 MiB for the same file, against 793 MB in the baseline. A likely cause, not checked, is that Windows trims working sets when memory is short.

### Limits of the tools

- `format-check` fails in this checkout. Its one command line has 42,853 characters, because the worktree path is long, and Windows takes 32,767. The pinned clang-format was run by hand with relative paths on the same 366 files and the two new ones: nothing reported. Check **C** of the plan needs a shorter checkout path or a change to `cmake/NexQuality.cmake`.
- `format-check` and `tidy` do not cover `bench/compiler/*.cpp`, as they read `bench/*.cpp` only. Both tools were run on the two files by hand: nothing reported.
- The allocation count of a package is not repeatable once its files are read on threads (seen for `hub:40` and `modules:40`). Compare counts on single files only.
- The dump of `too_many_instances.nex` is 256 MB, because it spells 10,000 nested types.
- CTest was not run: no compiler source and no test changed.

## Step 2 · Attribution

27 December 2026. Measurement only; the guard test waits for the slice 5 merge. No compiler source changed.

**Owner's decision, 27 December 2026:** the proposed targets for steps 6, 7 and 9 are accepted and written into the plan.

**Outcome.** Step 6: rewrite its acceptance. Step 7: rewrite its memory condition. Step 8: keep. Step 9: rewrite; its cause is wrong.

### Method

- A copy of `compiler/` and `tools/` outside the repository, built Release with `/Z7`, replaced `operator new`. It counted every call by its stack (20 frames) and the live bytes exactly, with the node buffers and hash tables of `PersistentArrays` marked. `llvm-symbolizer --inlines` resolved the stacks, so an inlined function is charged under its own name.
- Its call totals equal the `nex_count` totals of step 1 in `gtypes_1600`, `gresults_4000`, `gmix_1000`, `receivers` and `uses`. No stack was dropped.
- A second copy held step 9 as planned (look up first, reserve `2 * kFanout`, shared empty list in `mentioned`), a third held step 6 with 1,024 nodes per chunk. Both gave the exit status, standard output and standard error of the reference on the programs measured.
- Memory of the third: peak working set and peak commit (`PeakPagefileUsage`) against the frozen reference, interleaved, 3 runs of each. Other sessions were building. Bytes and calls below are exact; no time was measured except in the scaling test.

### Allocations of the five functions

Calls of `operator new` made inside each function, its callees included. "Root" is the one vector a walk makes; "growth" is its pushes beyond that.

| Program (all calls) | `substitute_part` | `substitute_list` | `state_of` | `tally` | `fragment` |
|---|---:|---:|---:|---:|---:|
| receivers (8,356,239) | 5,210,932 (62.4%) | 3,703,323 (44.3%) | 391,752 (4.7%) | 125,013 (1.5%) | 340,862 (4.1%) |
| uses (19,167,208) | 4,629,448 (24.2%) | 3,862,667 (20.2%) | 188,897 (1.0%) | 922,303 (4.8%) | 1,910,120 (10.0%) |
| gresults_4000 (2,793,958) | 76,119 (2.7%) | 24,080 (0.9%) | 4,001 (0.1%) | 16,021 (0.6%) | 52,093 (1.9%) |
| gtypes_1600 (2,309,349) | 94,447 (4.1%) | 17,600 (0.8%) | 9,604 (0.4%) | 16,004 (0.7%) | 49,654 (2.2%) |
| gmix_1000 (2,352,281) | 58,044 (2.5%) | 15,007 (0.6%) | 13,011 (0.6%) | 14,018 (0.6%) | 27,067 (1.2%) |

`substitute_list` is inside `substitute_part`; the columns do not add up.

**Callers**, by function that calls:

| Function | receivers | uses | gresults_4000 | gtypes_1600 | gmix_1000 |
|---|---|---|---|---|---|
| `substitute_part` | `generic_result` 37.4%, a lambda of `list_instances` 15.0%, `member` 9.4%, `record_use` 0.6% | `generic_result` 22.8%, `record_use` 0.9% | `record_use` 2.3%, `generic_result` 0.3% | `generic_result` 2.3%, `instantiated` 0.9%, `record_use` 0.7% | `record_use` 0.9%, `generic_result` 0.9%, `instantiated` 0.3% |
| `substitute_list` | `substitute_part` only, in all five | | | | |
| `state_of` | `receiver_state` 4.6%, `instance_state` 0.1% | `receiver_state` 1.0% | `instance_state` 0.1% | `receiver_state` 0.4% | `receiver_state` 0.4%, `instance_state` 0.1% |
| `tally` | `close_unfixed` 1.5% | `close_unfixed` 3.1%, a lambda of `first_unfixed` 1.6%, `instantiated` 0.1% | `close_unfixed` 0.6% | `close_unfixed` 0.4%, `instantiated` 0.4% | `instantiated` 0.3%, `close_unfixed` 0.3% |
| `fragment` | `unify`, in all five (`bind_mentioned` is inlined there) | | | | |

**What allocates inside them:**

| Cause, share of all calls of the program | receivers | uses |
|---|---:|---:|
| `substitute_list` → `restrict` of an item: its frame stack and what is under it | 3,528,181 (42.2%) | 3,357,094 (17.5%) |
| `substitute_list`, growth of `waiting` | 115,026 (1.4%) | 433,412 (2.3%) |
| `substitute_part` → `restrict` of the root | 1,005,016 (12.0%) | 44,445 (0.2%) |
| `substitute_part`, root vector | 105,000 (1.3%) | 311,121 (1.6%) |
| `state_of`, root and growth | 160,016 (1.9%) | 100,004 (0.5%) |
| `tally`, root | 25,001 (0.3%) | 544,453 (2.8%) |
| `tally`, growth | 100,009 (1.2%) | 377,842 (2.0%) |
| `fragment`, root vector | 25,002 (0.3%) | 177,787 (0.9%) |

**The `waiting` hypothesis is refuted.** The growth of the stack is 1.4% of the calls of `receivers` and 2.3% of `uses`, not 42.2%. The 42% is `restrict`, called for each item of a list: `stack.reserve` of its frames (`persistent_arrays.cpp:380`) is 3,733,149 calls (44.7%) of `receivers` and 3,357,093 (17.5%) of `uses` from all callers. A profile that does not resolve inlined frames would charge this to `substitute_list`; that the plan's number came about so is a likely cause, not checked.

### Peak of `PersistentArrays::stored`

Bytes requested at the moment of the highest live total. In both programs that moment is a growth of the node vector of the bindings, with the old buffer still live.

| Part | receivers | uses |
|---|---:|---:|
| All live bytes | 373,304,804 | 876,258,485 |
| Bindings: new node buffer (capacity) | 119,685,067 | 179,527,543 |
| of which nodes held | 79,790,044 | 119,685,028 |
| Bindings: old buffer, being copied | 79,790,083 | 119,685,067 |
| Bindings: hash table | 16,777,255 | 16,777,255 |
| Type lists: node buffer | 7,004,959 | 35,462,323 |
| Type lists: hash table | 1,048,615 | 4,194,343 |
| All of `stored` | 224,305,979 (60.1%) | 355,646,531 (40.6%) |
| Old buffer as a share of live | 21.4% | 13.7% |
| Bytes copied by all growths | 270,894,248 | 465,444,140 |

A working set holds only touched pages, and the unused capacity of a large buffer is not touched. Counted so, `receivers` peaks at 332,619,342 at the same moment. `uses` peaks at 826,447,034 **later**, with no old buffer (node buffers 53,193,427 and 179,527,543, tables 8,388,647 and 16,777,255).

### The largest scaling test alone

`ctest --preset clang-cl-release -j 2 -R ManyCallsThatUseInstancesWithManyArguments -V`, the test binary of the step 1 build, three runs:

| Run | `type_check` | Peak | Load before → after |
|---|---:|---:|---|
| 1 | 13.5 s | 890 MiB | 32% → 6% |
| 2 | 15.0 s | 890 MiB | 67% → 30% |
| 3 | 14.2 s | 890 MiB | 77% → 19% |

The machine was not quiet: 2 `clang-cl`, 2 `clang-tidy` and 2 `ninja` of other sessions were listed before and after every run, after a wait of about 16 minutes. The times are therefore not a base for comparison.

ADR 0014 and the plan give about 77 s and 1,261 MiB. The test now takes about a fifth of that time and 890 of its 1,536 MiB, so its headroom is much larger than the plan assumes. Why the figures differ was not looked into; the peak agrees with the commit of `nex check` on `uses` (881 MiB).

### Step 6 · nodes in chunks: rewrite the acceptance

The old buffer exists and is large, but the threshold is in peak working set (rules of the plan), and the chunked prototype misses it.

| Program, MiB, reference → chunks of 1,024 | Working set | Commit |
|---|---|---|
| receivers | 319.8 → 302.0 (-5.6%) | 370.3 → 318.8 (-13.9%) |
| uses | 792.2 → 792.8 (+0.1%) | 881.1 → 847.3 (-3.8%) |
| instances_each | 590.7 → 589.1 (-0.3%) | 672.8 → 629.3 (-6.5%) |

- Required: `receivers` -10% and `uses` -5% of working set. Measured: -5.6% and 0%.
- The scaling test bounds committed memory, where the gain is real but `uses` still misses 5%.
- Proposed: judge by peak commit, `receivers` 10% or more and `uses` 3% or more; or drop. This is the owner's decision. The memmove share (5.6% of the time of `receivers`) was not measured again.
- Chunk size: the modelled peaks for 256, 1,024 and 4,096 differ by at most 0.1% in `receivers` and 0.03% in `uses`, so by the rule of the plan 256 is the candidate. Only 1,024 was built.

### Step 7 · hash in the slot: rewrite the memory condition

| Counts of `stored`, both instances | receivers | uses |
|---|---:|---:|
| Calls | 14,600,198 | 11,562,892 |
| of which found a node | 13,043,889 | 8,944,529 |
| Unequal nodes compared in lookups | 5,916,748 | 4,464,356 |
| Table growths (nodes rehashed) | 35 (2,359,280) | 37 (3,145,712) |
| Unequal nodes compared while growing | 403,441 | 524,459 |

- A stored hash saves the unequal compares and the reads of growth. A hit still compares the node. The time gain was not measured, so the 5% of the plan stays a hypothesis.
- **The memory condition cannot be met.** It asks for `uses` 5% or more below the peak before step 6, but step 6 gives 0% of working set and 3.8% of commit. A slot of 8 bytes adds at least the size of the tables, 24 MiB in `uses` and 18 MiB in `receivers`. By that sum (not built), commit of `uses` is about 871 MiB, -1.1% from 881.1.
- Proposed: accept on time (`receivers` 5% or more) with peak commit of `uses` not above the value before step 6; or drop.

### Step 8 · paths of a fixed size: keep

Calls that the step removes, counted by the line that allocates:

| Source | receivers | uses | gresults_4000 | gtypes_1600 | gmix_1000 |
|---|---:|---:|---:|---:|---:|
| `restrict` frames | 3,733,149 | 3,357,093 | 0 | 0 | 0 |
| `set` path | 1,135,016 | 575,560 | 27,999 | 33,600 | 13,000 |
| `resized` path | 240,004 | 0 | 0 | 0 | 0 |
| `merge` of a span | 131,619 | 1,046,262 | 8,000 | 12,800 | 7,000 |
| Sum | 5,239,788 (62.7%) | 4,978,915 (26.0%) | 35,999 (1.3%) | 46,400 (2.0%) | 20,000 (0.9%) |

- Required: `receivers` 12% or more. Expected: about 62%.
- The main part is `restrict`, which the motive of the step does not name (its change does).
- The `merge` of two arrays keeps its own `stack.reserve` (188,898 calls of `uses`, 1.0%). The step does not name it; it could.
- No time was measured.

### Step 9 · look first, no growth from one: rewrite

Built as planned and counted:

| Program | Calls before → after | Saved | Saved, on a base after step 8 |
|---|---|---:|---:|
| receivers | 8,356,239 → 7,936,173 | 5.0% | 13.5% |
| uses | 19,167,208 → 17,355,839 | 9.4% | 12.8% |
| gresults_4000 | 2,793,958 → 2,761,952 | 1.15% | 1.16% |
| gtypes_1600 | 2,309,349 → 2,227,761 | 3.5% | 3.6% |
| gmix_1000 | 2,352,281 → 2,292,278 | 2.6% | 2.6% |

The last column is the saved calls over the calls left after step 8; it is computed, as step 8 was not built.

- Required: `receivers` 25% or more. It fails on either base.
- The cause in the motive is wrong (see above). The 42% belongs to step 8.
- The lookups do pay: the root is already known in 44,997 of 105,000 calls of `substitute_part` in `receivers` and 166,670 of 311,121 in `uses`, and in 422,226 of 544,453 calls of `tally` in `uses`.
- The empty list of `mentioned` is not worth a change: 2 of the new types in `gresults_4000` and `gmix_1000` mention no parameter, none in the other three programs.
- Proposed: motive "a walk whose root is known still makes a stack"; drop the `mentioned` part; accept on allocations of `uses` 8% or more and `gtypes_1600` 2% or more, measured after step 8.

## Speed base and noise floor

28 December 2026, after the merge of slice 5 and slice 10 (`2bdc00a`). `build/slice6-base/nex.exe` (SHA-256 `a909daa4c317692061055889659d09ec0820ed9efbda8a0569600d64b2bad1db`) is the speed base and its `nex_dump.exe` the reference of the library comparison. Its output equals the frozen 765a180 reference in all 3,486 runs of `compare.mjs small`; CTest without slow tests passes but `NexFrontendMeasure.WrapperPassesAPathWithSpaces` (PowerShell policy); `format-check` passes.

The base against itself on a quiet machine (load 9 to 20%). It replaces the incomplete noise floor of step 1. The time limit of guard G is 2% for every program, but 2.2% for `gconform_2500`.

| Program | ms (pass 2) | Difference, pass 1 | Difference, pass 2 | Peak MiB | Allocations |
|---|---:|---:|---:|---:|---:|
| array_lengths_8000 | 294 | +0.92% | -0.12% | 31.2 | 2,081,152 |
| constants_10000 | 161 | -0.75% | +0.23% | 22.1 | 1,070,866 |
| gbodies_1200 | 344 | -0.71% | -0.11% | 46.0 | 860,571 |
| gconform_2500 | 627 | +2.19% | -0.04% | 75.2 | 3,276,506 |
| generic_chain_9000 | 317 | -0.45% | +0.11% | 42.1 | 1,747,531 |
| gmix_1000 | 446 | +0.96% | +0.05% | 51.4 | 1,920,807 |
| gneeds_3000 | 302 | -0.75% | +0.13% | 34.5 | 1,798,848 |
| gresults_4000 | 436 | -0.03% | +0.05% | 50.9 | 2,329,666 |
| gtypes_1600 | 387 | -0.04% | -0.11% | 43.6 | 1,654,505 |
| impls_4000 | 185 | +0.03% | +0.10% | 25.7 | 969,393 |
| instances_2500 | 177 | +0.08% | +0.08% | 24.2 | 724,544 |
| instances_each | 3818 | +1.02% | +0.26% | 539.9 | 7,447,831 |
| mixed_800 | 514 | +0.53% | +0.31% | 45.5 | 2,140,989 |
| receivers | 4495 | +0.98% | -0.20% | 308.4 | 7,505,769 |
| uses | 7960 | -0.40% | +0.03% | 717.8 | 15,319,207 |

## Step 3 · Requirements: a component of one node · accepted

28 December 2026, against `build/slice6-base/`. `typing_order` answers a one-member component at once, `graph_of` numbers nodes in a sorted vector, and `process_component` calls `cycle_places` only where a group is broken. New test: `AnalysisConstants.ANeedThatStandsAloneIsACycleByItsHardArcsOnly`. It passed before the change, as the behaviour is the same; it fails where the new shortcut counts soft arcs, and where it never says broken.

| Check | Required | Pass 1 | Pass 2 |
|---|---|---:|---:|
| constants_10000, time | -8% or more in one of the two | -17.11% | -17.07% |
| array_lengths_8000, time | | -11.43% | -11.49% |
| constants_10000, allocations | -10% or more | 1,070,866 → 590,843 (-44.8%) | |

Also lower, not required: gneeds_3000 -6.7% of time and -19.9% of allocations, array_lengths_8000 -28.1% of allocations, mixed_800 -2.6%, gtypes_1600 -2.2%, gmix_1000 -1.2%. Guard G holds: no program slower by its time limit (most: instances_2500, +0.74% and +0.63%), peak at most +0.53%, no allocation count higher. No line was marked BUSY, load 9 to 10%. Check **C** passes (only `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails; `compare.mjs small` 3,486 equal), as does `ctest -R "Analysis(Constants|Depth)"` (55 tests). Accepted build: `build/slice6-step3/`.

## Step 4 · Needs: look before building · rejected

28 December 2026, against `build/slice6-step3/`. `Needs::written_form` looked in `written_` before it made its stack and set.

| Check | Required | Before → after |
|---|---|---:|
| gneeds_3000, allocations | -1% or more | 1,441,777 → 1,435,775 (-0.42%) |

The change is removed. It was also lower in constants_10000 (-3.4%) and array_lengths_8000 (-1.1%), which the threshold does not name. No time moved by more than 1.02% and no peak by more than 0.45%; check **C** passed. Most of what gneeds_3000 spent in these walks went with step 3.

## Step 5 · Conformance: compare without copies · accepted

28 December 2026, against `build/slice6-step3/` (step 4 was removed). A compared method sees the signature where `Context` holds it, and only a built-in one owns its own; `same_type` answers equal types before it allocates; the local walk for errors is `TypeTable::has_error`, which slice 5 made. The signature is seen through a reference to `FnTypes`, not through spans, and the generics of a method stay an own vector: `Context` holds no list of them, and an empty one allocates nothing.

New tests: `ATargetWithAnErrorPartLacksNoMethod` and `TheSignatureOfABuiltInMethodIsCompared`, of `AnalysisConformance`. Both passed before the change, as the behaviour is the same. The first fails without the `has_error` test, the second where a built-in method loses its `throws`. The first calls `check_conformances` itself: a package with a wrong name or signature stops before the conformances, so no diagnostic list shows that test.

| Check | Required | Before → after |
|---|---|---:|
| gconform_2500, allocations | -3% or more | 3,276,506 → 3,046,506 (-7.0%) |

Also lower: impls_4000 -3.3% of allocations, mixed_800 -0.8%, gmix_1000 -0.6%; gconform_2500 -1.8% and -1.7% of time. Guard G holds: no program slower by its time limit (most: array_lengths_8000, +0.85% and +0.75%), peak at most +0.72%, no allocation count higher. No line was marked BUSY, load 9 to 12%. Check **C** passes as in step 3, with the same one failing test. Accepted build: `build/slice6-step5/`.

## Step 8 · `PersistentArrays`: paths of a fixed size · accepted

28 December 2026, against `build/slice6-step5/`. Done before steps 6 and 7, which are postponed until the owner has decided on the ADR. `set`, `resized`, `restrict` and the merge of two arrays keep their paths in arrays of `kMaxPath` (8) places. The merge of two is not named by the plan: it has the same bound, one frame for each height of its arrays, and its `stack.reserve` was found in step 2. The merge of a span takes at most `kFanout` arrays, asserts it and holds them in the frame; its stack of frames stays a vector, reserved once and only where a walk is needed.

New tests of `PersistentArrays`: `TheLongestArrayIsWalkedToItsLeaves` (2^32 - 1 elements) and `AMergeTakesAsManyArraysAsANodeHasItems`. Both passed before the change, as the behaviour is the same.

| Check | Required | Before → after |
|---|---|---:|
| receivers, allocations | -12% or more | 7,505,769 → 2,254,322 (-70.0%) |

Also lower: uses -32.4% of allocations, instances_each -9.3%, gtypes_1600 -3.8%; receivers -8.7% and -8.5% of time, uses -3.9% and -4.1%. Guard G holds: no program slower in either pass, peak at most +0.78% (constants_10000, one pass), no allocation count higher. No line was marked BUSY, load 9 to 21%. Check **C** passes with the same one failing test, after the new comment was reformatted. The largest scaling test alone: `type_check` 7.5 s, peak 830 MiB of 1,536. Accepted build: `build/slice6-step8/`.

## Step 9 · Substitution: look before building · accepted

28 December 2026, against `build/slice6-step8/`. `substitute_part`, `fragment`, `state_of` and `tally` look up the root before they make a stack, and their stacks reserve `2 * kFanout`. No new test: the behaviour is the same.

| Check | Required | Before → after |
|---|---|---:|
| uses, allocations | -8% or more | 10,349,183 → 8,537,866 (-17.5%) |
| gtypes_1600, allocations | -2% or more | 1,556,905 → 1,481,717 (-4.8%) |

Also lower: instances_each -20.7% of allocations, receivers -18.6%, instances_2500 -6.1%; instances_each -2.4% and -2.6% of time. Guard G holds: no program slower in either pass, peak at most +0.45%, no allocation count higher. The bytes asked of the allocator rose where the stacks are small, by up to 8.0% (generic_chain_9000); no threshold reads them and no peak moved. No line was marked BUSY, load 9 to 10%. Check **C** passes with the same one failing test. Accepted build: `build/slice6-step9/`.

Over steps 3 to 9, against the speed base: receivers 7,505,769 → 1,834,269 allocations, uses 15,319,207 → 8,537,866.

After step 9: `compare.mjs full` against the frozen reference, 3,576 runs equal; `nex_dump` of `build/slice6-base/` against that of this build, `full --dump`, 510 runs equal.

## Step 6 · `PersistentArrays`: nodes in chunks · rejected, removed

28 December 2026, against `build/slice6-step9/`. **The acceptance was met, but guard G failed**, so the change is removed (a copy of its files is in the untracked `build/slice6-step6-src/`). `analysis/chunks.hpp` held a vector of pointers to chunks of 256 nodes. New tests: `Chunks.*` (2) and `PersistentArrays.ANodeStaysWhereItIsWhileNodesAreAdded`, which failed before the change.

| Check | Required | Before → after |
|---|---|---:|
| receivers, peak commit | -10% or more | 358.6 → 305.3 MiB (-14.9%) |
| uses, peak commit | -3% or more | 820.9 → 768.8 MiB (-6.4%) |

Peak working set: receivers -6.4%, instances_each -2.1%, uses +0.1%; no program above +0.48%. Allocations: at most +0.33% (receivers). The largest scaling tests alone: 7.4 s and 579 MiB, 14.2 to 26.8 s (the machine was busy) and 778 MiB, of 1,536 MiB and 120 s. Check **C** passes (only `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails, `compare.mjs small` 3,486 equal, `format-check` passes).

After step 6, step 7 being removed: `compare.mjs full` against the frozen reference, 3,576 runs equal; `nex_dump` of `build/slice6-base/` against that of this tree, `full --dump`, 510 runs equal. `clang-tidy` was not run on `chunks.hpp` and its test.

**Time.** `bench.py`, two passes of all 15 programs, waiting for a quiet machine (load 9 to 19%, no build tool seen):

| Program | Pass 1 | Pass 2 | Limit |
|---|---:|---:|---:|
| instances_each | +4.95% | +3.89% | 2% |
| uses | +9.24% | +4.19% | 2% |
| receivers | +0.97% | +2.40% | 2% |

`instances_each` and `uses` are over their limit in both passes. No other program is over its limit in both. The cause was not profiled. Removing the step gives up the peak commit gains above.

**Chunks as vectors were rejected.** The first form, a vector of vectors with reserved room, met the memory thresholds but was slower: receivers +17.4%, instances_each +11.2%, uses +14.9% (256), and +14.7% and +8.0% for the first two at 1,024. The likely cause, not checked in a profile, is the second bounds check of the hardened library, which divides by the size of a node.

**Chunk size: 256.** Peak commit and working set of 256 and 1,024 differ by at most 0.2% in the large programs. Interleaved against each other, two passes, 256 → 1,024: receivers -3.5% and +5.3%, instances_each +1.7% and -7.7%, uses -2.0% and -0.5%, so no difference of time shows. 4,096 is out: constants_10000 +3.5% of working set, as each last chunk is touched whole.

## Step 7 · `PersistentArrays`: the hash in the slot · not accepted, removed

28 December 2026, on top of step 6. A slot held the number of a node and 32 bits of its hash. No new test: the behaviour is the same, and `ManyNodesAreNumberedInTheOrderOfTheirCreationAndFoundAgain` covers growth of the table. Check **C** passed, scaling tests 599 and 801 MiB.

| Check | Required | Measured |
|---|---|---:|
| uses, peak commit | not above 820.9 MiB (before step 6) | 792.9 MiB, met |
| receivers, time | -5% or more | **not measured** |
| Guard G, working set against step 6 | at most +1% | receivers +6.3% (288.5 → 306.6 MiB), instances_each +3.8%, uses +3.3% (718.2 → 742.1 MiB) |

The 12 baseline programs keep their working set (at most +0.71%) and allocations. So the rejection rests on reading guard G over all 15 programs, as the records of steps 3 to 9 do; the plan's words are "baseline program". The patch is kept outside the repository. A new try needs the time of receivers and the owner's reading of guard G.

Step 7 was never timed on the large programs, and its patch (untracked, `build/slice6-step7.patch`) applies on top of step 6, which is removed.

## Step 10 · `Signatures` out of `Walker` · the move accepted, the store rejected

28 December 2026, against `build/slice6-step9/`. `signatures.{hpp,cpp}` hold `GenericSignature`, `Constructor` and the class `Signatures`, which refers to `Context` and not to `Walker`. The two states were built and timed apart: the move with the `std::map` that `Walker` had, then a `std::deque` of the generic ones with a `FlatMap` of their numbers (step 6, whose chunks the plan would have used, is removed).

New tests of `AnalysisGenerics`, which ask `Signatures` without a walker: `ASignatureStaysWhereItIsWhileOthersAreFound`, `ACaseInfersNothingWhereItsOwnerIsGiven` and `AConstructorIsFoundByTheOrderOfItsFields`. Before the change they did not compile, as the header did not exist. Both states pass them. Three deliberate errors in the store state (the key without its flag, a wrong number for "not generic", a constant variant) each failed at least one.

**The store: one of two thresholds missed, so the map stays**, as the plan says.

| Check | Required | Pass 1 | Pass 2 |
|---|---|---:|---:|
| gconform_2500, peak working set | -4% or more | -8.21% | -8.20% |
| gmix_1000, peak working set | -3% or more | -2.45% | -2.26% |

It was lower elsewhere too: impls_4000 -9.6% and -9.0% of peak, mixed_800 -3.2% and -3.4%, instances_each -3.3% in both, uses -2.6% in both; gconform_2500 -3.1% of time in both; allocations -1.1% (gconform_2500), -0.3% (gmix_1000), -1.2% (uses). No program was slower by its limit; constants_10000 was +0.64% and +1.10% of peak. Its output was equal to the reference in both comparisons below. The patch is kept in the untracked `build/slice6-step10-store.patch` and applies on top of the move. Whether these gains are worth a changed threshold is the owner's decision.

**The move: guard G holds.** Allocations, calls and bytes, are the same number in all 15 programs. Peak working set at most +0.52%, in one pass. Time, the largest differences:

| Program | Pass 1 | Pass 2 | Limit |
|---|---:|---:|---:|
| instances_each | +7.16% | +0.29% | 2% |
| array_lengths_8000 | +1.04% | +1.38% | 2% |
| gmix_1000 | +0.18% | +1.09% | 2% |
| uses | +0.77% | +1.08% | 2% |

`instances_each` is over its limit in one pass only. Its 7% was not explained; the load of the machine was 20% then and 22% in the second pass, against 12 to 16% for most lines. No line was marked BUSY, load 10 to 25%.

Check **C** passes with the same one failing test. `compare.mjs full` against `build/slice6-step9/`, 3,576 runs equal; `nex_dump` of `build/slice6-base/` against that of this build, `full --dump`, 510 runs equal. `clang-tidy` on the eight `.cpp` files of this step and `substitution.cpp` reports nothing in the files of this step, and four public members of `Merging` in `persistent_arrays.hpp` (`misc-non-private-member-variables-in-classes`), which this step does not touch. The slow tests were not run. Accepted build: `build/slice6-step10/`. Its `nex.exe` differs from the timed one in 2 bytes: the sources differ in a `[[nodiscard]]`, comments, an include and an unused `using`.

## Step 11 · `BindingEngine` and `Bindings` out of `Walker` · accepted

28 December 2026, against `build/slice6-step9/`. The motive is design only. Done as the three states of the plan, each built and compared before the next, with no commits:

- **(a)** `Bindings` (a signature, a state, how an unbound parameter is written) lies in `bindings.hpp` and `Inference` holds one. `of_instance` returns `optional<Bindings>`.
- **(b)** `BindingEngine(Context&, Signatures&)` holds the states, the bounds and all memos over them, `matched_`, `asked_` and `closing_` among them.
- **(c)** The instance step is `list_instances(Context&, Signatures&, BindingEngine&)` in `instances.hpp`. `Walker::list_instances` calls it, so `analyze.cpp` is not changed.

`bindings.hpp`, `bindings.cpp`, `substitution.cpp` and `instances.cpp` do not include `walker.hpp`.

**Where it differs from the plan:**

- `bindings.cpp` is new. The plan names no file for the bodies of the engine; in `generics.cpp` they would still need `walker.hpp`.
- `state_of`, `tally` and `mentions` are private, as nothing outside the engine calls them.
- Four operations are public that the plan does not list: `of_instance`, `owner_arguments` (the substitution that `record_use` did), `unify_argument` and `asked` (the uses of `matched_` and `asked_`). The two named operations of the state arithmetic are `first_unfixed` and `close_unfixed`.
- `Matched` and `Asked` moved now and not in step 13, since the memos hold them. `is_open` is a free function in `bindings.hpp`, and `Walker::is_open` calls it (E8).
- `Walker::bound_to`, which nothing called, is gone.

New tests of `AnalysisGenerics`, which ask the engine without a walker: `AnInstanceBindsTheParametersOfItsStruct`, `AnArgumentReplacesWhatTheResultAloneBinds`, `TheFirstParameterThatNothingFixesIsFound`, `WhatNothingFixesIsClosed` and `AUseOnAReceiverFixesTheParametersOfTheMethodOnly`. Before state (b) the file did not compile, as there was no `BindingEngine`. Four deliberate errors in `bindings.cpp` (the given owner ignored, the skipped parts not counted, the unbound not marked failed, the state of a kept match not taken) each failed at least one test of `AnalysisGenerics`; the last was found by two older tests, not by the new ones.

**Guard G holds.** Allocation calls are the same number as after step 9 in all 15 programs. Peak working set at most +0.72% (generic_chain_9000, pass 2). Time, the largest differences:

| Program | Pass 1 | Pass 2 | Limit |
|---|---:|---:|---:|
| uses | -0.52% | +2.26% | 2% |
| impls_4000 | +1.04% | +1.27% | 2% |
| generic_chain_9000 | +0.72% | +0.98% | 2% |
| array_lengths_8000 | +0.53% | +0.87% | 2% |

`uses` is over its limit in one pass only; its runs in that pass spread from 7,510 to 7,971 ms, against 7,534 to 7,594 ms for the reference. This was not explained. Most programs are a little slower in both passes, all but `uses` by less than 1.3%. No line was marked BUSY, load 9 to 17%.

Check **C** passes with the same one failing test. After each of the three states, `compare.mjs full` against `build/slice6-step9/`: 3,576 runs equal; `nex_dump` of `build/slice6-base/` against that of the state, `full --dump`: 510 runs equal. `clang-tidy` on the nine `.cpp` files that this step touches reports only the four public members of `Merging` in `persistent_arrays.hpp` named in step 10. The slow tests were not run. Accepted build: `build/slice6-step11/`, the build that was timed.

## Step 12 · Memos of the engine · (a) rejected, (b) accepted

29 December 2026, each part built alone on the state of `build/slice6-step11/`.

**(a) `FlatMap` memos: the threshold missed, so removed.** `mentions_`, `states_`, `matched_`, `asked_` and `bound_numbers_` were `FlatMap`, each key built once before the computation and the value inserted after it.

| Check | Required (one of the two) | Before → after |
|---|---|---:|
| gtypes_1600, allocations | -3% or more | 1,481,717 → 1,462,607 (-1.29%) |
| gresults_4000, allocations | -3% or more | 2,241,667 → 2,213,734 (-1.25%) |

It gains elsewhere, which the threshold does not name. Against step 11, pass 1 and pass 2:

| Program | Time | Peak working set | Allocations |
|---|---:|---:|---:|
| receivers | -4.72%, -5.02% | -3.10%, -3.04% | -25.3% |
| uses | -4.94%, -5.46% | -1.82%, -1.81% | -5.5% |
| instances_each | -3.69%, -3.74% | -2.14%, -2.16% | -7.7% |
| generic_chain_9000 | -1.86%, -2.64% | -1.30%, -1.42% | -1.6% |
| gresults_4000 | -1.82%, -2.38% | -1.36%, -1.58% | -1.25% |
| gmix_1000 | -1.98%, -1.63% | -1.03%, -1.23% | -1.3% |

No program was slower by more than 1.09% (constants_10000, pass 1), whose peak was +1.13% and +0.87%; no allocation count was higher. Its output was equal in both comparisons below. It was not timed against step 9, nor together with (b), and neither the whole test suite nor `clang-tidy` was run on it. The patch, with a test of the key of `matched_`, is kept in the untracked `build/slice6-step12a.patch`; it applies to the state after step 11, and on top of (b) `bindings.hpp` needs merging by hand. Whether these gains are worth a changed threshold is the owner's decision.

**(b) A tally in one packed word: accepted.** `tallies_` holds a `CompactOptional<std::uint32_t>` for each node, 4 bytes in place of 12: the count of the fixed parameters, and in the lowest bit whether one is error.

| Check | Required | Pass 1 | Pass 2 |
|---|---|---:|---:|
| receivers, peak working set against step 11 | -1.5% or more | -2.63% | -2.55% |

Also lower: uses -2.15% in both passes, instances_each -1.72% and -1.70%. New test: `AnalysisGenerics.AnErrorAmongManyArgumentsMakesTheTypeError`. It passed before the change, as the behaviour is the same. Four deliberate errors (the flag not packed, the count read with the flag, the flag or the count of a child lost) each failed at least one test of `AnalysisGenerics`; the lost flag of a child failed the new one only.

**Guard G holds for (b), against `build/slice6-step9/`.** Allocation calls are the same number as after steps 9 and 11 in all 15 programs. Peak working set at most +0.76% (generic_chain_9000). Time, the largest differences, with those against step 11 beside them:

| Program | Step 9, pass 1 | Step 9, pass 2 | Step 11, pass 1 | Step 11, pass 2 | Limit |
|---|---:|---:|---:|---:|---:|
| generic_chain_9000 | +1.13% | +0.33% | +0.02% | -0.30% | 2% |
| gconform_2500 | +0.89% | +0.40% | +0.30% | +0.12% | 2.2% |
| impls_4000 | +0.71% | +0.46% | -0.02% | -0.44% | 2% |
| gresults_4000 | +0.59% | +0.39% | -0.31% | -0.32% | 2% |

Against step 11 no program is slower by more than 0.30%. The peak of constants_10000 is +1.05% and +1.01% there (0.2 MiB), but -0.28% and +0.25% against step 9, the reference of the guard; its allocations are the same in calls and bytes. No line of any of the three timings was marked BUSY, load 10 to 17%.

Check **C** passes with the same one failing test. `compare.mjs full` against `build/slice6-step9/`: 3,576 runs equal; `nex_dump` of `build/slice6-base/` against that of this build, `full --dump`: 510 runs equal. `clang-tidy` on `bindings.cpp`, `substitution.cpp` and `analysis_generics_test.cpp` reports only the four public members of `Merging` in `persistent_arrays.hpp` named in step 10. The slow tests were not run. Accepted build: `build/slice6-step12/`, the build that was timed.

After the timing, `Merging::parts()` became the static `PersistentArrays::parts_of(frame)`, which makes `Merging` a plain struct as `clang-tidy` asks. It returns the same span, and it was not timed on its own.

## Step 13 · `InferenceState` and requirement types out of `walker.hpp` · accepted, with the hashed maps

29 December 2026. The move and the hashed maps were built and measured apart, then guard G was measured on the final state.

**The move.** `inference.hpp` holds `Solution`, `SolutionKey`, `Inference`, `Filling`, `Suspended`, `PendingCatch` and the plain struct `InferenceState`, and `requirements.hpp` holds `NeedGroup`, `Misses` and `NeedSearch`. `Walker` has one `InferenceState inference_` in place of six members. `under_way(inference_)` is a free function, as a member function makes `clang-tidy` ask for private data. No type that E1 of the plan lists is declared in `walker.hpp` (checked by search). The step review found that R2 also covers `FillWork`, which E1 does not list, so it moved to `inference.hpp`. It also found that `learn_arcs` skipped a reader with no number where `map::at` had thrown, so it now throws `std::logic_error`. Both changes came after the timings below, which do not cover them. E4 was done by slice 5 (`work.hpp`), and `Matched` and `Asked` moved in step 11.

The move alone against `build/slice6-step9/`: the same allocation calls as after step 12 in all 15 programs, no program over its limit in both passes (generic_chain_9000 +2.39% and +0.97%, uses -2.42% and +2.59%), both comparisons below equal.

**The hashed maps: accepted.** `NeedSearch::numbers` and `Walker::typed_` are a `FlatMap` by the three numbers of a node (`need_key`). Nothing walks either.

| Check | Required | Pass 1 | Pass 2 |
|---|---|---:|---:|
| constants_10000, time against the move alone | -3% or more | -4.55% | -5.17% |

Also against the move alone: array_lengths_8000 -3.78% and -5.11% of time; allocation calls of constants_10000 -6.8%, array_lengths_8000 -3.2%, gneeds_3000 -2.1%. In that timing `uses` was over 2% in both passes (+4.20%, +10.34%) and `instances_each` in one (-3.22%, +4.60%), while the machine was busier (load up to 24%, no line BUSY). Neither showed again in the two timings below, on a quieter machine.

**Guard G holds for the final state.** Time, the largest differences and the programs of constants, against steps 9 and 12:

| Program | Step 9, pass 1 | Step 9, pass 2 | Step 12, pass 1 | Step 12, pass 2 | Limit |
|---|---:|---:|---:|---:|---:|
| impls_4000 | +0.71% | +1.63% | +0.34% | +0.45% | 2% |
| instances_2500 | -0.39% | -0.48% | +0.91% | +0.29% | 2% |
| mixed_800 | +0.07% | +0.48% | -0.13% | -0.04% | 2% |
| uses | -0.63% | -0.95% | -0.24% | +0.01% | 2% |
| constants_10000 | -4.12% | -5.22% | -4.06% | -4.67% | 2% |
| array_lengths_8000 | -4.10% | -3.79% | -4.02% | -3.84% | 2% |

Peak working set at most +0.56% against step 9 (generic_chain_9000) and +0.47% against step 12; constants_10000 -1.5% and -1.3% against step 9. No allocation count is higher in calls. The bytes asked of the allocator are higher in the programs of constants, at most +1.5% (constants_10000). No line was marked BUSY, load 9 to 17%.

**Tests.** The move changes no behaviour, so it has no new test; the existing ones cover it. New: `AnalysisConstants.NodesThatDifferInOneFieldHaveKeysOfTheirOwn`, written after the change, when a deliberate error (the place of a run of defaults left out of the key) passed all 725 `Analysis*` and corpus tests. With it that error fails. The same error in the kind or the id fails `ADefaultThatALengthReadsInItsOwnCycleOfNeedsIsTypedFirst`.

Check **C** passes with the same one failing test. `compare.mjs full` against `build/slice6-step9/`: 3,576 runs equal; `nex_dump` of `build/slice6-base/` against that of this build, `full --dump`: 510 runs equal. `clang-tidy` on `aggregates.cpp`, `generics.cpp`, `requirements.cpp`, `results.cpp`, `walker.cpp` and the test reports nothing. The slow tests were not run. Accepted build: `build/slice6-step13/`, the build that was timed.

## Step 14: close

29 December 2026. Final build `build/slice6-step14/`, against the merged slice 5 build `build/slice6-base/`.

**Checks.** The full `tidy` target found errors that the runs on single files had not: the member function added to `Method` in step 5 made its public members an error, and `persistent_arrays_test.cpp` had four implicit widenings and one test over the complexity limit. `types()` is now the free function `types_of`, the casts are explicit and the test is two tests. A full run of all 3,178 tests had one failure, `NexFrontendMeasure.WrapperPassesAPathWithSpaces` (PowerShell policy); after the last one-line cast the tests of that file passed again (19 of 19), `format-check` passed and `tidy` passed on the file. The largest figures that the scaling tests print are 7.5 s of type check and 812 MiB of peak; no bound was changed.

**Output.** `compare.mjs full`: no difference. `full --control`: exactly the one flipped run. `full --dump` with `nex_dump`: no difference.

**Speed and memory.** `bench.py` twice, two passes each, at a load of 9 to 11% and with no BUSY line. The changes are the smallest and largest of the four passes.

| Program | Time | Peak working set | Allocation calls |
|---|---|---|---|
| array_lengths_8000 | -15.6 to -15.4% | -1.57 to -1.31% | -30.4% |
| constants_10000 | -21.3 to -20.8% | -2.65 to -2.01% | -48.6% |
| gbodies_1200 | -1.9 to -1.7% | -0.31 to -0.16% | -6.1% |
| gconform_2500 | -2.3 to -2.2% | -0.11 to +0.00% | -8.0% |
| generic_chain_9000 | -0.8 to -0.5% | +0.33 to +0.70% | -3.6% |
| gmix_1000 | -2.2 to -1.9% | -0.23 to +0.00% | -6.5% |
| gneeds_3000 | -9.0 to -8.5% | -0.92 to -0.65% | -21.5% |
| gresults_4000 | -1.1 to -0.7% | -0.20 to +0.11% | -3.8% |
| gtypes_1600 | -3.2 to -2.9% | -0.07 to +0.04% | -10.6% |
| impls_4000 | -1.1 to -0.9% | -0.29 to -0.21% | -5.0% |
| instances_2500 | -2.0 to -1.5% | -0.52 to -0.24% | -9.0% |
| instances_each | -3.7 to -3.3% | -1.72 to -1.69% | -28.1% |
| mixed_800 | -1.2 to -0.9% | -0.27 to -0.07% | -4.2% |
| receivers | -10.1 to -9.8% | -2.69 to -2.59% | -75.6% |
| uses | -6.7 to -6.2% | -2.20 to -2.15% | -44.3% |

**Kept:** steps 3, 5, 8, 9, 11 and 13, the signature module of step 10 and the packed tallies of step 12. **Rejected:** step 4, step 6 (chunks), step 7 (hash in the table slot), the hashed store of step 10 and the hashed memos of step 12. Their numbers are in the sections above.

**Counterexample review.** An independent agent compared `build/slice6-base/` with `build/slice6-step14/` on about 47,400 generated and mutated programs (about 103,000 runs: `nex_dump`, and for some of them the seven forms of `nex check`), of which about 34,200 reached the analysis. It found no difference in output, exit code or numbering and no crash. It did not cover lists over 4,113 parameters or packages of more than two modules.

**Branch review.** No code defect found by reading. Its findings on the record:

- **R2 was not met as first written**: `walker.hpp` declares `scope_function_`, `scope_names_`, `conditional_`, `needs_`, `learned_`, `missed_`, `case_payloads_`, `assigned_`, `said_` and the type `Agreement`. On 29 December 2026 the owner amended R2 to list them. The three constraint members that the first wording listed are in `member_tables.hpp`. Step 13 had checked types, not data members.
- **Below the plan's expectations:** receivers about -10% of time (expected -15 to -25%), impls about -1% (-3 to -6%), generic_chain under -1% (-4 to -7%), gmix about -2% and instances_2500 -1.5 to -2% (-3 to -6%), gresults about -1% and gtypes about -3% (-4 to -7%), instances_each about -3.5% (-5 to -10%), gbodies under -2% (-2 to -4%).
- **Rollback:** steps 3 to 14 are one change, so the way back is the whole of it, not one step.

**Final comparisons**, on `build/slice6-final/`, built after the last edits:

| Command | Reference | Result |
|---|---|---|
| `compare.mjs full` | `build/slice6-reference/nex.exe` (765a180), SHA-256 `6669729e...d88c58d` | 3,576 runs, 0 different |
| `compare.mjs full --control` | the same | only the flipped run reported |
| `compare.mjs full --dump` | `build/slice6-base/nex_dump.exe`, SHA-256 `2765e18f90714f0fd8bb06359e1da6aede6f791549fcd185416215392924e52a` | 510 runs, 0 different |

SHA-256 of the final build: `nex.exe` `005aafddbebca77b001f628df107a2abf7ae1eb5cdf4004cf2ca76b5f9af43bc`, `nex_dump.exe` `064370db5446b2563dd12fd52c32534bd8390413968421ab4c7c38e86ab95313`.

**Checks on the committed sources.** On the sources of `51c6715`, with only documents and the ledger changed on top: the build, `format-check` and `tidy` pass, and of 3,178 tests only `NexFrontendMeasure.WrapperPassesAPathWithSpaces` fails (PowerShell policy). Eight tests are skipped (the symbolic link tests and `NonRegularFileIsNx0001`).
