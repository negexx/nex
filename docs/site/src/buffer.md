---
title: Buffer<T>
module: Collections
status: partly
summary: The growable, contiguous owner that nex check knows today.
order: 10
---
`Buffer<T>` owns growable storage and the elements in it. It is not `Copy`, and it has cleanup. It lends its elements as a `View<T>` or a `ViewMut<T>` without copying them.

`Buffer` is the name the compiler, the reference and the corpus use today. ADR 0034 accepts `Vec<T>` as the name, with no permanent `Buffer` alias. The rename has not happened. See [Vec](vec.html) for the planned type and the members it adds.

`nex check` checks moves, loans and types for `Buffer`. Nothing runs a Nex program yet, so the run-time behaviour on this page is what the reference specifies.

## Guarantees

- Moving a `Buffer<T>` moves the owner. An assignment never copies the elements.
- A `Buffer<T>` carries access to a compatible allocator. The first implementation restricts allocator handles to stable providers.
- Dynamic out-of-bounds indexing traps in every build mode. `get` returns `.none` instead.
- While a view of the buffer is live, an operation that needs `edit` or `take` access is rejected (NX0201).
- A failed `try_reserve` or `try_push` returns `.err(AllocError)` and leaves the buffer unchanged.
- An element cannot be a view (NX0208).
- `len` is a `usize`. Its storage holds at most `2^63 - 1` bytes (ADR 0025). An element of no size is limited by its count alone.

The layout in memory is not part of the reference.

## Construction

`Buffer` has no constructor. `Buffer.new()` is rejected with NX0301. A program receives a buffer as a parameter, from a field or as the result of a call. The examples on this page take it as a parameter.

```nex fails=NX0301
fn f() {
    let b: Buffer<u8> = Buffer.new()
}
```

## View invalidation

Every operation below that says rejected is rejected while a view of the buffer is live. A view is live up to its last use, not to the end of its scope.

| Operation | Access | With a live `View` of the buffer | With a live `ViewMut` of the buffer |
|---|---|---|---|
| `len`, `b[i]`, `get`, forming a `View` | read | Allowed | Rejected (NX0209) |
| `b[i] = x`, forming a `ViewMut` | edit | Rejected (NX0201) | Rejected (NX0201) |
| `clear`, `try_reserve`, `push_reserved`, `try_push` | edit | Rejected (NX0201) | Rejected (NX0201) |
| Moving the buffer | take | Rejected (NX0201) | Rejected (NX0201) |

The rule does not depend on whether the call would move the storage. `push_reserved` is rejected with a live view even though it uses existing capacity.

```nex fails=NX0201
fn f(edit b: Buffer<u8>) {
    let v = b[..]
    b.push_reserved(7)
    print(v.len)
}
```

## Growth

`try_reserve(additional)` asks for room for `additional` more elements. The reference does not specify how much capacity it gets beyond that, the growth factor or when storage moves. `Buffer` has no `capacity` member.

The [Vec design](vec.html) proposes doubling for unknown lengths. That is a proposal about `Vec`, not a promise of `Buffer`.

A reserve or a push past the `2^63 - 1` byte limit gives `.err(AllocError)`, is found before any arithmetic wraps and leaves the buffer as it was.

## Failure behaviour

| Situation | Result |
|---|---|
| `try_reserve` or `try_push` cannot allocate, or a reserve beyond addressable capacity | `.err(AllocError)`. The buffer is unchanged |
| `push_reserved` with no spare capacity | Trap |
| `b[i]` with `i` past the length, or a range with `a > b` or `b > len` | Trap |
| `get(i)` with `i` past the length | `.none` |

A trap promises no cleanup.

## Cleanup

A buffer that is still owned at the end of its scope is cleaned up. Its elements are cleaned up from the last to the first, and the buffer itself after its elements. A moved buffer is not cleaned up at its old place.

## len {status=checks group="Reading"}
```sig
len: usize
```
The number of elements in the buffer.

`len` is a read-only member written without parentheses. It cannot be assigned. Spare capacity is not counted.

### Returns
The element count as a `usize`.

### Cost
The reference states no cost. Reading `len` is a read use, so it is rejected while a `ViewMut` of the buffer is live (NX0209). The result holds no loan.

