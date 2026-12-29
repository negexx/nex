"""Times two builds of nex on the same programs, interleaved and on one CPU.

  python bench.py <reference exe> <candidate exe> [options] <file, package or pattern>...

  --reps N      runs of each build for a program (default 9); a program over 3 s gets 3
  --passes N    how often all the programs are run (default 2)
  --wait MIN    wait up to MIN minutes in all for a quiet machine, and measure a program
                again when it was not quiet
  --count EXE   a build of nex_count: also print the allocations of each program with it
  --raw FILE    append every time, as one JSON line for each program and pass

The two builds may be the same file: the difference is then the noise floor. Each line gives the
medians of the wall time of `check <file>`, their difference, the ranges, the median peak working
set and the median peak committed memory (PeakPagefileUsage), and the load of the whole machine
meanwhile (the timed program alone is one CPU of them all).
BUSY marks a line that is not to be used: a build tool was running just before or just after the
runs of the program, or the load was over LOAD_LIMIT. The names of the tools are read only at those
two moments, so a short build between them shows in the load alone, or not at all.
A program that `check` rejects is timed too, as the worst cases end in NX0605, but both builds must
give the same exit status and standard error. A pattern such as w/*.nex is expanded here, as not
every shell does it. Windows only.
"""

import argparse
import ctypes
import ctypes.wintypes as wintypes
import glob
import json
import os
import re
import statistics
import subprocess
import sys
import time

BUILDERS = re.compile(
    r'^"(cl|clang-cl|clang-tidy|ninja|ctest|link|lld-link|cargo|rustc)\.exe"', re.I | re.M)
CPU = 10
LONG_MS = 3000
LONG_REPS = 3
LOAD_LIMIT = 25  # per cent of all the CPUs


class MemoryCounters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
        (name, ctypes.c_size_t)
        for name in ("peak_working_set", "working_set", "peak_paged_pool", "paged_pool",
                     "peak_nonpaged_pool", "nonpaged_pool", "pagefile", "peak_pagefile")]


kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
kernel32.GetCurrentProcess.restype = wintypes.HANDLE
kernel32.SetProcessAffinityMask.argtypes = [wintypes.HANDLE, ctypes.c_size_t]
kernel32.GetSystemTimes.argtypes = [ctypes.c_void_p] * 3
psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]


def busy():
    """The programs that are building something now, by name."""
    listed = subprocess.run(["tasklist", "/fo", "csv", "/nh"], capture_output=True, text=True,
                            errors="replace", check=True).stdout
    return sorted({name.lower() for name in BUILDERS.findall(listed)})


def system_times():
    """The idle time and all the time of the CPUs so far, in one unit."""
    idle, kernel, user = (ctypes.c_ulonglong() for _ in range(3))
    if not kernel32.GetSystemTimes(*map(ctypes.byref, (idle, kernel, user))):
        raise ctypes.WinError(ctypes.get_last_error())
    return idle.value, kernel.value + user.value  # the kernel time has the idle time in it


def run(exe, file):
    """One check: its wall time in ms, its peak working set and peak commit in MiB, its result."""
    start = time.perf_counter()
    process = subprocess.Popen([exe, "check", file], stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE)
    _, err = process.communicate()
    ms = (time.perf_counter() - start) * 1000
    if process.returncode not in (0, 1):  # 1: the program has errors, as the worst cases do
        raise SystemExit(f"{exe} check {file}: exit {process.returncode}: {err[:300]!r}")
    counters = MemoryCounters()
    counters.cb = ctypes.sizeof(counters)
    if not psapi.GetProcessMemoryInfo(int(process._handle), ctypes.byref(counters), counters.cb):
        raise ctypes.WinError(ctypes.get_last_error())
    peaks = (counters.peak_working_set / 1048576, counters.peak_pagefile / 1048576)
    return ms, peaks, (process.returncode, err)


