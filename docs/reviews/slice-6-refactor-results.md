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
