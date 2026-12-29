---
title: Deque<T>
module: Collections
status: proposed
summary: A double-ended queue held in one growable ring buffer.
order: 70
---
`Deque<T>` is the double-ended queue. It owns its elements, is not `Copy` and has cleanup. Elements are added and removed at both ends, and `d[i]` counts from the front.

It is one ring buffer. Storage is lent one contiguous run at a time with `run`, so no method returns two views. `make_contiguous` rotates the elements into a single run.

Use it for queues and for buffering bytes that are sent in pieces. For a stack or a plain growable array use `Vec<T>`. There is no fixed-capacity type: test `d.len == limit` before a push. No Nex compiler implements `Deque`.

## Guarantees

- One allocation holds the elements, and they are in at most two runs.
- Indexing is constant time.
- A push that grows the ring may move every element. `reserve` avoids that for a known number of pushes.
- A failed push or `append` leaves the deque unchanged.

## Layout and growth

- The value holds a pointer, head, length, capacity and the allocator provider, 40 bytes on 64-bit in the stand-in that [ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) refers to. The layout is private and not part of any interface.
- The slot of `i` is `head + i`, less `capacity` when past the end. Any capacity works, with no rounding to a power of two.
- Growth is the larger of `len + additional` and twice the capacity. A ring that is not wrapped grows its block. A wrapped one takes a new block and copies its two pieces in order.
- Emptying resets the head, so the next run is as long as possible.

## Complexity and allocation

| Operation | Time | Allocates |
|---|---|---|
| `d[i]`, `get` | Constant | Never |
| `push_back`, `push_front` | Amortized constant | When full |
| `push_back_reserved`, `push_front_reserved` | Not stated beyond constant work | Never |
| `append` | At most two copies | At most one request |
| `make_contiguous` | Moves elements when wrapped | Never |
| Other operations | Not stated | Not stated |

## Positions and borrowing

`push_front` adds one to every position. `pop_front` and `remove_front(n)` subtract. The other operations keep positions. The length of a run depends on the layout, so rely only on it being non-empty.

```nex
let a = d.run(0)
let b = d.run(a.len)        // empty when not wrapped; a and b together are all of d

d.push_back(1)?             // rejected while a or b is used below
let n = send(d.run(0))?     // accepted: n is an integer
d.remove_front(n)           // accepted: the loan ended with the call
d.append(d.run(0))?         // rejected: source and destination are one deque
```

## Not included

| Not there | Write |
|---|---|
| `push`, `pop` | On a queue the end would be a guess. Name the end |
| `front`, `back`, `is_empty` | `get(0)`, `d[d.len - 1]`, `len` |
| `d[a..b]`, conversion to `View` | `run` or `make_contiguous` |
| `sort`, `swap`, `find` | On the view from `make_contiguous` |
| `insert` and `remove` in the middle | `Vec`, until a use appears |

## new {status=proposed group="Construction"}
```sig
static fn new() -> Deque<T>
```
Creates an empty deque that uses the default heap.

It never allocates. It is for hosted programs.

### Returns
An empty deque. The initial capacity is not stated, only that no allocation is made.

### Cost
No allocation and no loan.

