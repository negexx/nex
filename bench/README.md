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

## Comparing two builds

One run of one program says little: this machine's load moves the times by tens of percent from one
run to the next. To compare two layouts, build `parse_storage_bench` from each (a second checkout
for the older one: `git worktree add <dir> <commit>`, and copy this `bench/` folder and
`tests/unit/storage_workloads.hpp` over it when the old commit does not have them; build only the
bench target there, with the same preset), then run the two programs alternately:

```powershell
.\bench\compare_parse_storage.ps1 -Before <old>\bench\parse_storage_bench.exe `
    -After <new>\bench\parse_storage_bench.exe -Alternations 9 -Rounds 31
```

`compare_parse_storage.ps1` runs the programs in the order before, after, then after, before, and
so on, so that a change of load falls on both. For every workload and phase it prints the median of
the runs' medians, the lowest and highest median, and the change; the last column says whether the
two ranges of medians are apart. A change inside the spread is noise. Add `-LogDir <dir>` to keep
each run's output. Keep result logs out of the repository.
