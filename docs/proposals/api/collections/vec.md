# Vec

**Status:** accepted name, not built · **Rating:** P1 · **Decided:** the name `Vec<T>` and a stored allocator ([ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md)). The reference, compiler, corpus and interpreter still say `Buffer<T>`. Nothing here binds the project unless an accepted decision record says so.

## What it is

`Vec<T>` is the growable, contiguous owner in [slice 12](../../../specs/2026-12-12-nex-master-plan.md#12-core-and-alloc-libraries-resources-and-buffers-stage-3). It owns its elements and storage and lends them as [views](views.md). The allocator is stored in the value, not in the type (see [allocators](../allocation/allocator.md)).

**Start with `Vec.new()` and `try_push`.** The default constructor creates an empty owner without allocating. Growth can fail, so the caller handles the error or propagates it with `?`. The owner cleans up automatically.

In the compiler today, as `Buffer<T>`: `len`, `get`, `clear`, `try_reserve`, `push_reserved` and `try_push`. Everything else here is not built. Moves and loan conflicts are checked, also through the results of calls and calls that may store a view.

## Nex

```nex
fn collect(input: View<u8>, limit: u8) -> Vec<u8> throws(AllocError) {
    var hits: Vec<u8> = Vec.new()
    for i in 0..input.len {
        if input[i] >= limit {
            hits.try_push(input[i])?
        }
    }
    return hits
}
```

## Rust

```rust
use std::collections::TryReserveError;

fn collect(input: &[u8], limit: u8) -> Result<Vec<u8>, TryReserveError> {
    let mut hits = Vec::new();
    for &b in input {
        if b >= limit {
            hits.try_reserve(1)?;
            hits.push(b);
        }
    }
    Ok(hits)
}
```

## C++23

```cpp
#include <cstdint>
#include <span>
#include <vector>

std::vector<std::uint8_t> collect(std::span<const std::uint8_t> input, std::uint8_t limit) {
    std::vector<std::uint8_t> hits;
    for (auto b : input) {
        if (b >= limit) hits.push_back(b);  // throws std::bad_alloc
    }
    return hits;
}
```

## Design

### Everyday use

When the operation is simply “keep these bytes”, write `let saved = Vec.try_from(packet)?` for a `View<u8>`. The input fixes the element type. When archiving successive frames, reuse the allocation with `history.try_extend(frame)?`. That replaces the reserve, error handling and byte loop in [Motorwatch](https://github.com/negexx/nex/blob/765a180/examples/motorwatch/src/adapters.nex) with a single operation whose error can be mapped to `CaptureError`.

| What the function needs | Parameter | Cost |
|---|---|---|
| Read a packet | `packet: View<u8>` | Borrow an array or vector without copying |
| Rewrite existing bytes | `edit packet: ViewMut<u8>` | Exclusive borrow, fixed length |
| Append or remove bytes | `edit packet: Vec<u8>` | Exclusive access to the owner, growth allowed |
| Keep the allocation | `take packet: Vec<u8>` | Transfer the owner and provider without moving the elements |

#### A known memory budget

```nex
fn archive(packet: View<u8>, mem: Allocator) -> Vec<u8> throws(AllocError) {
    var out: Vec<u8> = Vec.new_in(mem)
    out.try_reserve_exact(packet.len)?
    out.extend_reserved(packet)
    return out
}
```

This separates the only fallible step from the write. A real-time loop can receive an already reserved vector and do only the second step. If storage must come entirely from the caller, use an array and `edit ViewMut<T>`. A vector with spare capacity still owns an allocation for nonzero-sized elements.

### Public API

These are described signatures. The conditions on `T` describe method availability. They require no new source syntax.

```text
Allocator                                        Copy, opaque
    static fn heap() -> Allocator                the only constructor in Nex

Vec<T>                                           unique owner, has cleanup
    static fn new() -> Vec<T>                    hosted default
    static fn new_in(mem: Allocator) -> Vec<T>
    static fn try_from(src: View<T>) -> Vec<T> throws(AllocError)   hosted, T is Copy

    len: usize                                   read-only, elements
    capacity: usize                              read-only, elements
    fn allocator() -> Allocator                  the provider this vector uses
    fn get(i: usize) -> Option<T>                T is Copy
    edit fn try_push(take value: T) throws(AllocError)
    edit fn try_extend(values: View<T>) throws(AllocError)     T is Copy
    edit fn pop() -> Option<T>
    edit fn truncate(len: usize)
    edit fn clear()

    edit fn try_reserve(additional: usize) throws(AllocError)
    edit fn try_reserve_exact(additional: usize) throws(AllocError)
    edit fn push_reserved(take value: T)
    edit fn extend_reserved(values: View<T>)                   T is Copy
    fn try_clone(mem: Allocator) -> Vec<T> throws(AllocError)  T is cloneable
```

- `Vec.new()` means `Vec.new_in(Allocator.heap())`. Both start with zero length and capacity. Supply the element type through the expected type, as in `collect`. A bare `var v = Vec.new()` gives the checker no element type. Keep construction on the type so completion shows all three choices together.
- `Vec.try_from(src)` is shorthand for creating a fresh vector and calling `try_extend(src)`. One allocation at most. With another provider, use `Vec.new_in(mem)` followed by `try_extend`. A `core`-only decoder needs none of these names. A freestanding mode waits ([ruling 26](../../../decisions/0021-feature-audit-rulings.md)), so this design makes no freestanding claim.
- A bare `Vec.new()` with nothing to fix `T` is [NX0405](../../../language/reference.md#generic-types). The element type can come from the expected type, from the argument of `try_from`, or through `?`.
- `v.allocator()` lets a function that holds only the vector build a sibling on the same provider, or release a large block with `v = Vec.new_in(v.allocator())`. `Allocator` is `Copy` and holds no view, so the call leaves no loan on `v`. Without it, every such function would need a second `Allocator` parameter.
- Keep the existing indexing, ranges and [view conversions](views.md#borrowing-rules). Only `0..len` is initialized. Out-of-bounds indexing traps. `get` returns `.none`. Spare slots cannot be indexed, borrowed or made live by assigning to `len`.

**Naming rule for this type.** A `try_` operation may request memory and returns a typed error on failure. A `_reserved` write requires room and traps on misuse. Use `push` for one element and `extend` for a borrowed range. Keep one spelling for each job. The shorter `push(x)?` also communicates failure, but the explicit pair `try_push` and `push_reserved` preserves the [existing contract](../../../../Nex.md#memory-allocation-and-libraries) and makes allocation visible even inside a `match`.

### Allocation and ownership

| Call | Work on success | Failure |
|---|---|---|
| `try_reserve(n)` | Ensure at least `n` **additional** slots. Length stays fixed. At most one provider request and up to `len` elements relocated | `AllocError` leaves the vector intact |
| `try_reserve_exact(n)` | Same additional count. On growth request exactly `len + n` slots. Never shrink. The allocator may round the physical block | Same failure guarantee |
| `push_reserved(x)` | Store one value and advance length in constant time. No provider call | Traps if full, including a fresh vector |
| `extend_reserved(src)` | Check the entire range once, then copy it. No provider call | Traps before writing if `src.len > capacity - len` |
| `try_push(x)` | Grow for one push if full (see [growth](#growth-algorithm)), then store. Amortized constant time | `AllocError` leaves the vector intact. The call consumes and cleans up an incoming owner once |
| `try_extend(src)` | Reserve `src.len` once, then copy in order. Never clone or consume the source | `AllocError` leaves both sequences intact. No partial append |
| `pop()` | Transfer the last owner into `.some` in constant time. Keep capacity. The vector no longer cleans up that slot | `.none` if empty |
| `truncate(n)` | If `n < len`, destroy the suffix last to first. Keep capacity. Useful for rolling back partial output | No change for `n >= len` |
| `clear()` | Destroy live elements last to first. Retain the block and provider for reuse | No typed failure |
| `try_clone(mem)` | Read the source and build an independent owner using `mem` | `AllocError` discards the partial clone and preserves the source |

**Intact** means the same provider, address, capacity, length, element values and ownership. Each call has its own guarantee. Earlier successful pushes remain after a later failure. A trap terminates execution without an unwinding guarantee. Element cleanup can itself have effects.

For example, at length 6 and capacity 8, `try_reserve(3)` needs at least 9 slots. Doubling could produce 16. `try_reserve_exact(3)` requests 9. Both leave the length at 6. Repeating exact reservation before each push can turn a linear build into quadratic copying.

To release a large allocation immediately, assign a new empty vector, e.g. `scratch = Vec.new_in(mem)`. To retain its capacity for the next request, call `scratch.clear()`.

#### Keeping an owner for retry

```nex
import std.fs.{File}

fn enqueue(edit files: Vec<File>, take file: File) -> Result<void, File> {
    files.try_reserve(1) catch { return .err(file) }
    files.push_reserved(file)
    return .ok()
}
```

The `catch` block can return the file because the reserve call never took it. A direct `files.try_push(file)` would consume it on both paths. Propagating the reserve error with `?` in a throwing function would clean up the local file on exit.

The return type is a `Result` so that the file cannot be lost by accident: a bare `enqueue(edit files, f)` is [NX0501](../../../language/reference.md#discarded-results), and `_ =` discards it on purpose. An `Option<File>` would be silently cleaned up.

**The caller cannot take the file back yet.** Binding a non-`Copy` payload, as in `.err(back) => retry(back)`, is NX0210 today. [Ruling 12](../../../decisions/0021-feature-audit-rulings.md) allows it and is a prerequisite of this example. `nex check` showed both diagnostics on 28 December 2026, with `Buffer<u8>` standing in for the file.

#### Cloning

For [ruling 37](../../../decisions/0021-feature-audit-rulings.md), start with a closed rule. A legal `Copy` element is cloneable. `String` is cloneable. A `Vec<U>` is cloneable when `U` is cloneable. `Map` joins the list when it exists. Reject `Vec<File>.try_clone` even on an empty vector. A user method of the same name grants no implicit copying rights. The signature of `String.try_clone` is not designed yet and is needed here.

The `Copy` condition is narrow today. [Arrays are never `Copy`](../../../language/reference.md#copy-types), and no struct is until `@derive(Copy)` exists. So `Vec<[u8; 4]>` and a vector of any record struct have no `get`, `try_from`, `try_extend`, `extend_reserved` or `try_clone`. They can still push, pop and lend elements.

Clone the initialized prefix only. An empty clone retains the destination handle and allocates nothing, even when the source has spare capacity. Reserve once for the destination prefix. Copy plain elements in bulk. For strings and nested vectors, clone in index order with the same destination handle at every level. Count each child as live only after success. On failure, clean up the failed child's partial state, then completed siblings in reverse order, then the outer block. Spare capacity need not match the source.

### Borrowing and cleanup

An `edit` call needs exclusive access even if it ends up doing nothing, fits in spare capacity or fails. A shared view may coexist with `try_clone`. An exclusive view prevents reading the owner. [Loans through calls](../../../language/reference.md#loans-through-calls) follow origins through returned views, including `payload(packet)?`.

```text
b.try_push(b[0])?          // OK for Copy when nonempty. The read finishes first.
b.try_extend(b[..])?      // Rejected. The source still borrows b during the edit.
let head = b[..1]
b.push_reserved(7)        // Rejected even with spare capacity.
return head[0]
```

Elements cannot contain views, including through `Option` or aggregate fields. Indexing cannot move an owner out. Relocation transfers the initialized bytes without running element cleanup or creating a second live owner. Overwriting a slot evaluates the replacement before cleaning up its old value. Destruction follows [reverse cleanup order](../../../language/reference.md#cleanup-order), then releases the block once. After `clear`, destruction releases only the retained block.

A `take` argument is consumed even on failure. To move elements out in place:

```text
let f = files[0]            // borrows: files cannot change while f is in use
let old = replace(edit files[0], fresh)   // accepted
let n = b[..4].len
b.try_push(1)?              // accepted: an integer borrows nothing
```

### Reading into a vector

Spare capacity is never visible through length, index or view. The names `append_fill` and `remove_range` below are deferred operations.

```text
// 1. Through a chunk: one extra copy, and a failed read leaves b clean
let n = file.read(edit chunk)?
b.try_extend(chunk[..n])?

// 2. Directly: no extra copy, but zeroes first
let old = b.len
b.append_fill(0, 4096)?
let n = file.read(edit b[old..]) catch ...     // remove the zeros before passing the error on
b.remove_range(old + n, b.len)
```

A later addition to the file API, `read_reserved(edit dst: Vec<u8>)`, would read into spare capacity and count only the bytes written. It waits until zeroing shows up in a real program. Nothing exposes a `set_len` or uninitialized memory.

### Growth and layout

A pointer, a length, a capacity and the allocator's provider: 32 bytes on 64-bit with the plain handle ([why](../allocation/allocator.md#why-store-the-allocator)). The layout is private. Relocation copies bytes: Nex has no user-defined move and elements hold no views, so any future pinned or self-referential type must be barred from vectors. Zero-sized elements never allocate.

#### Growth algorithm

Maintain `len <= capacity <= limit`. Use the target's padded element stride and alignment. The following order keeps oversized requests on the typed error path even when normal Nex arithmetic would trap.

1. If `additional <= capacity - len`, succeed immediately, including for zero. No provider call.
2. For nonzero stride, set `limit = min(isize_max, max_bytes) / stride`, where `max_bytes` is the descriptor's constant. Reading it is not a provider call. For zero stride, use `usize_max` and track logical slots without storage.
3. If `additional > limit - len`, return `AllocError`. Only then compute `needed = len + additional`.
4. Pick `target` by the caller's policy:
   - **Exact** (`try_reserve_exact`, a clone, or a bulk copy into zero capacity): `needed`.
   - **Amortized** (`try_reserve`, other bulk copies): the larger of `needed` and twice the old capacity, substituting `limit` for the doubled term when `capacity > limit / 2`.
   - **Scalar push** (`try_push`): as amortized, and for the first block of a nonzero-sized element at least eight slots for strides up to eight bytes, four up to 256 bytes and one beyond that, clamped to `limit`. So `try_reserve(1)` on an empty vector asks for one slot and `try_push` for eight. Benchmark these cutoffs with large elements before fixing them.
5. For zero stride, commit capacity directly. Otherwise request aligned storage for `target * stride`. A successful grow preserves the live bytes and retires the old block. A failed grow leaves it owned and unchanged. Publish the new pointer and capacity only on success. Release uses the original provider, the alignment and `capacity * stride`, which is the last **requested** size. A provider may round a block up, but it must accept the requested size at release and when growing.

Zero-sized owners still have a logical lifetime per element. A full vector at the count limit rejects one more push. A caller's own arithmetic, such as `try_reserve(n + 1)`, can trap before the method runs.

#### Space versus growth

The following is arithmetic for 1,025 individual `u32` pushes. Start at eight slots, round each growth down to whole slots, assume every grow must move, and count only payload storage. Peak includes the old and new blocks while copying. Actual allocators may grow in place or round requests up.

| Policy | Requests | Final slots | Unused bytes | Peak bytes | Bytes relocated |
|---|---:|---:|---:|---:|---:|
| Double | 9 | 2,048 | 4,092 | 12,288 | 8,160 |
| Grow by half | 14 | 1,531 | 2,024 | 10,208 | 12,204 |
| Reserve exactly once before writing | 1 | 1,025 | 0 | 4,100 | 0 |

This count lands just after a doubling. At 4,096 pushes, doubling ends exactly full and 1.5× leaves 1,070 unused slots. Neither factor minimizes waste at every length. Start with doubling for unknown lengths, consistent with the [existing growth measurements](#measurements). Keep the factor private. Give callers who know the size a way to avoid speculation.

## Compared

These are equivalent tasks, with different meanings of “reserve”. The growth factors below are implementation choices. Programs should rely only on the capacity each API promises.

| Collection | Add one item | Plan for `n` more | Take the last item |
|---|---|---|---|
| Nex `Vec<T>` | `v.try_push(x)?` | `v.try_reserve(n)?` | `v.pop()` returns `Option<T>` |
| C++ `std::vector<T>` | `v.push_back(x)` | Check the sum, then `v.reserve(v.size() + n)` | Check nonempty, move from `back()`, then `pop_back()`. [C++ vector](https://eel.is/c++draft/vector.overview) |
| Rust `Vec<T>` | `v.push(x)` | `v.try_reserve(n)?` | `v.pop()` returns `Option<T>`. [Rust Vec](https://doc.rust-lang.org/std/vec/struct.Vec.html) |
| Zig 0.15.2 `std.ArrayList(T)` | `try v.append(gpa, x)` | `try v.ensureUnusedCapacity(gpa, n)` | `v.pop()` returns `?T`. [Zig ArrayList](https://github.com/ziglang/zig/blob/0.15.2/lib/std/array_list.zig) |
| Go `[]T` | `v = append(v, x)` | `v = slices.Grow(v, n)` | Check length, read the final value, then reslice. Clear the slot first if it would retain references. [Go slices](https://pkg.go.dev/slices#Grow) · [Tail clearing](https://go.dev/blog/generic-slice-functions) |
| Swift `Array<T>` | `v.append(x)` | `v.reserveCapacity(v.count + n)` | `v.popLast()` returns an optional. [Swift Array](https://github.com/swiftlang/swift/blob/main/stdlib/public/core/Array.swift) · [Swift popLast](https://github.com/swiftlang/swift/blob/main/stdlib/public/core/RangeReplaceableCollection.swift#L806) |

#### Implementation lessons

- **C++.** MSVC tracks begin, end and capacity end. It typically grows by 1.5×, guarding overflow. Reallocation invalidates outstanding element references. C++ also offers `pmr::vector` with a runtime memory resource. Nex can use the same provider indirection while enforcing loan conflicts at compile time. [MSVC vector](https://github.com/microsoft/STL/blob/main/stl/inc/vector#L1959-L1974) · [C++ capacity rules](https://eel.is/c++draft/vector.capacity) · [MSVC polymorphic allocator](https://github.com/microsoft/STL/blob/main/stl/inc/xpolymorphic_allocator.h)
- **Rust.** The default vector tracks a pointer, length and capacity. Its raw storage code checks the additional count, normally doubles, and picks a smaller initial count for large elements. Adopt its additional-count convention, explicit exact reservation and ownership-returning pop. Nex also gives ordinary push a recoverable allocation error. [Rust storage implementation](https://doc.rust-lang.org/src/alloc/raw_vec/mod.rs.html#532-550) · [Rust reservation](https://doc.rust-lang.org/std/vec/struct.Vec.html#method.try_reserve_exact)
- **Zig.** The caller passes the allocator to growth and deinitialization. Growth tries to remap the block, then allocates and copies only live elements if necessary. There are separate operations for assumed and checked spare capacity. Adopt the live-prefix copy and reserved writes. Nex remembers the provider because automatic cleanup must work after moves. [Zig growth](https://github.com/ziglang/zig/blob/0.15.2/lib/std/array_list.zig#L1090-L1126) · [Zig append variants](https://github.com/ziglang/zig/blob/0.15.2/lib/std/array_list.zig#L805-L831)
- **Go.** Appending may reuse shared backing storage or return a slice over a new array. The runtime moves from doubling small capacities toward 1.25× growth for large ones. Keep Nex views cheap, but give growth exclusively to the owner so a view cannot silently diverge from it. [Go specification](https://go.dev/ref/spec#Appending_and_copying_slices) · [Go growth implementation](https://go.dev/src/runtime/slice.go#L325)
- **Swift.** Arrays can share storage until mutation requires a unique copy. This makes assignment convenient, but a later write can pay for copying the collection. Nex assignment moves the owner. `try_clone(mem)` puts that cost and failure at a named call. [Swift Array implementation](https://github.com/swiftlang/swift/blob/main/stdlib/public/core/Array.swift#L1118)

How failure and safety differ:

| | Nex `Vec` | Rust `Vec` | Go slice | C++23 `vector` | Zig `ArrayList` |
|---|---|---|---|---|---|
| Growth failure | Must be handled | `push` aborts; `try_reserve` is separate | Panic | Exception | Error |
| Stale reference after growth | Compile error, once loans exist | Compile error | Valid memory, maybe the old array | Undefined behavior | Unchecked |
| Spare memory | Hidden | Reachable with `unsafe` | Reachable by reslicing | Hidden | Reachable |
| Relocation | Bytes | Bytes | Bytes | Move or copy constructors | Bytes |

Append a tag and a body, leaving the output unchanged on failure:

```text
// Nex (proposed)
fn frame(tag: u8, body: View<u8>, edit out: Vec<u8>) throws(AllocError) {
    out.try_reserve(body.len + 1)?     // the only call that can run out of memory
    out.push_reserved(tag)
    out.extend_reserved(body)          // room exists, so no request is made
}
```

```rust
fn frame(tag: u8, body: &[u8], out: &mut Vec<u8>) -> Result<(), TryReserveError> {
    out.try_reserve(body.len() + 1)?;
    out.push(tag);
    out.extend_from_slice(body);
    Ok(())
}
```

```cpp
// body must not point into out: nothing checks it
void frame(std::uint8_t tag, std::span<const std::uint8_t> body, std::vector<std::uint8_t>& out) {
    out.reserve(out.size() + body.size() + 1);    // total, not additional
    out.push_back(tag);
    out.append_range(body);
}
```

## Measurements

Sources are in [bench/buffer](../../../../bench/buffer). The raw rows are not committed; the programs write them again. **No Nex compiler takes part.** "Prototype" is a small C++ class with the proposed layout, a failure result and `realloc` growth. Medians of five launches, nanoseconds per element (per byte for the last two rows), lower is better. AMD Ryzen 5 5600, Windows, Clang 23.1.7 with the MSVC library, rustc 1.100.1, one pinned logical CPU on a machine in normal use.

| Case, `u32` unless stated | `std::vector` | Rust `Vec` | Prototype 2x | Prototype 1.5x |
|---|---:|---:|---:|---:|
| Push 16, growing | 24.6 | 7.9 | 7.0 | 10.4 |
| Push 4,096, growing | 1.66 | 0.79 | 0.56 | 1.55 |
| Push 8,388,608, growing | 3.60 | 2.01 | 1.97 | 3.23 |
| Append 8,388,608 in chunks of 4,096 | 2.85 | 1.47 | 1.50 | 2.87 |
| Push 4,096 after `reserve` | 0.93 | 0.49 | 0.46 | 0.34 |
| Same with `push_reserved` | | | 0.05 | 0.05 |
| Push 1,048,576 owning elements | 13.7 | 8.1 | 7.5 | |
| Fill 1 MiB of spare capacity | 0.040 | 0.040 | 0.040 | |
| Zero 1 MiB, then fill it | 0.082 | 0.085 | 0.082 | |

- **Growth factor matters most.** At 1.5 the prototype is close to `std::vector`, whose library also uses 1.5. Factor 2 was up to 2.8 times faster. It can leave more memory unused, and memory use was not measured.
- **`realloc` alone is a small gain** from 4,096 elements up: compare `std::vector` with the 1.5x prototype. At 16 elements the difference comes from the first capacity. The owning-element row compares 2x with 1.5x, so it does not isolate relocation.
- **A first capacity of 8 helps small buffers:** 7.0 against 21.2 for a first capacity of 1, at 16 pushes.
- **`push_reserved` earns its place.** With no growth path in the loop it was about 9 times faster at 4,096 elements, most likely through vectorization; the assembly was not inspected. At 8 million the gap was 0.78 against 1.15.
- **Zeroing doubles the cost of filling,** by about 0.04 ns per byte at 1 MiB.
- **Unexplained:** Rust's two fill cases at 64 KiB took 0.43 to 0.45, about 20 times the others, and not at 4 KiB or 1 MiB. No conclusion is drawn from those cells, which are left out above.

Small differences here are noise. Reserved-push cells vary between launches by more than the gaps between them.

### Further speed

No API change is needed for any of these. They were measured with stand-ins, through `bench/buffer/run_speed.ps1`. Medians of five launches on the machine above, lower is better.

| Idea | Case | Without | With | Verdict |
|---|---|---:|---:|---|
| Check capacity once before a filtering loop | 64 inputs, ns per input | 2.29 | 0.87 | **Worth doing** |
| | 4,096 inputs | 0.79 | 0.67 | |
| | 1,048,576 inputs | 2.58 | 1.12 | |
| Read into spare capacity without zeroing | 4 KiB chunks, ns per byte | 0.455 | 0.449 | Small. Stays deferred |
| | 64 KiB chunks | 0.470 | 0.463 | |
| | 1 MiB chunks | 0.531 | 0.459 | |
| Take the allocator's whole block as capacity | Push 4,096 bytes, ns per byte | 0.406 | 0.440 | **No gain here** |
| Promise that the output is unshared | Add 4,096 floats, ns per float | 0.090 | 0.090 | No gain on long loops |
| | Add 4,194,304 floats | 0.256 | 0.256 | |

- **Checking once** costs memory: the loop reserved room for every input and kept about half. An optimizer may do this only where an earlier failure cannot be observed.
- **Zeroing** mattered far less with a real file read, served from the system cache, than in the memory-to-memory case above: 1 to 14 percent, not half. A read from disk would hide it further.
- **The whole block** is exactly the requested size with the Microsoft C library (`_msize`), so capacity and the number of growths were identical. The timing differences, in both directions, were not investigated. An allocator that reports real block sizes could differ.
- **Unshared memory** made no difference on long loops, most likely because the compiler checks for overlap once and vectorizes anyway. The 16-element result is left out: the safe and raw-pointer versions differ in more than the promise, so it does not isolate the effect.

## Left out

Deferred until a workload justifies them: middle insertion and removal, partial shrinking, inline storage, access to uninitialized slots and a user-defined clone protocol. An earlier draft specified these operations:

| Deferred operation | Work | Invalid input or failure |
|---|---|---|
| `append_fill(value, count)`, `T` is Copy | At most one request. Into an empty vector with no capacity, asks for exactly the size needed | `AllocError`, nothing appended |
| `insert(i, v)` | Moves `len - i` elements | Traps when `i > len`, before allocating. `AllocError` consumes the value |
| `remove(i) -> T` | Moves `len - i - 1` elements, keeps order | Traps when `i >= len` |
| `remove_range(a, b)` | Destroys, then closes the gap once | Traps unless `a <= b <= len`, before destroying |

An index is a number, so it survives growth but not `insert` or `remove`, and nothing warns. `Vec` declares no `find`, `slice`, `swap` or `sort` of its own: they come from the conversion to `View` or `ViewMut`. A `ViewMut` method on a mutable vector borrows it exclusively, so `b[2..].sort()` sorts in place.

| Not included | Write |
|---|---|
| `resize(n, v)` | Grow with `append_fill(v, count)`, shrink with `truncate(n)` |
| `swap_remove(i)` | `b.swap(i, b.len - 1)`, then `b.pop()` |
| `with_capacity` | `new`, then `try_reserve_exact` |
| `is_empty`, `first`, `last` | `len`, `get` |
| `shrink_to_fit` | Assign a new vector |
| `retain`, `drain` | Wait for closures or iterators |

## Delivery

### Acceptance tests

| Case | Required observation |
|---|---|
| Construction, reserve zero, empty extend, exact fit, clear and reuse | No unnecessary requests. Check `len`, `capacity`, the last writable slot and a full `push_reserved` trap |
| [Decode and clear](../../../../tests/conformance/pass/inspect_save_length.nex) | Valid, empty and truncated packets. Verify payload address and length, zero decoder allocations, and retained capacity after successful clear. [Clearing before last use](../../../../tests/conformance/fail/inspect_clear_while_view_live.nex) stays NX0201 |
| Failed push and reserve | Fail each actual allocation in turn. Snapshot the old block and live owners. Verify one cleanup of the consumed input, [NX0203 on reuse](../../../../tests/conformance/fail/use_after_failed_try_push.nex), and that `enqueue` returns the file in `.err` (needs ruling 12) |
| Bulk copy | Reject self-extension and non-`Copy` input. Force failure with one slot left and two elements to append. Neither element is written |
| Exact reservation and reserved writes | Check the requested bytes independently of provider rounding. No further request for an exact fit. An `extend_reserved` call with too little room traps before the first write. Verify that changing a vector built with `try_from` leaves its source untouched |
| Ownership on removal | Pop from empty and full vectors. Move a popped file to a second vector (needs ruling 12), truncate the first, then clear both. `truncate(n)` with `n >= len` changes nothing. Verify one cleanup per owner in reverse order within each vector and no storage request. Repeat `pop`, `truncate` and `clear` on zero-sized elements |
| Mixed providers | Move a child from A into a parent on B. Clone onto C, including a `Vec<String>`. Fail each outer and inner request separately. Assign a vector on B over one on A and verify that the old block is released through A. Check rollback order, no leaked blocks, independent mutation, and the exact provider and requested size on every release |
| [Capacity limit](../../../../tests/conformance/pass/row6_try_reserve_beyond_capacity.nex) | Exercise a small simulated limit, exact limit, one past, near-overflow doubling, padded and over-aligned elements, zero stride and maximal counts. Oversize causes zero provider calls |
| Diagnostics | A bare `Vec.new()` is NX0405. `get`, `try_from`, `try_extend`, `extend_reserved` or `try_clone` on an unsupported element is rejected (`get` reports NX0401 today). An ignored `enqueue` result is NX0501 |
| `allocator()` | Returns the construction provider after moves and growth. `v = Vec.new_in(v.allocator())` is accepted and releases the old block through that provider |
| Reserved loop | In generated native code, a `push_reserved` loop after `try_reserve` vectorizes and makes no provider load |
| Constructor inference | `Vec.new()` and `new_in` from the expected type, `try_from` from its argument, and both through `?` |

The [slice 9 fake](../../../../tests/ir/fakes.cpp) grows to exact fit. Its [three-push test](../../../../tests/unit/lower_corpus_test.cpp) can fail the second allocation on the second push. For native tests, start with one spare slot to force growth on push two. Compare ownership and contents at the same failure point, without requiring identical growth schedules.

### Scope and migration

Keep the implementation small. Share one checked growth routine that takes the policy (exact, amortized or scalar push) as a parameter. Implement `try_push` and `try_extend` as reservation followed by the corresponding reserved write. `clear()` is `truncate(0)`. Defer middle insertion and removal, partial shrinking, inline storage, access to uninitialized slots and a user-defined clone protocol until a workload justifies them.

#### Prerequisites

- **A recorded decision.** [ADR 0034](../../../decisions/0034-vec-and-stored-allocator.md), accepted on 28 December 2026, records the name and the stored provider for every container. [Rulings 9 and 37](../../../decisions/0021-feature-audit-rulings.md) and the [design overview](../../../../Nex.md#memory-allocation-and-libraries) say `Buffer`, and the drafts for [maps](map.md), [sets](set.md), [pools](../allocation/pool.md), [deques](deque.md), [priority queues](priority-queue.md) and [sorted maps](sorted-map.md) propose `A: Allocator = Heap`. Without one decision there are two allocator models.
- **Generic built-in statics.** `new`, `new_in` and `try_from` must infer `T` as a source-declared generic type does, and a built-in signature must be able to take `View<T>`. The compiler's [built-in member table](../../../../compiler/names/builtins.hpp) can express neither.
- **Ruling 12.** `pop` returns an owner through an option and `enqueue` returns one through a result. Taking either out needs a pattern that moves a payload.

#### Order

1. Rename `Buffer` to `Vec` as its own change, with no behaviour change: compiler (names, analysis, IR, lowering and diagnostics), conformance, unit, IR and end-to-end tests, examples, `bench/compiler`, the reference and other language drafts, the design overview, the [master plan's slice 12](../../../specs/2026-12-12-nex-master-plan.md#12-core-and-alloc-libraries-resources-and-buffers-stage-3), the backlog and the [diagnostic codes](../../../contracts.md#diagnostic-codes). Leave historical records as written.
2. Land the prerequisites, then the new behaviour. The [interpreter's buffer model](../../../../tests/ir/eval.hpp) has no provider, so provider, `pop`, `truncate` and clone tests need new model state, IR built-ins and verifier rules.

Continue to support concrete element types through the built-in path until specialization is available. There is a single public name, with no permanent alias.
