# 0016. Adaptive source loading

- Status: accepted (the approach and the memory exception, by the owner on 21 December 2026; the measured constants are open to review)
- Date: 2026-12-21

## Context

Reading the source files of a package is the largest cost of `nex check` for a package of many small files: for a package of 1,000 small files most of a run of 103 to 105 ms is the file system (a status query, an open and a read for each file), not the compiler, and reading ahead brings the run to 43 to 44 ms. The [slice 4 refactor](https://github.com/negexx/nex/blob/765a180/docs/reviews/slice-4-refactor-results.md) tried a threaded loader as a prototype (step 24): 34 to 40% faster end to end on 1,000 files, but 12.5 to 13.4% more peak working set, where the plan allows 5%, so it was rejected. The owner then asked for it to be built properly, as an adaptive loader, with an exception to the 5% gate for the fixed overhead of the threads. The measurements below show where that overhead is, and that it is only paid by the packages that gain from it.

## Decision

- **One path, two ways of reading.** `load_directory` lists the files in path order as before, builds the list of the files to read and takes them in that order. A `Reads` object gives the file at an index: with no reader thread it reads the file when it is asked for; with reader threads it has them read ahead and hands the files over in the same order. The loader, which alone writes the source map, the modules and the diagnostics, is the same in both cases, so the file ids, the modules, the diagnostics and their order are those of reading one by one by construction, and not by a comparison afterwards.
- **Adaptive.** A package of fewer than `kParallelFromFiles` (16) source files is read by the caller alone, and starts no thread. From 16 files, `kReaderThreads` (4) threads read ahead. If a thread cannot be started, the loader goes on with those it has, down to none.
- **Bounded.** The readers are at most `kFilesInFlight` (64) files ahead of the loader, and the files that they have read and the loader has not taken hold at most `kBytesInFlight` (16 MiB) between them. A reader reserves the size of a file, measured after the file is opened, before it reads it, and waits for room. The file that the loader waits for is always allowed, whatever the bytes, so nothing can wait for itself, and a file larger than the whole budget is read alone. A file over the size limit holds nothing, because it is not read. At most as many files are open as there are readers.
- **Errors.** Everything that is a diagnostic (a file that is missing, a directory, a link, a file too large, a short read) is made by the same functions as before, `open_source`, `read_text_bytes` and `add_text`, which `read_source` is now made of, and is kept as the result of that file. An exception from a read (`std::bad_alloc` for one) is kept with the file and thrown again where the loader takes that file, so it is the exception of the first file in path order that throws, as in a sequential read, and the loader leaves through its destructor, which stops and joins the readers. No file after it is added.
- **Portable and simple.** `std::thread`, `std::mutex` and `std::condition_variable` only, with one mutex and one condition, and `Threads::Threads` for CMake. No platform call, no atomics, and no use of the number of cores: four readers were measured on a machine with more and the same four are used everywhere. The readers are `std::thread`, not `std::jthread`: see below.
- **A test seam, `LoadPolicy`.** The thresholds and the bounds are fields of a policy, which `nex check` leaves at its defaults, so that the tests can reach each path at any size: the readers, the window, the byte budget, and a hook called on the reading thread before each read.

## Measured

Method: the same sources built twice, with the threshold at "never" and at 0, on clang-cl and MSVC, Release, each package timed alternately by one driver in a quiet machine (a round is discarded if a build tool runs), median of 15 to 30 runs of `nex check --emit=interface`, outputs compared by hash. Every file is a one-line module. Memory is the peak working set and the peak of the heap in the reading phase, from the same probes as the rest of the refactor, against the code before the loader (step 22).

**The crossover.** Time of four readers against reading by the caller, as a change, clang-cl / MSVC:

| Files | 6 | 8 | 10 | 12 | 14 | 16 | 20 | 24 | 28 | 32 | 40 | 64 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Change (%) | +0.8 / -3.5 | -0.1 / -2.9 | -3.8 / -1.6 | -2.6 / -3.8 | -4.3 / -4.9 | -5.3 / -5.6 | -8.4 / -7.1 | -8.6 / -11.5 | -7.0 / -15.9 | -12.6 / -9.4 | -16.9 / -17.3 | -31.9 / -25.8 |

At 128, 256, 512 and 1,000 files (15 runs): -38 / -34, -46 / -45, -53 / -54 and -58 / -58. The two ways take the same time at about 6 to 8 files. 16 is the least size at which four readers are at least 5% faster on both compilers, in both of the two runs, and the rule is the one that sets the constant; a gain below it is under a millisecond, and every package that gains pays the memory below. The cost of the threads at 1 to 4 files, from the first run, in which they were started for every package (and were jthreads, see below), was -0.4 to +4.4%, which the threshold removes.

**The number of readers.** At 1,000 files (clang-cl, against reading by the caller, and the memory against the code before the loader):

| Readers | Time at 1,000 files | Peak working set (8 to 1,000 files) |
|---|---|---|
| 2 | -44% | +0.36 to +0.46 MB |
| 3 | -58 to -61% | not measured on the final build |
| 4 | -66 to -69% | +0.46 to +0.58 MB |
| 6 | -72 to -74% | +0.57 to +0.68 MB |
| 8 | -75 to -76% | +0.63 to +0.85 MB |

Four are the knee: two more readers give 6 points of time for 0.14 MB, and the time of a package at the threshold (64 files: -22 / -19% with 2, -32 / -26% with 4, -34 / -31% with 6) hardly moves.

**The overhead, and where the 5% gate is not kept.** The first thread costs 360 KB of peak working set, which one file with one thread also shows, and the three more together about 100 to 220 KB (measured, not broken down). With the defaults:

| Workload | Time | Peak working set | Heap of the reading phase |
|---|---|---|---|
| 1 to 8 files (read by the caller) | within the noise of the method | +0.1 to +0.3% | unchanged |
| 16 files | -3 to -4% | +0.46 to +0.53 MB (+9.8 to +11.3%) | +4.6 KB |
| 32 files | -10 to -12% | +0.47 MB (+9.9 to +10.5%) | +8.6 KB |
| 64 files | -20 to -24% | +0.43 MB (+9.2 to +9.3%) | +16 KB |
| 1,000 files | -58% | +0.51 to +0.58 MB (+7.5 to +8.5%) | +16 KB (+4.0%) |
| 64 files of 1 MiB | -26 / -30% | +0.43 MB (+0.6%) | +16 KB (+0.0%) |
| 20,000 names, 20,000 errors, 20,000 short lines, 2,000 lines, 2,000 mixed (below 16 files) | unchanged, but for `line2000` on MSVC (see below) | within ±3.1% | +0.0% |

A package below 16 files is the code before the loader plus 4 to 16 KB (+0.1 to +0.3%) of larger code. A package from 16 files pays a fixed 0.43 to 0.59 MB, which is 8 to 11% of the peak of a package of 16 to 1,000 small files and 0.6% of one of 64 MB, and is faster for it. **The 5% gate on the peak working set is waived for this and only this: the fixed cost of the reader threads, in packages that have them.** It is not waived for the heap, which is a few KB, nor for any other workload, and it is still checked for every change.

One small workload is slower on one compiler: `line2000` (one 20 KB file) with MSVC, +6 to +8%. The loader does no work for it that the old code did not: it is code placement, since the same source linked in another order is as slow. The [record](https://github.com/negexx/nex/blob/765a180/docs/reviews/slice-4-refactor-results.md#the-adaptive-source-loader) has the measurements.

## Alternatives that were measured and rejected

| Alternative | Why not |
|---|---|
| `std::jthread` for the readers | the stop token of a jthread makes the program load `msvcp140_atomic_wait.dll` at start, which cost 0.7 MB of peak working set in every run, even of one file and with no thread started, and so would break the promise that a small package is not slower. The loader has its own stop flag, so plain threads that it joins are enough |
| Threads for every package (a threshold of 0) | +0.1 to +4.4% at 1 to 4 files, and the memory above for nothing |
| A threshold by the size of the files, or by a probe of the first reads | more code, and the count of files predicted the gain in the packages measured (one-line modules, and 64 files of 1 MiB); the sizes are bounded by the byte budget anyway |
| A thread per file, or a pool shared with the later stages | a thread per file costs a thread start for each; a shared pool has no user before the checker exists |
| Readers by the number of cores | not portable to measure, and four were the knee; a machine with fewer cores still overlaps the waits on the file system |
| Two readers (as in the prototype of step 24, which also used jthreads) | -44% against -66% at 1,000 files, for 0.1 MB less |

## Consequences

- A package of 16 files or more is read in a fraction of the time (-55% at 1,000 files), at 0.5 to 0.6 MB more peak working set. A smaller one is unchanged.
- The loader is the first code of the compiler with threads, and has a place for the next one: the same shape (an ordered publisher over parallel workers) fits parsing, if it ever measures well. The frontend, `nex_support` and `nex_names` have no thread: only `nex_cli` links `Threads::Threads`.
- The tests cover the way of reading, not the timing: results equal to reading one by one with 1 to 8 readers and with delays that reorder the completions, bounds that stall the readers (one file ahead, no bytes), the bytes in flight against the budget, an exception from a read in both ways, the first exception in path order, the files read on the caller below the threshold and off it from the threshold, and a 40-round stress. Three seeded faults (no bypass for the awaited file, no byte budget, a lost exception) each fail them. There is no race detector on the build machine, so the design is kept to one lock and one condition, and a review of the code looked for deadlocks, lost wake-ups and lifetime errors (see the record).
- To revisit: the threshold and the readers on a network file system or a slow disk, where the waits are longer and the gain starts earlier; the byte budget (16 MiB) if the files that packages have are much larger than the ones measured (64 MiB of a package were read at the same peak as before); and the exception to the gate, if the sources of the compiler later keep a thread pool for other work, since then the cost is paid once and not by the loader.
