# Benchmarks

Informational measurement programs. They are not built by default (`EXCLUDE_FROM_ALL`), no test
runs them, and they assert nothing. The numbers that a decision rests on are counts (allocations,
bytes), which `tests/unit/alloc_count_test.cpp` asserts. That test is the executable that counts: it
replaces the global allocation functions. A bench is linked with the default ones, so its times are
the times of the code.

## parse_storage_bench

Times lexing, parsing (parse minus lex) and destroying the tree on the generated files of
`tests/unit/storage_workloads.hpp`, the same files that the allocation test counts.

```sh
cmake --build --preset clang-cl-release --target parse_storage_bench
build/clang-cl-release/bench/parse_storage_bench.exe [rounds]
```

Use a release preset. A round times each workload once and the rounds rotate the order of the
workloads; the table gives the median of the rounds and their minimum and maximum (at least 7
rounds run, 21 by default).

## What the phases are

- `lex`: `lex(map, file)`, the token vector kept alive until the clock stops.
- `parser`: `parse()` minus `lex()`, taken for each round before the median. There is no public
  entry that takes tokens, so this includes freeing the token vector that `parse()` makes (the
  token vector of `lex` alone is freed outside its timing). It is a difference of two noisy times,
  so for a tree of a few nodes (`error-in-every-item`) it is meaningless: it can be negative, and
  its spread is larger than its value. Read `total` there.
- `destroy`: the destruction of the `ParseResult`.
- `total`: `parse()` plus `destroy`, the lexer included.

Below a few microseconds a time is below what the clock and the machine resolve.

## Comparing two builds

One run of one program says little: this machine's load moves the times by tens of percent from one
run to the next, and two runs of the same binary can sit apart in `lex`, which no change touches.
To compare two layouts, build `parse_storage_bench` from each, with the same preset, and run the
two programs alternately.

The older build comes from a second checkout (`git worktree add <dir> <commit>`). Do not build
the old commit's own bench. A bench of an older commit may link the counting allocator
(`tests/unit/alloc_counter.cpp`), and then it would time the counting allocator and not the code,
and it has no `check` rows. So in the old checkout **replace** (copy over, overwriting what is
there) `bench/` and `tests/unit/storage_workloads.hpp` with those of the commit that you compare
against, and build only the bench target there:

```sh
git worktree add <dir> <old commit>
cp -r bench <dir>/                       # replaces <dir>/bench/
cp tests/unit/storage_workloads.hpp <dir>/tests/unit/
cd <dir> && cmake --build --preset clang-cl-release --target parse_storage_bench
```

Then run the two programs alternately (the number of alternations should be even):

```powershell
.\bench\compare_parse_storage.ps1 -Before <old>\build\clang-cl-release\bench\parse_storage_bench.exe `
    -After <new>\build\clang-cl-release\bench\parse_storage_bench.exe -Alternations 10 -Rounds 31
```

`compare_parse_storage.ps1` runs the programs in the order before, after, then after, before, and
so on, so that a change of load falls on both. For every workload and phase it prints the median of
the runs' medians, the lowest and highest median, and the change (`n/a` when the baseline is not
positive); the last column says whether the two ranges of medians are apart. A change inside the
spread is noise. It stops with an error, and prints no comparison, when a run lacks a row for a
phase of a workload, when the two builds list different workloads, or when the `check` rows (the
tokens and nodes of one parse of each workload) differ between runs or builds. Add `-LogDir <dir>`
to keep each run's output. Keep result logs out of the repository.

## Comparing two builds of nex

The tools of the slice 6 refactor ([spec](../docs/specs/2026-12-26-slice-6-refactor.md), [results](../docs/reviews/slice-6-refactor-results.md)). They write their programs to a temporary folder or to the one they are given.

```sh
node bench/compiler/compare.mjs <reference nex.exe> <candidate nex.exe> small|full [--control]
node bench/compiler/compare.mjs <reference nex_dump.exe> <candidate nex_dump.exe> small|full --dump
node bench/compiler/generics.mjs <folder> [shape:n ...]     # the programs that bench.py times
python bench/compiler/bench.py <reference nex.exe> <candidate nex.exe> "<folder>/w/*.nex"
cmake --build --preset clang-cl-release -j 2 --target nex_count nex_dump
```

`compare.mjs` compares every output byte for byte. `nex_dump` prints the library's tables with their raw numbers, which the driver does not show. `nex_count` is the driver with an allocator that counts.
