# Buffer: API, ownership and borrowing rules

**For slice 12, see the [Vec API draft](../specs/2026-12-27-slice-12-vec.md).** The compiler still calls this type `Buffer<T>`. This earlier proposal explores a wider API and [growth benchmarks](#benchmarks). Its implementation notes predate slice 9.

`Buffer<T>` is the growable owned sequence. It owns its elements and storage, and lends them as [views](views.md). The allocator is stored in the value, not in the type ([ADR 0034](../decisions/0034-vec-and-stored-allocator.md)).

**Recommendation.** One type, `Buffer<T>`. Plain names, with failure visible in the signature. Every `edit` call conflicts with every live view. Storage is relocated as bytes. Start growth at factor 2, which [measured faster](#benchmarks) than 1.5.

## What exists today

| Status | Fact |
|---|---|
| In the compiler | `len`, `get`, `clear`, `try_reserve`, `push_reserved`, `try_push` |
| Not in the compiler | `capacity`, `new`, `new_in`, `allocator` and everything else below |
| Draft rules | A `take` argument is consumed even on failure. Failed growth returns `AllocError` and leaves the buffer unchanged. Elements cannot be views |
| Checked | Moves and loan conflicts, also through the results of calls and calls that may store a view. Nothing has been compiled or run |

## API

```text
Buffer<T>                                    not Copy, has cleanup
    static fn new() -> Buffer<T>               never allocates. Hosted only
    static fn new_in(mem: Allocator) -> Buffer<T>  never allocates
    fn allocator() -> Allocator                    the one it uses

    len: usize                                 read-only
    capacity: usize                            read-only

    edit fn reserve(additional: usize) throws(AllocError)
    edit fn push(take value: T) throws(AllocError)
    edit fn push_reserved(take value: T)
    edit fn append(src: View<T>) throws(AllocError)                  T is Copy
    edit fn append_fill(value: T, count: usize) throws(AllocError)   T is Copy
    edit fn insert(i: usize, take value: T) throws(AllocError)

    edit fn pop() -> Option<T>
    edit fn remove(i: usize) -> T
    edit fn remove_range(start: usize, end: usize)
    edit fn clear()
```

Indexing, ranges, `get` and every view operation come from the conversion to `View` or `ViewMut`. `Buffer` declares no `find`, `slice`, `swap` or `sort` of its own. A `ViewMut` method on a mutable buffer borrows it exclusively, so `b[2..].sort()` sorts in place. This adds one rule to [views](views.md): the receiver of a `ViewMut` `edit fn` counts as expecting a `ViewMut`.

| Operation | Work | Invalid input or failure |
|---|---|---|
| `reserve(n)` | Room for `n` more. At most one request to the allocator | `AllocError` |
| `push` | Amortized O(1) | `AllocError`, value consumed |
| `push_reserved` | O(1), never allocates | Traps when `len == capacity` |
| `append`, `append_fill` | At most one request, then one copy. Into an empty buffer with no capacity, asks for exactly the size needed | `AllocError`, nothing appended |
| `insert(i, v)` | Moves `len - i` elements | Traps when `i > len`, before allocating |
| `pop` | O(1) | `.none` when empty |
| `remove(i)` | Moves `len - i - 1` elements, keeps order | Traps when `i >= len` |
| `remove_range(a, b)` | Destroys, then closes the gap once | Traps unless `a <= b <= len`, before destroying |
| `clear` | Destroys all, keeps capacity | None |

### Left out

| Not included | Write |
|---|---|
| `resize(n, v)` | Grow with `append_fill(v, count)`, shrink with `remove_range(n, b.len)` |
| `swap_remove(i)` | `b.swap(i, b.len - 1)`, then `b.remove(b.len - 1)` |
| `with_capacity`, `reserve_exact` | `new`, then `reserve` |
| `truncate`, `is_empty`, `first`, `last` | `remove_range`, `len`, `get` |
| `shrink_to_fit` | Assign a new buffer. Partial shrinking waits for a use |
| `retain`, `drain` | Wait for closures or iterators |

`clear` repeats `remove_range(0, b.len)` and is kept as the one exception: it exists already and states intent.

`push` and `push_reserved` are not two spellings of one job. `push` may allocate and fail. `push_reserved` cannot, which is what code that must not allocate calls.

`try_reserve` and `try_push` become `reserve` and `push`: `throws` already says they can fail. The names are two strings in `compiler/names/builtins.cpp`, and about 40 files mention them, some historical.

`try_clone` stays on `Buffer` when the elements can be cloned ([decision 37](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). Its signature, and any `try_clone_in`, are not designed; for `Copy` elements, `new` then `append` works meanwhile.

## Failure and ownership

| Failure | Buffer | Argument |
|---|---|---|
| `reserve` | Address, length, capacity and elements unchanged | None |
| `push`, `insert` | Unchanged | Consumed and cleaned up once |
| `append`, `append_fill` | Unchanged, never partly appended | Source untouched |
| Trap | No cleanup guarantee | No cleanup guarantee |

To keep a value when memory runs out, reserve first:

```text
fn enqueue(edit queue: Buffer<File>, take file: File) throws(AllocError) {
    queue.reserve(1)?            // file still belongs to this function
    queue.push_reserved(file)    // cannot fail
}
```

## Borrowing

Every `edit` call conflicts with every live view, `push_reserved` included, although it moves no element. A finer rule would need a loan contract per method.

```text
let head: View<u8> = b[..4]
b.push(1)?                  // rejected: head is used below
inspect(head)

let n = b[..4].len
b.push(1)?                  // accepted: an integer borrows nothing

b.append(b[..4])?           // rejected: source and destination are one buffer
b.push(b[0])?               // accepted for Copy: read before the edit begins

let f = files[0]            // borrows: files cannot change while f is in use
let f = files.remove(0)     // accepted
let old = replace(edit files[0], fresh)   // accepted
```

An index is a number, so it survives growth but not `insert` or `remove`, and nothing warns.

## Reading into a buffer

Spare capacity is never visible through length, index or view.

```text
// 1. Through a chunk: one extra copy, and a failed read leaves b clean
let n = file.read(edit chunk)?
b.append(chunk[..n])?

// 2. Directly: no extra copy, but zeroes first
let old = b.len
b.append_fill(0, 4096)?
let n = file.read(edit b[old..]) catch ...     // remove the zeros before passing the error on
b.remove_range(old + n, b.len)
```

A later addition to the file API, `read_reserved(edit dst: Buffer<u8>)`, would read into spare capacity and count only the bytes written. It waits until zeroing shows up in a real program. Nothing exposes a `set_len` or uninitialized memory.

## Elements that own resources

- Any element that is not a view or holds one is allowed.
- `clear`, `remove_range` and cleanup destroy from the last element to the first, then release the storage.
- `b[i] = x` evaluates `x`, cleans up the old element, then stores.
- `pop` on non-`Copy` elements relies on the rule that matching a temporary gives the values themselves ([decision 12](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). `remove` does not.

## Layout, growth and relocation

- A pointer, a length, a capacity and the allocator's provider: 32 bytes on 64-bit with the plain handle that [ADR 0034](../decisions/0034-vec-and-stored-allocator.md) prototypes. The layout is private.
- `new_cap = max(len + additional, 2 * capacity)`, with a minimum of 8 for small elements. `reserve` on an empty buffer asks for exactly what was requested. Only amortized O(1) `push` is promised.
- Before calling the allocator, check `len + additional`, the multiplication by the element size and the largest allocation. Each failure is `AllocError`.
- Zero-sized elements never allocate.
- Relocation copies bytes. Nex has no user-defined move and elements hold no views. Any future pinned or self-referential type must be barred from buffers.

The allocator needs three private operations:

| Operation | Requirement |
|---|---|
| `allocate(bytes, align)` | Aligned storage or failure |
| `grow(block, live, old, new, align)` | In place or moved, keeping the live bytes. On failure the old block is untouched |
| `release(block, bytes, align)` | The size and alignment that were allocated |

## Compared with other languages

| | Nex proposal | Rust `Vec` | Go slice | C++23 `vector` | Zig `ArrayList` |
|---|---|---|---|---|---|
| Growth failure | Must be handled | `push` aborts; `try_reserve` is separate | Panic | Exception | Error |
| Stale reference after growth | Compile error, once loans exist | Compile error | Valid memory, maybe the old array | Undefined behavior | Unchecked |
| Spare memory | Hidden | Reachable with `unsafe` | Reachable by reslicing | Hidden | Reachable |
| Relocation | Bytes | Bytes | Bytes | Move or copy constructors | Bytes |

Append a tag and a body, leaving the output unchanged on failure:

```text
// Nex (proposed)
fn frame(tag: u8, body: View<u8>, edit out: Buffer<u8>) throws(AllocError) {
    out.reserve(body.len + 1)?     // the only call that can run out of memory
    out.push_reserved(tag)
    out.append(body)?              // room exists, so no request is made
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

The `?` on `append` is noise: the type does not know that room was reserved.

## Benchmarks

Sources are in [bench/buffer](../../bench/buffer). The raw rows are not committed; the programs write them again. **No Nex compiler takes part.** "Prototype" is a small C++ class with the proposed layout, a failure result and `realloc` growth. Medians of five launches, nanoseconds per element (per byte for the last two rows), lower is better. AMD Ryzen 5 5600, Windows, Clang 23.1.7 with the MSVC library, rustc 1.100.1, one pinned logical CPU on a machine in normal use.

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

## Further speed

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

## Adoption

1. Loans and result origins across modules, so that views are protected at all.
2. The renames, with the reference and the test cases.
3. Default type parameters, `new`, `new_in` and `capacity`.
4. A small trusted core for growth, slots and shifting, first for `Copy` elements.
5. Owning elements, `remove`, then `pop`.

Reject: any `edit` call under a live view, a copied view or a view live around a loop; appending a buffer to itself; using a value after a failed `push`; writing `len`; `new` in freestanding code. Test: fail each allocation in turn and find the buffer unchanged; `insert` at 0, the middle, `len` and past it; cleanup in descending order, each element once; no request from `push_reserved` or from `append` within capacity.
