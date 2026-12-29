---
title: Instant
module: Numbers and time
status: proposed
summary: A reading of a monotonic clock, used to measure elapsed time.
order: 40
---
`Instant` is a reading of a clock that only moves forward. Use it to measure how long something takes. It is not the time of day: that is the wall-clock `SystemTime`, whose API is not designed.

It belongs to the hosted layer `std`. It is not built, and `nex check` rejects it. The feature review rates it P2.

## Testing

Tests of hosted programs measure elapsed time with an injected clock. How a test injects one is open. The clock source also has to be verified.

## Instant.now {status=proposed group="Methods"}
```sig
static fn now() -> Instant
```
Reads the monotonic clock.

Later readings are never earlier than earlier ones. The resolution, the clock source and behaviour while the machine sleeps are not specified.

### Returns
An `Instant`.

### Cost
A clock read. Not measured.

### Example
```nex
fn started() -> Instant {
    return Instant.now()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::time::Instant::now()` | `std::chrono::steady_clock::now()` | All three are monotonic |

## elapsed {status=proposed group="Methods"}
```sig
elapsed() -> Duration
```
Returns the time that has passed since this instant.

The receiver is expected to be read only; the proposal shows `start.elapsed()` and no signature.

### Returns
A [`Duration`](duration.md).

### Cost
One clock read and a subtraction.

### Example
```nex
fn measure() -> Duration {
    let start = Instant.now()
    work()
    return start.elapsed()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `start.elapsed()` | `steady_clock::now() - start` | C++ has no method; you subtract |

## difference of two instants {status=proposed group="Methods"}
```sig
// spelling not chosen
```
The difference between two instants is a `Duration`.

The duration proposal says a `Duration` is what `Instant` differences give. No operator or method is written, and the result when the order is reversed is not specified.

### Returns
A `Duration`.

### Example
The only written way today is `elapsed` from the earlier reading.

```nex
fn since(start: Instant) -> Duration {
    return start.elapsed()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `later.duration_since(earlier)`, `later - earlier` | `later - earlier` | Rust gives zero for a reversed pair. C++ gives a negative duration |