### Example
```nex check
fn total(packet: Buffer<u8>) -> usize {
    var sum: usize = 0
    for i in 0..packet.len {
        sum += usize(packet[i])
    }
    return sum
}
```

Assigning to it is rejected:

```nex fails=NX0207
fn f(edit b: Buffer<u8>) {
    b.len = 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.len()` | `v.size()` | Nex writes no parentheses. |

## b[i] {status=checks group="Reading"}
```sig
b[i] -> T
```
Reads the element at `i`, and traps when `i` is past the end.

`i` is a `usize`. Any other index type is rejected (NX0406). When `T` is `Copy` the element is copied. A non-`Copy` element cannot be moved out (NX0211). A `let` borrow of a non-`Copy` element is decided by ADR 0021 and is not implemented.

### Parameters
- `i`: zero-based position, a `usize`.

### Returns
The element.

### Traps
Traps when `i >= len`. The length of a buffer is not known when the program is checked, so a constant index such as `b[100]` is accepted and traps when it runs.

### Cost
No allocation. It is a read use of the buffer.

### Example
```nex check
fn first_or_zero(packet: Buffer<u8>) -> u8 {
    if packet.len == 0 {
        return 0
    }
    return packet[0]
}
```

A non-`Copy` element stays in the buffer:

```nex fails=NX0211
fn f(rows: Buffer<Buffer<u8>>) {
    let row = rows[0]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v[i]` | `v[i]` | Rust panics past the end. C++ `operator[]` past the end is undefined unless the library is hardened. Nex traps. |

## b[i] = x {status=checks group="Writing"}
```sig
b[i] = x
```
Replaces the element at `i`.

The buffer must be a mutable place: a `var` binding, an `edit` or `take` parameter, or a field or element of one. A `read` parameter or a `let` binding is rejected (NX0207). The replacement is evaluated before the old value is cleaned up.

### Parameters
- `i`: zero-based position, a `usize`.
- `x`: the new element. A non-`Copy` value moves into the slot.

### Traps
Traps when `i >= len`. It cannot append.

### Cost
No allocation by the assignment itself. It is an edit use, so it is rejected while a view of the buffer is live (NX0201).

### Example
```nex check
fn stamp(edit packet: Buffer<u8>) {
    if packet.len > 0 {
        packet[0] = 1
    }
}
```

```nex fails=NX0207
fn stamp(packet: Buffer<u8>) {
    packet[0] = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v[i] = x` | `v[i] = x` | Nex and Rust reject the write while a borrow of the vector is live. C++ does not check. |

## b[a..b] {status=checks group="Views"}
```sig
b[a..b], b[a..], b[..b], b[..]
```
Lends a part of the buffer as a view, without copying.

The range is half-open. The bounds are `usize`. The described signature gives a `View<T>` whose origin is the buffer. The range forms are labelled Prototype in the reference. `nex check` also accepts `b[1..]` as the argument of an `edit` `ViewMut<T>` parameter when `b` is mutable.

### Parameters
- `a`: first position. `0` when left out.
- `b`: one past the last position. `len` when left out.

### Returns
A view of the elements from `a` up to `b`. It is empty when `a == b`.

### Traps
Traps unless `a <= b <= len`.

### Cost
Constant time. No element is copied. The view borrows the whole buffer, not only the range, until its last use.

### Example
```nex check
fn body_len(packet: Buffer<u8>) -> usize {
    if packet.len < 2 {
        return 0
    }
    let body = packet[2..]
    return body.len
}
```

```nex check
fn zero_first(edit out: ViewMut<u8>) {
    if out.len > 0 {
        out[0] = 0
    }
}

fn run(edit packet: Buffer<u8>) {
    if packet.len >= 2 {
        zero_first(packet[2..])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[a..b]` | `std::span(v).subspan(a, b - a)` | C++ takes a count and does not check it. Nex takes an end and traps. |

## get {status=checks group="Reading"}
```sig
fn get(i: usize) -> Option<T>
```
Copies the element at `i`, or returns `.none` when `i` is past the end.

`get` exists for a `Copy` element type only. On any other element it is rejected (NX0401). It never traps.

### Parameters
- `i`: zero-based position.

