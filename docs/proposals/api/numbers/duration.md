# Duration

**Status:** proposed, not built; `nex check` rejects it · **Rating:** P2 ([#2](../../feature-review.md#2-duration-p2)) · **Decided:** duration suffixes are cut ([ADR 0021](../../../decisions/0021-feature-audit-rulings.md), ruling 33). Nothing here binds the project unless an accepted decision record says so.

## What it is

A time span that carries its unit, so a bare number cannot be read as the wrong one. It is what [`Instant`](instant.md) differences give.

## Nex

```nex
fn timeout() -> Duration {
    return Duration.milliseconds(250)
}
```

## Rust

```rust
use std::time::Duration;

fn timeout() -> Duration {
    Duration::from_millis(250)
}
```

## C++23

```cpp
#include <chrono>

std::chrono::milliseconds timeout() {
    return std::chrono::milliseconds{250};
}
```

## Design

- Typed constructors such as `Duration.seconds(30)` and `Duration.milliseconds(250)` ([feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md#text-numbers-and-time), prototype).
- Verify conversion overflow.
- No literal suffixes. Calendars and time zones are cut too (ruling 33).

## Open

- The list of constructors, the accessors, the arithmetic and what overflow does.
- The [reference](../../../reference.md) still holds `30s` back for a later duration literal, although ruling 33 cuts duration suffixes. One of the two should change.