def measure(exes, file, reps):
    """The runs of each build, the order of the two turned round each time."""
    first = [run(exe, file) for exe in exes]  # also fills the file cache
    given = first[0][2]
    if max(ms for ms, _, _ in first) > LONG_MS:
        reps = min(reps, LONG_REPS)
    runs = ([], [])
    for at in range(reps):
        for side in ((0, 1) if at % 2 == 0 else (1, 0)):
            ms, peaks, result = run(exes[side], file)
            if result != given:
                raise SystemExit(f"{file}: {exes[side]} gave exit {result[0]} and"
                                 f" {len(result[1])} bytes of standard error, not exit {given[0]}"
                                 f" and {len(given[1])} bytes: the output differs")
            runs[side].append((ms, peaks))
    return runs


def quiet_measure(exes, file, options, deadline):
    """measure() on a quiet machine, or the last try; then the load and what was running."""
    while True:
        while (before := busy()) and time.monotonic() < deadline:
            time.sleep(10)
        idle, total = system_times()
        runs = measure(exes, file, options.reps)
        idle_after, total_after = system_times()
        load = 100 * (1 - (idle_after - idle) / (total_after - total))
        others = sorted(set(before) | set(busy()) | ({"load"} if load > LOAD_LIMIT else set()))
        if not others or time.monotonic() >= deadline:
            return runs, load, others


def programs(patterns):
    """The files and packages that the patterns name, each of which must exist."""
    found = []
    for pattern in patterns:
        matches = [pattern] if os.path.exists(pattern) else sorted(glob.glob(pattern))
        if not matches:
            raise SystemExit(f"no such file, package or match: {pattern}")
        found += matches
    return found


def allocations(exe, file):
    """The line that nex_count prints last."""
    lines = run(exe, file)[2][1].decode(errors="replace").splitlines()
    if not lines or not lines[-1].startswith("ALLOC "):
        raise SystemExit(f"{exe} is no build of nex_count: its last line has no ALLOC")
    return lines[-1]


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("reference")
    parser.add_argument("candidate")
    parser.add_argument("files", nargs="+")
    parser.add_argument("--reps", type=int, default=9)
    parser.add_argument("--passes", type=int, default=2)
    parser.add_argument("--wait", type=float, default=0)
    parser.add_argument("--count")
    parser.add_argument("--raw")
    options = parser.parse_args()
    exes = (os.path.abspath(options.reference), os.path.abspath(options.candidate))
    for exe in (*exes, *([options.count] if options.count else [])):
        if not os.path.isfile(exe):
            raise SystemExit(f"no such executable: {exe}")
    files = programs(options.files)
    if not kernel32.SetProcessAffinityMask(kernel32.GetCurrentProcess(), 1 << CPU):
        raise ctypes.WinError(ctypes.get_last_error())
    deadline = time.monotonic() + options.wait * 60
    for number in range(1, options.passes + 1):
        for file in files:
            runs, load, others = quiet_measure(exes, file, options, deadline)
            name = os.path.splitext(os.path.basename(file))[0]
            times = [[ms for ms, _ in side] for side in runs]
            sets = [statistics.median([ws for _, (ws, _) in side]) for side in runs]
            commits = [statistics.median([commit for _, (_, commit) in side]) for side in runs]
            medians = [statistics.median(side) for side in times]
            change = (medians[1] / medians[0] - 1) * 100
            ranges = "  ".join(f"{min(side):.0f}..{max(side):.0f}" for side in times)
            print(f"pass {number} {name:20} ms {medians[0]:8.1f} {medians[1]:8.1f} {change:+6.2f}%"
                  f"  [{ranges}]  MiB {sets[0]:6.1f} {sets[1]:6.1f}"
                  f" {(sets[1] / sets[0] - 1) * 100:+5.2f}%"
                  f"  commit {commits[0]:6.1f} {commits[1]:6.1f}"
                  f" {(commits[1] / commits[0] - 1) * 100:+5.2f}%  load {load:.0f}%"
                  + (f"  BUSY {','.join(others)}" if others else ""), flush=True)
            if options.raw:
                with open(options.raw, "a", encoding="utf-8") as raw:
                    raw.write(json.dumps({"pass": number, "program": name, "busy": others,
                                          "load": load, "ms": times, "mib": sets,
                                          "commit": commits}) + "\n")
    if options.count:
        for file in files:
            print(f"{os.path.basename(file):24} {allocations(os.path.abspath(options.count), file)}")


if __name__ == "__main__":
    sys.exit(main())