### Returns
`.some(element)` when `i < len`, and `.none` otherwise.

### Cost
No allocation. It is a read use of the buffer. The result is a plain value and holds no loan.

### Example
```nex check
fn kind(packet: Buffer<u8>) -> u8 {
    return match packet.get(0) {
        .some(b) => b,
        .none => 0,
    }
}
```

```nex fails=NX0401
fn f(rows: Buffer<Buffer<u8>>) {
    let row = rows.get(0)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.get(i).copied()` | `i < v.size() ? std::optional(v[i]) : std::nullopt` | Rust also returns a reference for any element type. |

## view conversion {status=checks group="Views"}
```sig
Buffer<T> -> View<T>
```
A buffer is accepted where a `View<T>` is expected.

The conversion happens for an argument of a `read` `View<T>` parameter, at a returned value, and at the initializer of a `let` or `var`. An assignment, `_ =`, a `take` parameter, a field, a payload, an array element and a `const` do not convert, and are rejected (NX0401) where a view is expected. The origin of the view is the buffer.

### Returns
A view of the whole buffer.

### Cost
Constant time, no copy. It is a read use. The view borrows the buffer until its last use. A view of a local or `take` buffer cannot be returned (NX0202).

### Example
```nex check
fn total(input: View<u8>) -> usize {
    return input.len
}

fn run(packet: Buffer<u8>) -> usize {
    let whole: View<u8> = packet
    return total(packet) + whole.len
}
```

```nex fails=NX0202
fn keep(take b: Buffer<u8>) -> View<u8> {
    return b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v` coerces to `&[T]` | `std::span<const T>` from the vector | C++ lets the span outlive or be invalidated by the vector. |

## mutable view conversion {status=checks group="Views"}
```sig
Buffer<T> -> ViewMut<T>
```
A mutable buffer is accepted where a `ViewMut<T>` is expected.

The buffer must be a mutable place. Forming one from a `let` binding or a `read` parameter is rejected (NX0207). The view can write elements but cannot change the length.

### Returns
An exclusive view of the whole buffer.

### Cost
Constant time, no copy. It is an edit use. While the `ViewMut` is live, reading the buffer is rejected (NX0209), and editing or moving it is rejected (NX0201).

### Example
```nex check
fn zero(edit out: ViewMut<u8>) {
    for i in 0..out.len {
        out[i] = 0
    }
}

fn run(edit packet: Buffer<u8>) {
    zero(packet)
}
```

```nex fails=NX0207
fn run(packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut v` coerces to `&mut [T]` | `std::span<T>` from the vector | Nex writes no marker at the call site today. |

## try_reserve {status=checks group="Capacity"}
```sig
edit fn try_reserve(additional: usize) throws(AllocError)
```
Makes room for `additional` more elements, or returns `AllocError` and leaves the buffer intact.

`additional` counts elements beyond the current length, not a total capacity. The length does not change. The result is a `Result`, so it must be handled: `?`, `catch`, `match` or `_ =`. Ignoring it is rejected (NX0501).

### Parameters
- `additional`: number of further elements that must fit.

### Errors
`.err(AllocError)` when allocation fails, or when the request is beyond addressable capacity. The buffer is unchanged.

### Cost
It may allocate and may move elements. The reference does not specify the growth amount. It is an edit use, so every view of the buffer must be dead. `packet.try_reserve(bytes.len)?` is accepted when that read is the last use of `bytes`.

### Example
```nex check
fn make_room(edit packet: Buffer<u8>) throws(AllocError) {
    let bytes: View<u8> = packet
    packet.try_reserve(bytes.len)?
}
```

```nex check
fn make_room(edit packet: Buffer<u8>) -> bool {
    packet.try_reserve(16) catch { return false }
    return true
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.try_reserve(n)?` | `v.reserve(v.size() + n)` | C++ takes a total and throws. Rust and Nex take an additional count and return an error. |

## push_reserved {status=checks group="Adding"}
```sig
edit fn push_reserved(take value: T)
```
Appends one element into spare capacity, and traps when there is none.

It never asks for storage. Call `try_reserve` first. `value` is a `take` parameter: a non-`Copy` value moves into the buffer, and a `Copy` value is copied.

### Parameters
- `value`: the element to append.

