# Instant

**Status:** proposed, not built; `nex check` rejects it · **Rating:** P2 ([#3](../../feature-review.md#3-instant-p2)). Nothing here binds the project unless an accepted decision record says so.

## What it is

A reading of a monotonic clock, for measuring elapsed time. It is not the time of day: that is the wall-clock `SystemTime`.

## Nex

```nex
fn measure() -> Duration {
    let start = Instant.now()
    work()
    return start.elapsed()
}

fn work() { }
```

## Rust

```rust
use std::time::{Duration, Instant};

fn measure() -> Duration {
    let start = Instant::now();
    work();
    start.elapsed()
}

fn work() {}
```

## C++23

```cpp
#include <chrono>

void work() {}

auto measure() {
    auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::steady_clock::now() - start;
}
```

## Design

- `Instant.now()` is monotonic; `SystemTime` is wall-clock time ([feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md#text-numbers-and-time), prototype).
- `elapsed` gives a [`Duration`](duration.md).
- Verify the clock source.
- It belongs to the hosted layer, `std`. Tests of hosted programs measure elapsed time with an injected clock ([library priorities](https://github.com/negexx/nex/blob/765a180/docs/language/library-priorities.md)).

## Open

- How a test injects a clock.
- What `SystemTime` offers.
