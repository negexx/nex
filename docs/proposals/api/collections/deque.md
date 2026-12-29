# Deque

**Status:** proposed, not implemented · **Rating:** not rated. Nothing here binds the project unless an accepted decision record says so.

## What it is

`Deque<T>` is the double-ended queue. It follows [Vec](vec.md), [views](views.md) and [maps](map.md). Stand-ins have been [measured](#benchmarks).

**Recommendation.** One growable ring buffer, `Deque<T>`. Storage is lent one contiguous run at a time, so no function returns two views.

## Nex

```nex
// Requires out.len <= limit
fn enqueue(edit out: Deque<u8>, data: View<u8>, limit: usize) -> bool throws(AllocError) {
    if data.len > limit - out.len { return false }
    out.append(data)?                 // all or nothing
    return true
}

fn flush_some(edit out: Deque<u8>) throws(IoError) {
    let n = send(out.run(0))?         // may send only part
    out.remove_front(n)
}
```

## Rust

```rust
fn enqueue(out: &mut VecDeque<u8>, data: &[u8], limit: usize) -> bool {
    if data.len() > limit - out.len() { return false; }
    out.extend(data);                  // aborts when memory runs out
    true
}

fn flush_some(out: &mut VecDeque<u8>) -> std::io::Result<()> {
    let n = send(out.as_slices().0)?;  // may send only part
    out.drain(..n);
    Ok(())
}
```

## C++23

```cpp
bool enqueue(std::deque<std::uint8_t>& out, std::span<const std::uint8_t> data, std::size_t limit) {
    if (data.size() > limit - out.size()) return false;
    out.insert(out.end(), data.begin(), data.end());
    return true;
}
// std::deque exposes no contiguous run, so sending needs a copy or one call per byte.
```

## Design

### API

```text
Deque<T>                                     not Copy, has cleanup
    static fn new() -> Deque<T>                never allocates. Hosted only
    static fn new_in(mem: Allocator) -> Deque<T>  never allocates
    fn allocator() -> Allocator                   the one it uses

    len: usize                                 read-only
    capacity: usize                            read-only
    d[i],  d[i] = x                            0 is the front. Traps when i >= len
    fn get(i: usize) -> Option<T>              T is Copy
    fn run(start: usize) -> View<T> from self  the contiguous elements from start

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn push_back(take value: T) throws(AllocError)
    edit fn push_front(take value: T) throws(AllocError)
    edit fn push_back_reserved(take value: T)
    edit fn push_front_reserved(take value: T)
    edit fn append(src: View<T>) throws(AllocError)      T is Copy. At the back

    edit fn pop_back() -> Option<T>
    edit fn pop_front() -> Option<T>
    edit fn remove_front(count: usize)
    edit fn clear()
    edit fn make_contiguous() -> ViewMut<T> from self
```

| Operation | Behavior |
|---|---|
| `run(s)` | Not empty when `s < len`. Empty at `len`. Traps past it |
| `push_*` | Amortized constant time. On failure the value is consumed and the deque unchanged |
| `push_*_reserved` | Never allocates. Traps when `len == capacity` |
| `append` | At most one request and two copies. Appends all or nothing |
| `remove_front(n)` | Traps when `n > len`, before destroying anything |
| `make_contiguous` | Moves elements when wrapped. Never allocates |

There is no plain `push` or `pop`: on a queue the end would be a guess.

| Not included | Write |
|---|---|
| `front`, `back`, `is_empty` | `get(0)`, `d[d.len - 1]`, `len` |
| `d[a..b]`, conversion to `View` | `run` or `make_contiguous` |
| `sort`, `swap`, `find` | On the view from `make_contiguous` |
| `insert`, `remove` in the middle | `Buffer`, until a use appears |
| A fixed-capacity type | Test `d.len == limit` |

### Why a ring

A ring is one allocation with constant-time indexing and at most two runs. C++ `std::deque` uses many blocks so that elements stay put while the ends grow. Nex rejects every edit under a live view, so a program could not use that. The price of a ring is that one push may relocate everything; `reserve` avoids it.

### Runs, borrowing and positions

```text
let a = d.run(0)
let b = d.run(a.len)        // empty when not wrapped. a and b together are all of d

d.push_back(1)?             // rejected while a or b is used below
let n = send(d.run(0))?     // accepted: n is an integer
d.remove_front(n)           // accepted: the loan ended with the call
d.append(d.run(0))?         // rejected: source and destination are one deque

for x in d { ... }          // front to back, read
for x in edit d { ... }     // each element writable
```

A run's length depends on layout: rely only on it being non-empty. `push_front` adds one to every position, `pop_front` and `remove_front(n)` subtract, and the other operations keep them.

### Layout and growth

- Pointer, head, length, capacity and the allocator's provider: 40 bytes on 64-bit with the plain handle that [ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md) prototypes.
- Slot of `i` is `head + i`, less `capacity` when past the end. Any capacity works.
- Growth is `max(len + additional, 2 * capacity)`. A deque that is not wrapped grows its block. A wrapped one takes a new block and copies its two pieces in order.
- Emptying resets `head`, so the next run is as long as possible.

### Compared with other languages

From memory, not checked against current documentation.

| | Nex proposal | Rust `VecDeque` | C++23 `std::deque` |
|---|---|---|---|
| Layout | Ring | Ring | Blocks |
| Growth failure | Must be handled | Aborts, unless `try_reserve` first | Exception |
| Reserve | Yes | Yes | No |
| Contiguous access | `run`, `make_contiguous` | `as_slices`, `make_contiguous` | None |
| Middle insert and remove | No | Yes | Yes |

### Gaps and prerequisites

- "Until the queue is empty" is `for out.len > 0 { }` ([decision 3](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)), which the checker does not accept yet.
- No two writable runs at once.
- Needs loans, default type parameters and `for x in c`. Popping owning elements relies on the rule that matching a temporary gives the values themselves (decision 12).

### Benchmarks

Source is in [bench/deque](../../../../bench/deque). The raw rows are not committed; the programs write them again. **No Nex compiler takes part:** the ring is a C++ stand-in. Medians of three launches, nanoseconds per element, lower is better. AMD Ryzen 5 5600, Windows, clang 23.1.7 with the MSVC STL, rustc 1.100.1, one pinned logical CPU on a machine in normal use.

| Case, 4-byte elements | Entries | Ring | Ring with mask | Rust `VecDeque` | MSVC `std::deque` |
|---|---:|---:|---:|---:|---:|
| Push back and pop front | 4,096 | 1.88 | 1.72 | 2.06 | 2.4 |
| Index, in order | 4,096 | 0.45 | 0.20 | 0.45 | - |
| Index, random | 1,048,576 | 1.45 | 0.95 | 1.08 | - |
| Iterate by two runs | 4,096 | 0.038 | - | 0.038 | - |

- **Any capacity stays.** A mask is clearly faster only for indexing 4-byte elements, and barely for 64-byte ones. That does not pay for rounding capacity to a power of two.
- **Iterate by runs:** 5 to 11 times faster than indexing for small elements in cache.
- **`append` stays:** 7 to 30 times faster than pushing 4-byte elements one by one, about 1.6 times for 64 bytes.
- **The capacity check** had no measurable cost for 4-byte elements.
- **Wrapped growth:** two copies into a new block were equal to or faster than growing and moving a piece. The allocator never grew a block in place in these runs.
- **Against `std::deque`:** the ring is much faster for 64-byte elements. libstdc++ is about 35% faster for 4-byte push and pop, and its slowest push at a million entries is 48 microseconds against 316. `reserve` is the ring's answer.
- **Draining from the front:** a ring beats `remove(0)` on a vector from 2 elements.
- **Not measured:** growth in place when not wrapped, elements with cleanup, and a second machine.
