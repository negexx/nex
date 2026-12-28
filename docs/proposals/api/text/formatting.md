# Formatting

**Status:** proposed, not implemented · **Rating:** not rated; [#75](../../../language/feature-review.md#75-checked-formatting-to-a-writer-p2), [#76](../../../language/feature-review.md#76-formatting-into-fixed-storage-p2), [#77](../../../language/feature-review.md#77-explicit-owned-formatting-p2) and [#78](../../../language/feature-review.md#78-named-interpolation-inside-format-calls-p2) are P2. It is not approved until it has been measured and optimized for speed and memory. Nothing here binds the project unless an accepted decision record says so.

## What it is

One checked literal, `f"..."`, written straight into its destination: a [`String`](string.md), a fixed buffer or the console. A type joins by declaring `Show`. Stand-ins have been [measured](#benchmarks).

## Nex

```nex
fn report(edit out: String, name: str, count: u32) throws(AllocError) {
    out.append(f"Hello {name}, {count} messages")?
}
```

## Rust

```rust
use std::fmt::Write;

fn report(out: &mut String, name: &str, count: u32) -> std::fmt::Result {
    write!(out, "Hello {name}, {count} messages")
}
```

## C++23

```cpp
#include <cstdint>
#include <format>
#include <iterator>
#include <string>
#include <string_view>

void report(std::string& out, std::string_view name, std::uint32_t count) {
    std::format_to(std::back_inserter(out), "Hello {}, {} messages", name, count);
}
```

## Design

### API

```text
format(f"...") -> String throws(AllocError)
format_into(edit dst: ViewMut<u8>, f"...") -> Option<str> from dst     .none if it does not fit
```

```text
out.append(f"{path}: {count:>6} files, {mask:08x}\n")?
print(f"{path} done")                      // allocates nothing
let s = f"{path}"                          // rejected: an f literal is not a value
let s = format(f"{path}")?                 // a new String, also the way to copy a str
```

Holes take integers, `bool`, `str`, `String`, payload-free enums and any type that declares `Show`, with width, zero fill, `>`, `x` and `b`. One write method per type needs five calls and five `?` for one line; `format("{}", x)` needs varargs; interpolation yielding a `String` hides an allocation.

### Your own types: `show`

```text
interface Show {                                  // built in
    fn show(edit out: TextOut) throws(WriteError)
}

struct Point: Show {                              // or: impl Show for Point
    x: i32
    y: i32

    fn show(edit out: TextOut) throws(WriteError) {
        out.append(f"({self.x}, {self.y})")?
    }
}

out.append(f"at {p}")?          // "at (3, 4)"
print(f"at {p}")                // no String is built
```

`Show` is a [declared interface](../../../language/reference.md#conformance), like any other: a type with a matching `show` method that does not declare `Show` cannot fill a hole. `TextOut` is a built-in destination: a `String`, a fixed buffer or the console. It has `append` for a `str` or an `f"..."`. Writing to it, not to a `String`, keeps `print` free of allocation. Its exact surface, and what `print` does with a `WriteError`, are open.

## Compared

| | Nex proposal | Rust | Go | C++23 |
|---|---|---|---|---|
| Out of memory | Must be handled | Aborts | Fatal | Exception |
| Formatting | Checked literal | Macro | Runtime format string | Checked format string |

## Measurements

### Benchmarks

Source is in [bench/text](../../../../bench/text); `full.txt` summarizes three launches. **No Nex compiler takes part:** the "Nex" columns are Rust stand-ins that lower the code as a Nex compiler might. Medians of three launches, one pinned logical CPU of an AMD Ryzen 5 5600 on Windows, a machine in normal use. Lower is better. **Timings are noisy:** launches often differ by 30 to 60%. The substring search rows swing by 30% to 150% in many cases, so no conclusion is drawn from them here.

- **`show`:** writing a point into a text took about 12 ns through a window in the destination, 29 to 49 ns through dynamic calls, and 68 ns with Rust's `Display`. The dynamic forms are what to avoid.
- **Appending a formatted line:** 16 ns with one bounds check for the line, against 75 for Rust's `write!`.

## Open

1. The `f"..."` spelling, and that it is never a value.
2. The surface of `TextOut`.
3. Which spelling. This entry uses the `f` literal, `out.append(f"...")`. The rated feature sheets #75 to #77 write `write(out, "Hello {}", name)` and `format(memory, "Hello {}", name)`, and their `format_into` returns a `usize` and throws, where this one returns `Option<str>`.
