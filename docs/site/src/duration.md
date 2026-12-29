---
title: Duration
module: Numbers and time
status: proposed
summary: A time span that carries its unit, so a bare number cannot be read as the wrong one.
order: 30
---
`Duration` is a span of time. Because you build it with a named unit, `250` cannot be mistaken for seconds when you meant milliseconds. Differences between [`Instant`](instant.md) readings give one.

It is not built, and `nex check` rejects it. The feature review rates it P2.

## No literal suffixes

ADR 0021 (ruling 33) cuts duration suffixes, and calendars and time zones with them. The reference still says `30s` is held for a later duration literal. These two contradict each other and one should change. The ADR is the accepted record.

## Not specified

The list of constructors beyond the two below, the accessors, the arithmetic, comparisons and what overflow does are open. The proposal asks to verify overflow in conversions.

## Duration.seconds {status=proposed group="Constructing"}
```sig
static fn seconds(count) -> Duration
```
Builds a duration of `count` seconds.

The parameter type and the behaviour when the value is too large are not specified.

### Parameters
- `count`: the number of seconds.

### Returns
A `Duration`.

### Cost
Not specified.

### Example
```nex
fn interval() -> Duration {
    return Duration.seconds(30)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Duration::from_secs(30)` | `std::chrono::seconds{30}` | C++ keeps the unit in the type, Rust and Nex in the constructor |

## Duration.milliseconds {status=proposed group="Constructing"}
```sig
static fn milliseconds(count) -> Duration
```
Builds a duration of `count` milliseconds.

The parameter type and overflow behaviour are not specified.

### Parameters
- `count`: the number of milliseconds.

### Returns
A `Duration`.

### Cost
Not specified.

### Example
```nex
fn timeout() -> Duration {
    return Duration.milliseconds(250)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Duration::from_millis(250)` | `std::chrono::milliseconds{250}` | Rust has no negative durations. C++ durations are signed. Nex has not said |