### Example
```nex
fn pipeline() throws(AllocError) {
    var jobs: Deque<u32> = Deque.new()
    jobs.push_back(1)?
    jobs.push_back(2)?
    print(jobs.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `VecDeque::new()` | `std::deque<T> d;` | The C++ type is built from blocks, not a ring. |

## new_in {status=proposed group="Construction"}
```sig
static fn new_in(mem: Allocator) -> Deque<T>
```
Creates an empty deque that takes its memory from `mem`.

It never allocates. The provider is stored in the value.

### Parameters
- `mem`: the provider for later requests.

### Returns
An empty deque.

### Cost
No allocation and no loan.

### Example
```nex
fn outbox(mem: Allocator) -> Deque<u8> {
    return Deque.new_in(mem)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `VecDeque::new_in(alloc)` (unstable) | `std::pmr::deque<T> d{resource};` | The provider is not part of the Nex type. |

## allocator {status=decided group="Construction"}
```sig
fn allocator() -> Allocator
```
Returns the provider that the deque uses.

[ADR 0034](../../decisions/0034-vec-and-stored-allocator.md) decides this method for every growable container. The deque is not built.

### Returns
A copy of the stored `Allocator`.

### Cost
No allocation and no loan.

### Example
```nex
fn sibling(d: Deque<u8>) -> Deque<u8> {
    return Deque.new_in(d.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `VecDeque::allocator()` (unstable) | `d.get_allocator()` | Nex returns a `Copy` handle. |

## len {status=proposed group="Capacity"}
```sig
len: usize
```
The number of elements in the deque.

It is read-only.

### Returns
The element count.

### Cost
No allocation and no loan.

### Example
```nex
fn over_limit(d: Deque<u8>, limit: usize) -> bool {
    return d.len >= limit
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.len()` | `d.size()` | `len` is read without a call. |

## capacity {status=proposed group="Capacity"}
```sig
capacity: usize
```
The number of elements the current block can hold.

It is read-only. The `_reserved` pushes need `len < capacity`.

### Returns
The capacity.

### Cost
No allocation and no loan.

### Example
```nex
fn spare(d: Deque<u32>) -> usize {
    return d.capacity - d.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.capacity()` | no equivalent | `std::deque` has no capacity. |

## reserve {status=proposed group="Capacity"}
```sig
edit fn reserve(additional: usize) throws(AllocError)
```
Makes room for `additional` more elements.

Growth uses the larger of `len + additional` and twice the capacity, so capacity may exceed the request.

### Parameters
- `additional`: elements beyond the current `len`.

### Errors
`AllocError`. The deque is unchanged.

### Cost
It may move every element once.

### Example
```nex
fn fill(edit d: Deque<u32>, n: u32) throws(AllocError) {
    d.reserve(usize(n))?
    for i in 0..n {
        d.push_back_reserved(i)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.try_reserve(n)?` | no equivalent | `std::deque` cannot reserve. |

## d[i] {status=proposed group="Access"}
```sig
d[i]
```
Reads the element at position `i`, where 0 is the front.

A `Copy` element is copied. A non-`Copy` element is borrowed, and `let edit` borrows it for changes ([ruling 21](../../decisions/0021-feature-audit-rulings.md)).

### Parameters
- `i`: a position below `len`.

### Returns
The element.

### Traps
When `i >= len`.

### Cost
Constant time. A borrowed element is a loan on the deque.

### Example
```nex
fn back(d: Deque<u32>) -> u32 {
    return d[d.len - 1]     // traps when empty
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d[i]` | `d.at(i)` | `operator[]` in C++ does not check the index. |

## d[i] = x {status=proposed group="Access"}
```sig
d[i] = x
```
Replaces the element at position `i`.

The deque must be writable. The new value is stored in place of the old one. The proposal for the deque does not describe the cleanup of the old element; the vector proposal evaluates the replacement first and then cleans up the old value.

### Parameters
- `i`: a position below `len`.
- `x`: the new element.

### Traps
When `i >= len`.

### Cost
Constant time, with no allocation.

### Example
```nex
fn mark_front(edit d: Deque<u32>) {
    if d.len > 0 {
        d[0] = 0
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d[i] = x` | `d[i] = x` | Nex and Rust check the index. |

## get {status=proposed group="Access"}
```sig
fn get(i: usize) -> Option<T>
```
Copies the element at `i`, or returns `.none` when `i` is past the end.

It needs `T` to be `Copy`. It never traps.

### Parameters
- `i`: a position from the front.

### Returns
`.some(element)` or `.none`.

### Cost
Constant time. The result is a copy.

### Example
```nex
fn front(d: Deque<u32>) -> u32 {
    return match d.get(0) {
        .some(x) => x,
        .none => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.get(i).copied()` | `i < d.size() ? std::optional(d[i]) : std::nullopt` | C++ has no checked optional form. |

## run {status=proposed group="Views"}
```sig
fn run(start: usize) -> View<T> from self
```
Lends the contiguous elements that begin at position `start`.

The run stops where the ring wraps. It is not empty when `start < len`, and empty when `start == len`. A second call at `a.len` gives the rest.

### Parameters
- `start`: the first position, at most `len`.

### Returns
A view from `start`. Its length depends on the layout.

### Traps
When `start > len`.

### Cost
No allocation and no copying. The view is a loan on the deque, so no edit is accepted while it is used.

### Example
```nex
fn flush_some(edit out: Deque<u8>) throws(IoError) {
    let n = send(out.run(0))?     // may send only part
    out.remove_front(n)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.as_slices()` | no equivalent | Rust returns both halves at once. `std::deque` exposes no contiguous run. |

## make_contiguous {status=proposed group="Views"}
```sig
edit fn make_contiguous() -> ViewMut<T> from self
```
Moves the elements into one run and lends all of them for writing.

It moves elements only when the ring is wrapped. Use the view to sort, swap or search.

### Returns
A mutable view of all `len` elements in front-to-back order.

### Cost
Never allocates. It moves elements when wrapped. The deque is lent exclusively while the view is used.

### Example
```nex
fn clear_all_bytes(edit d: Deque<u8>) {
    let all = d.make_contiguous()
    for i in 0..all.len {
        all[i] = 0
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.make_contiguous()` | no equivalent | Both return a mutable slice of the whole queue. |

## push_back {status=proposed group="Adding"}
```sig
edit fn push_back(take value: T) throws(AllocError)
```
Adds an element at the back.

Existing positions do not change.

### Parameters
- `value`: consumed by the call.

### Errors
`AllocError`. The value is consumed and the deque unchanged.

### Cost
Amortized constant time. Growth may move every element.

### Example
```nex
fn enqueue(edit queue: Deque<u32>, job: u32) throws(AllocError) {
    queue.push_back(job)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.push_back(x)` | `d.push_back(x)` | Rust aborts when memory runs out and C++ throws. |

## push_front {status=proposed group="Adding"}
```sig
edit fn push_front(take value: T) throws(AllocError)
```
Adds an element at the front.

Every existing position goes up by one.

### Parameters
- `value`: consumed.

### Errors
`AllocError`. The value is consumed and the deque unchanged.

### Cost
Amortized constant time.

### Example
```nex
fn retry(edit queue: Deque<u32>, job: u32) throws(AllocError) {
    queue.push_front(job)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.push_front(x)` | `d.push_front(x)` | The same, with a failure value in Nex. |

## push_back_reserved {status=proposed group="Adding"}
```sig
edit fn push_back_reserved(take value: T)
```
Adds an element at the back without ever allocating.

The caller must have room, usually from `reserve`.

### Parameters
- `value`: consumed.

### Traps
When `len == capacity`.

### Cost
No allocation. It cannot fail.

### Example
```nex
fn burst(edit d: Deque<u8>) throws(AllocError) {
    d.reserve(2)?
    d.push_back_reserved(13)
    d.push_back_reserved(10)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `push_back` after `reserve` | no equivalent | Rust has no separate call. |

## push_front_reserved {status=proposed group="Adding"}
```sig
edit fn push_front_reserved(take value: T)
```
Adds an element at the front without ever allocating.

Every position goes up by one.

### Parameters
- `value`: consumed.

### Traps
When `len == capacity`.

### Cost
No allocation.

### Example
```nex
fn requeue(edit d: Deque<u32>, job: u32) {
    if d.len < d.capacity {
        d.push_front_reserved(job)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `push_front` after `reserve` | no equivalent | The Nex call names the precondition. |

## append {status=proposed group="Adding"}
```sig
edit fn append(src: View<T>) throws(AllocError)
```
Copies all elements of `src` to the back, all or nothing, when `T` is `Copy`.

The source cannot be a view of the same deque.

### Parameters
- `src`: the elements to copy.

### Errors
`AllocError`. Nothing is appended.

### Cost
At most one request and two copies. In the stand-in this was 7 to 30 times faster than pushing 4-byte elements one by one.

### Example
```nex
fn enqueue(edit out: Deque<u8>, data: View<u8>, limit: usize) -> bool throws(AllocError) {
    if data.len > limit - out.len { return false }   // requires out.len <= limit
    out.append(data)?
    return true
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.extend(src)` | `d.append_range(src)` | Nex guarantees no partial append. |

## pop_back {status=proposed group="Removing"}
```sig
edit fn pop_back() -> Option<T>
```
Removes the last element and returns it.

### Returns
`.some(element)`, owned by the caller, or `.none` when empty.

### Cost
The time bound is not stated. It does not fail. Other positions are kept.

### Example
```nex
fn steal(edit queue: Deque<u32>) {
    match queue.pop_back() {
        .some(job) => print(job),
        .none => {},
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.pop_back()` | `d.back()` then `d.pop_back()` | Both calls are one in Nex and Rust. |

## pop_front {status=proposed group="Removing"}
```sig
edit fn pop_front() -> Option<T>
```
Removes the front element and returns it.

Every other position goes down by one. Popping owning elements relies on the rule that a `match` of a temporary gives the values themselves ([ruling 12](../../decisions/0021-feature-audit-rulings.md)).

### Returns
`.some(element)` or `.none` when empty.

### Cost
The time bound is not stated. No elements move in a ring.

### Example
```nex
fn run_all(edit queue: Deque<u32>) {
    for queue.len > 0 {
        match queue.pop_front() {
            .some(job) => print(job),
            .none => {},
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.pop_front()` | `d.front()` then `d.pop_front()` | Nex returns the element with the removal. |

## remove_front {status=proposed group="Removing"}
```sig
edit fn remove_front(count: usize)
```
Removes and destroys the first `count` elements.

Use it after sending part of a run.

### Parameters
- `count`: how many elements to drop from the front.

### Traps
When `count > len`, before anything is destroyed.

### Cost
The time bound is not stated. Remaining positions go down by `count`.

### Example
```nex
fn consume(edit input: Deque<u8>, used: usize) {
    input.remove_front(used)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.drain(..n);` | `d.erase(d.begin(), d.begin() + n)` | Nex has a named call with a checked count. |

## clear {status=proposed group="Removing"}
```sig
edit fn clear()
```
Removes and destroys every element.

Emptying resets the head. Whether the block is kept and in which order elements are destroyed is not specified.

### Cost
It cannot fail.

### Example
```nex
fn abort(edit out: Deque<u8>) {
    out.clear()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `d.clear()` | `d.clear()` | The same effect. |

## for x in d {status=proposed group="Iteration"}
```sig
for x in d { ... }
```
Visits the elements from front to back, reading them.

The loop borrows the deque. In the stand-in, iterating by the two runs was 5 to 11 times faster than indexing for small elements in cache.

### Cost
No allocation.

### Example
```nex
fn sum(d: Deque<u32>) -> u32 {
    var total: u32 = 0
    for x in d {
        total += x
    }
    return total
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for x in &d` | `for (const auto& x : d)` | The same order. |

## for x in edit d {status=proposed group="Iteration"}
```sig
for x in edit d { ... }
```
Visits the elements from front to back with each one writable.

The loop borrows the deque exclusively, so no push or pop is accepted inside it.

### Cost
No allocation.

### Example
```nex
fn double(edit d: Deque<u32>) {
    for x in edit d {
        x *= 2
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `for x in &mut d` | `for (auto& x : d)` | Nex writes through the name without a dereference. |