### Traps
Traps when there is no spare capacity. The trap promises no cleanup. `nex check` does not detect the missing reserve.

### Cost
No allocation. It is an edit use, so every view of the buffer must be dead.

### Example
```nex check
fn copy_into(input: View<u8>, edit out: Buffer<u8>) throws(AllocError) {
    out.try_reserve(input.len)?
    for i in 0..input.len {
        out.push_reserved(input[i])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `assert!(v.len() < v.capacity()); v.push(x)` | `assert(v.size() < v.capacity()); v.push_back(x);` | Rust and C++ `push` reallocate when full. Nex traps. |

## try_push {status=checks group="Adding"}
```sig
edit fn try_push(take value: T) throws(AllocError)
```
Appends one element, growing the storage if needed.

It is `try_reserve(1)` followed by `push_reserved(value)`. It consumes `value` even on failure. On failure the callee cleans the value up once, and the caller does not. In `match b.try_push(value)` the value has already moved in every arm.

### Parameters
- `value`: the element to append. A non-`Copy` value moves.

### Errors
`.err(AllocError)` when the buffer cannot grow. The buffer is unchanged.

### Cost
It may allocate and may move elements. The reference does not specify an amortized bound. It is an edit use. `b.try_push(b[0])?` is accepted for a `Copy` element, because the read finishes before the edit begins.

### Example
```nex check
fn keep_large(input: View<u8>, edit hits: Buffer<u8>) throws(AllocError) {
    for i in 0..input.len {
        if input[i] >= 128 {
            hits.try_push(input[i])?
        }
    }
}
```

A non-`Copy` element is gone after the call:

```nex fails=NX0203
import std.fs.{File}

fn close_later(file: File) { }

fn store(edit files: Buffer<File>, take file: File) throws(AllocError) {
    files.try_push(file)?
    close_later(file)
}
```

To keep the value when the storage cannot grow, reserve first:

```nex check
import std.fs.{File}

fn enqueue(edit files: Buffer<File>, take file: File) -> Result<void, File> {
    files.try_reserve(1) catch { return .err(file) }
    files.push_reserved(file)
    return .ok()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.try_reserve(1)?; v.push(x)` | `v.push_back(x)` | C++ reports failure by exception. Rust `push` aborts when memory runs out. |

## clear {status=checks group="Removing"}
```sig
edit fn clear()
```
Logically empties the buffer.

The reference says `clear` invalidates views even when the storage stays in place, so it is an edit use. The reference does not say in words whether capacity is kept. The [Vec design](vec.html) proposes that it is. Elements are cleaned up from the last to the first under the cleanup rules.

### Cost
No typed failure. The reference states no cost.

### Example
```nex check
fn drain(edit packet: Buffer<u8>) -> usize {
    let bytes: View<u8> = packet
    let size = bytes.len
    packet.clear()
    return size
}
```

```nex fails=NX0201
fn bad(edit packet: Buffer<u8>) {
    let bytes: View<u8> = packet
    packet.clear()
    print(bytes.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.clear()` | `v.clear()` | Rust also rejects a live borrow. C++ leaves old references dangling. |

## try_clone {status=decided group="Copying"}
```sig
fn try_clone(alloc: Allocator) -> Buffer<T> throws(AllocError)
```
Builds an independent copy with a given allocator.

ADR 0021 keeps `try_clone` on `Buffer` when its elements can be cloned. It is not in the compiler, and `Allocator` is not declared there. The parameter and result types shown come from the slice 12 plan and the [Vec design](vec.html), which write them as `try_clone(alloc)` and `try_clone(mem: Allocator)`. A deep copy is never implicit: `let copy = packet` moves.

### Parameters
- `alloc`: the provider of the new storage.

### Returns
A new owner with the same elements.

### Errors
`AllocError`. The [Vec design](vec.html#try_clone) proposes that the partial clone is discarded and the source is preserved.

### Cost
It allocates and copies the elements. The source is only read.

### Example
```nex
fn backup(packet: Buffer<u8>, mem: Allocator) -> Buffer<u8> throws(AllocError) {
    return packet.try_clone(mem)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.clone()` | `auto copy = v;` | Nex names the allocator and returns the failure. |
