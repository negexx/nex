# Views

**Status:** proposed, not implemented, except the cuts of rulings 32 and 36 ([ADR 0022](../../../decisions/0022-view-cuts.md)) · **Rating:** not rated · **Decided:** a `ViewMut` can be lent as a `View`, and `let p = items[i]` borrows a non-`Copy` element ([ADR 0021](../../../decisions/0021-feature-audit-rulings.md), rulings 20 and 21). Nothing here binds the project unless an accepted decision record says so.

## What it is

`View<T>` and `ViewMut<T>` belong in `core`. They borrow a contiguous sequence of initialized elements that something else owns, such as an array or a [`Vec<T>`](vec.md). Forming a view takes constant time, copies no elements and requires no heap. The existing rules are in [views and origins](../../../language/reference.md#views-and-origins).

| Type | Access | Copyable | Typical owner |
|---|---|---|---|
| `View<T>` | Read, shared | Yes, even when `T` is not | Arrays, `Vec<T>`, literals |
| `ViewMut<T>` | Read and write, exclusive | No | A mutable array or `Vec<T>` |
| `str` | Read, UTF-8 text | Yes | `String`, literals |

The parameter mode decides how a call borrows. `fn inspect(v: View<u8>)` reads and `fn modify(edit v: ViewMut<u8>)` writes, and the call shows it: `inspect(w)`, `modify(edit w)`. A method receiver takes no marker. A `ViewMut` parameter without `edit` is rejected at the signature (decision 36). A `View` or `str` never grants writing. Ordinary assignment keeps its meaning: `let next = w` moves a `ViewMut` and copies a `View`.

## Nex

```nex
enum DecodeError { missing_length, truncated }

fn payload(input: View<u8>) -> View<u8> from input throws(DecodeError) {
    let count = input.get(0).ok_or(DecodeError.missing_length)?
    return input[1..].prefix(usize(count)).ok_or(DecodeError.truncated)?
}
```

## Rust

```rust
enum DecodeError { MissingLength, Truncated }

fn payload(input: &[u8]) -> Result<&[u8], DecodeError> {
    let count = *input.first().ok_or(DecodeError::MissingLength)?;
    input[1..].get(..usize::from(count)).ok_or(DecodeError::Truncated)
}
```

## C++23

```cpp
#include <cstdint>
#include <expected>
#include <span>

enum class DecodeError { missing_length, truncated };

std::expected<std::span<const std::uint8_t>, DecodeError>
payload(std::span<const std::uint8_t> input) {
    if (input.empty()) return std::unexpected(DecodeError::missing_length);
    const std::size_t count = input[0];
    if (count > input.size() - 1) return std::unexpected(DecodeError::truncated);
    return input.subspan(1, count);  // nothing ties the result to the input's lifetime
}
```

## Design

### Choosing a parameter

| What the caller wants | Declaration | Call | Permission |
|---|---|---|---|
| Inspect existing bytes | `fn inspect(src: View<u8>)` | `inspect(packet)` | Read. Other readers can share the bytes |
| Change bytes in place | `fn mask(edit dst: ViewMut<u8>)` | `mask(edit packet)` | Exclusive access to the existing elements |
| Change how many bytes exist | `fn append(edit out: Vec<u8>)` | `append(edit packet)` | Grow, truncate or replace the owner |

Use the first two signatures for both arrays and vectors. A decoder can work with stack storage, a file reader's scratch space or a vector from any allocator. Only the last signature depends on `alloc`.

**Keep the two names.** `ViewMut` says what a value permits, even in a local binding or a return type. `edit` tells the caller which argument a function can change. Spelling both types `View` and relying on `edit` alone would leave `let part = ...` and a returned view without a way to express exclusive access. Keep the existing type names and the [decided call syntax](../../../decisions/0021-feature-audit-rulings.md) together.

### Reading a frame

The [Motorwatch packet](https://github.com/negexx/nex/blob/765a180/examples/motorwatch/src/records.nex) starts with a one-byte count. A missing header, a zero count and a truncated body have different meanings.

The first successful read proves the header exists, so `input[1..]` is safe. `prefix` checks the remaining length directly. With `[2, 72, 81, 99]`, the result borrows just `[72, 81]`, leaving 99 for the next frame. With `[0]`, it succeeds with an empty view.

This example uses the [proposed Option helper](../../../language/library-priorities.md#the-first-three-new-operations) `ok_or`. A `match` on each option must work independently of that helper. Both paths preserve the input as origin. Use `Vec.try_from(body)?` only when the bytes must survive reuse of the input.

### Writing into caller storage

```nex
enum WriteError { short_output }

fn write_header(src: View<u8>, edit dst: ViewMut<u8>) -> usize throws(WriteError) {
    if src.len > dst.len {
        throw .short_output
    }
    dst[..src.len].copy_from(src)
    return src.len
}
```

The caller supplies distinct storage, for example `write_header(header, edit scratch)?`. A short destination stays untouched. A longer destination keeps its unused tail. The explicit range tells the reader exactly which bytes change.

For two regions of the **same** allocation, borrow once. A stream reader can discard a consumed prefix and shift the remaining bytes to the front.

```nex
fn compact(edit bytes: ViewMut<u8>, consumed: usize) -> Option<usize> {
    if consumed > bytes.len {
        return .none
    }
    bytes.copy_within(consumed, bytes.len, 0)
    return .some(bytes.len - consumed)
}
```

For `[10, 20, 30, 40]` and `consumed = 1`, the result is `.some(3)` and the storage contains `[20, 30, 40, 40]`. Only the first three bytes belong to the remaining packet. A vector owner may call `truncate(3)` after the loan ends. A view cannot change its owner's length.

### Public API

These are described signatures, following the [reference appendix](../../../language/reference.md#described-signatures). Conditions on `T` describe when a method is available.

```text
View<T>                                              Copy, shared
    len: usize                                       read-only element count
    v[i]                                             indexed read
    v[a..b], v[a..], v[..b], v[..]                   shared subview
    fn get(i: usize) -> Option<T>                    T is Copy
    fn prefix(n: usize) -> Option<View<T>> from self
    fn slice(start: usize, end: usize) -> Option<View<T>> from self

ViewMut<T>                                           move-only, exclusive
    len: usize                                       read-only element count
    w[i], w[i] = value                               indexed read or replacement
    w[a..b], w[a..], w[..b], w[..]                   see borrowing rules below
    edit fn fill(value: T)                            T is Copy
    edit fn swap(i: usize, j: usize)
    edit fn copy_from(src: View<T>)                   T is Copy
    edit fn copy_within(start: usize, end: usize, dest: usize)   T is Copy
```

`ViewMut` gets the read methods by lending a shared view. Thus `w.prefix(n)` always yields a **shared** result on success. A mutable owner can use the write methods through the same conversion as an `edit ViewMut<T>` argument. An exclusive local may call them even when its binding is `let`, because they only change elements. Arrays and `Vec` share these contracts, including the existing `get` behavior.

#### Reading and bounds

| Operation | Result | Invalid input |
|---|---|---|
| `v[i]` | Element at zero-based index `i` | Trap when `i >= len` |
| `v.get(i)` | Copy one element into `.some` | `.none` |
| `v[a..b]` | Borrow elements from `a` up to but excluding `b` | Trap unless `a <= b <= len` |
| `v.slice(a, b)` | Same half-open range, wrapped in `.some` | `.none` for reversed or out-of-range bounds |
| `v.prefix(n)` | Equivalent to `v.slice(0, n)` | `.none` if `n > len` |

All five are O(1). Use brackets for an invariant and options for uncertain input. Indexes and endpoints are `usize`. Omitted endpoints mean zero and length. A subview counts from zero. `^1` is the last element of a nonempty view. `^0` is the end boundary and cannot index an element. Constant errors on fixed arrays retain the [language's index rules](../../../language/reference.md#bounds-checked-indexing-and-get).

`prefix(0)` and `slice(len, len)` succeed. No operation silently clamps. The second argument to `slice` is always an **end**, matching bracket syntax. For untrusted offset and count, check `offset <= len` before using `v[offset..].prefix(count)`. Computing `offset + count` first could trap before any method runs.

Keep `prefix` as one deliberate convenience for length-prefixed protocols. Use `get(0)`, `len == 0` and `v[a..]` for the other common cases. Defer search, ordering and sorting to algorithms with their own comparison and memory contracts.

#### Writing and overlap

| Operation | Work | Contract |
|---|---|---|
| `w.fill(x)` | O(len) | Evaluate `x` once. Write every slot. Empty is valid |
| `w.swap(i, j)` | O(1) elements | Check both indexes first. Equal valid indexes do nothing. Exchange owners without cloning or dropping them |
| `w.copy_from(src)` | O(len) | Require equal lengths and non-overlapping loans. A length mismatch traps before writing |
| `w.copy_within(a, b, d)` | O(b − a) | Copy the original `[a, b)` to the range starting at `d`. Either direction may overlap. The source outside the destination is unchanged |

All four use existing storage. For `copy_within`, check `a <= b <= len` and `d <= len`, then `b - a <= len - d`. Trap before any write on a bad range. Both subtraction operands are ordered before subtraction. An empty copy to `len` is valid.

These operations have no allocation failure. `try_` stays reserved for operations like `Vec.try_extend` that may request memory. A caller with a variable output size can narrow the destination explicitly, as in `write_header`. Keep one exact copy and one overlap-safe copy. Neither requires unchecked access in user code.

### Borrowing rules

1. **Shared.** A `View<T>` copies its descriptor, even for a non-`Copy` element. Copies share the original loan. A `var` binding may be rebound but cannot grant writes. No shared view converts to an exclusive one. `str.bytes()` returns a shared byte view.
2. **Exclusive.** Form a `ViewMut<T>` only from a mutable place. An owned local `let w: ViewMut<u8> = storage` can change elements. The binding itself cannot be reassigned. Passing `edit w` lends access for the call. Moving a local exclusive view transfers that access. A callee cannot move its caller's `edit` parameter out.
3. **Reading through an exclusive view.** For a read method or an expected `View<T>`, lend the exclusive view for shared access. The parent can read but cannot write while any derived reader is live. An integer such as `len` carries no loan.
4. **Parts.** For arrays and vectors, a bare range defaults to a shared view. For an exclusive view, allow an immediate element access, a shared read, or an exclusive range passed directly to an `edit` call or mutating method. Evaluate the receiver and arguments once in order. Later arguments may read the reserved receiver before the edit starts. This is why `bytes.copy_within(consumed, bytes.len, 0)` works.
5. **Last use.** A shared loan blocks owner edits, including `clear`, `truncate` and reserved pushes. An exclusive loan also blocks owner reads. Follow every copy, subview and successful option or result through `match`, `?`, `catch` and calls across modules. Even an empty subview keeps its origin. Preserve last-use rules on branches and loop back edges.
6. **Elements.** Indexing copies a `Copy` value. For an owner, use an in-place borrow under [ruling 21](../../../decisions/0021-feature-audit-rulings.md) or pass it directly to a reader. A write evaluates the replacement, drops the old value once and stores the new one. Use `Vec.pop()` for extraction. Keep `get` restricted to `Copy` until the language can return a single borrowed element.

```text
let head = bytes.prefix(4)
bytes.fill(0)                    // rejected if head is used below
inspect_optional(head)

let n = bytes.len
bytes.fill(0)                    // accepted, n borrows nothing
return n

bytes[..4].copy_from(bytes[4..8]) // rejected, same root in one edit call
bytes.copy_within(4, 8, 0)        // accepted when len >= 8
```

These are three independent examples. Two index ranges of the same root still conflict, even if they look disjoint. `copy_within` uses one exclusive receiver and numeric bounds. It needs no new proof of disjointness.

**Views of views.** Keep the [existing exception](../../../language/reference.md#views-stored-in-structs) for types such as `View<str>`. Copying a view-valued element preserves its origins. For writes into a `ViewMut` of views, apply the [store rules](../../../language/reference.md#calls-that-can-store-a-view) to the receiver as well. A bulk write must never smuggle a view of a local into caller storage. Reject a case whose origins cannot be accounted for. Struct fields, vector elements and arrays still cannot hold views.

### Reading through a ViewMut

Decided, but today the checker rejects it (NX0401).

```text
fn total(data: View<u32>) -> u32 { ... }

fn work(edit w: ViewMut<u32>) {
    let a = total(w)          // proposed: accepted
    let b = total(w[1..])     // proposed: accepted, a part is lent for reading
    w[0] = a + b              // both reads ended with their calls
}
```

A `ViewMut`, or a part of one, converts wherever a `View<T>` is expected. While the result is live the `ViewMut` can be read but not written. The result never turns back into a `ViewMut`.

```text
let s: View<u8> = w
let other = s
inspect(s)
w[0] = 1              // rejected: the copy still reads this storage
inspect(other)
```

To exchange an element that owns resources, use the `replace(place, value)` of the allocation proposal: `replace(edit w[i], value)`.

### Parts of a ViewMut

Named and returned writable parts go beyond slice 12: they need a ruling in [ADR 0017](../../../decisions/0017-slice-8-rulings.md) to change.

Today a part can only be an `edit` argument or an immediate element access.

```text
let part = w[a..b]                  // proposed: a named exclusive part
let whole = w[..]                   // proposed: the whole range, w resumes afterwards
let text: View<u8> = w[a..b]        // proposed: a shared part
```

On an array or a `Vec`, `owner[a..b]` stays a `View` unless a `ViewMut` is expected. A later use never changes the type of an earlier binding.

- While an exclusive part is live, its parent can be neither read nor written, `w.len` included. At first this covers the whole owner. Different named fields of one struct do not conflict within a function (decision 19).
- Protection is inherited. Losing an intermediate name releases nothing:

```text
let child = w[1..]
let grandchild = child[1..]
w[2] = 1                // rejected, even if child is never named again
inspect(grandchild)
```

- A loan ends at the last possible use on each path. A copied view, a returned part, a success payload or a local holder extends it. A copied integer does not. A loop can keep it live.

#### Returning a part

```text
fn body(edit p: ViewMut<u8>) -> ViewMut<u8> from p {
    return p[4..]       // proposed: accepted. Traps when p.len < 4
}
```

The caller's `ViewMut` is suspended until the result is done. `return p` stays rejected (NX0211): writing `p[..]` makes the reborrow visible. An exclusive result needs an `edit` origin, and nothing owned by a local, a temporary or a `take` parameter can be returned. With several eligible parameters, `from` names one. The origin follows the value through `Option`, `Result`, `?`, `catch` and `match`.

### Order of evaluation

A receiver and arguments are evaluated once, left to right. An `edit` place is reserved as soon as it is evaluated, so later arguments may read it but not edit, clear or move it. Exclusive access begins at the call.

```text
w.swap(0, w.len - 1)    // accepted: len is read before the edit begins. Still traps on an empty view
copy(edit w, w[..])     // rejected: one argument writes what the other reads
```

### Structs that hold views

No struct holds a view (decision 32, NX0208). A parser object with methods cannot be written. Returnable view structs need their own design, with origins on types, and wait for a second real workload.

```text
struct Parser { input: View<u8>, pos: usize }    // rejected (NX0208) at the field

fn next(input: View<u8>, edit pos: usize) { ... }   // works today
```

### Representation

Target **two machine words** for either view, an address and an element count. That is 16 bytes on x64. Keep the provider, capacity and cleanup with the owner. Enforce origins and exclusivity in the checker. Never dereference an empty range. Preserve the position of an empty subrange within nonempty byte storage. A zero-sized element still has a logical index and bounds.

Safe reborrows add nothing at run time. They do cost checking time, and the checker rejects some safe programs it cannot prove. The compiler may promise LLVM that memory is unshared only where the checker proved it.

### Existing rules and proposed changes

| Status | Effect |
|---|---|
| In the checker | `len`, indexing, ranges, `View.get` for copyable elements, whole-owner loans, and origins through calls. A writable range may be an immediate edit argument. See the [built-ins](../../../../compiler/names/builtins.cpp) and [call loan rules](../../../decisions/0023-call-loans.md) |
| Decided in [ADR 0021](../../../decisions/0021-feature-audit-rulings.md) | Explicit `edit` at calls, shared reads through `ViewMut`, and borrowing a non-copyable element. The current corpus still uses the older call syntax. The [view cuts](../../../decisions/0022-view-cuts.md) already require `edit` on a `ViewMut` parameter and prohibit `take` on views |
| Proposed for slice 12 | `prefix`, `slice`, the four write methods and receiver conversions. An exclusive range used directly as a write receiver follows the existing edit-argument rule. A read method on `ViewMut` uses a shared reborrow, avoiding an illegal read-mode `ViewMut` parameter |
| Separate language decisions | Keep [ADR 0017](../../../decisions/0017-slice-8-rulings.md) restrictions on named and returned exclusive subranges. The [earlier proposal](#parts-of-a-viewmut) explores suspending the parent. Defer simultaneous writable halves until Nex can represent and check two borrowed results |

**Checker baseline.** The current compiler accepts equivalent examples using a free `prefix` function, explicit `match` arms and indexed loops for the two writes. All three lower to IR. The proposed method examples still need library and checker work. Start with `prefix` and `slice` returning the same origin as the receiver, then add shared reborrows and the four writes. Keep the optional `ok_or` shorthand independent of those changes.

| Change | Affects |
|---|---|
| `ViewMut` read as `View` | Programs rejected today (NX0401) become legal |
| Named and returned parts | A ruling in [ADR 0017](../../../decisions/0017-slice-8-rulings.md) (NX0207), which the owner must approve |
| Loans on parts and returns | Needs loans on parts. The checker follows returned views, but only whole owners |

Build the checker changes in this order, each step with its rejection cases, changing the reference and the diagnostic cases together:

1. Whole-owner conflicts and result origins across modules.
2. Shared reborrows: consecutive reads and edits, live copies, early exits, loop back edges.
3. Exclusive parts: parent suspension, parts of parts, temporary and local returns, use after a move.
4. Splitting: empty halves, out-of-bounds points, cleanup of replaced elements exactly once.

## Compared

| Language | Read / write | Implementation and consequence for Nex |
|---|---|---|
| C++ | `std::span<const T>` / `std::span<T>` | MSVC stores a pointer and a size for dynamic extent. A static extent needs only a pointer. A writable span can be copied. Start with one dynamic view per access mode and let fixed arrays carry static sizes. [C++ span](https://eel.is/c++draft/span.overview) · [MSVC layout](https://github.com/microsoft/STL/blob/main/stl/inc/span#L202-L234) |
| Rust | `&[T]` / `&mut [T]` | Checked ranges can return absence. Separate operations cover equal-length copies, overlapping moves and disjoint writable halves. Adopt the first two copy contracts. Splitting needs a way to express two exclusive results. [Rust slices](https://doc.rust-lang.org/std/primitive.slice.html#method.copy_from_slice) · [Checked split](https://doc.rust-lang.org/std/primitive.slice.html#method.split_at_mut_checked) |
| Zig 0.15.2 | `[]const T` / `[]T` | Slices carry a pointer and length. Zig distinguishes `@memcpy` from overlap-safe `@memmove`. In Nex the method names identify whether one or two loans are needed. [Zig slices](https://ziglang.org/documentation/0.15.2/#Slices) · [Zig memory moves](https://ziglang.org/documentation/0.15.2/#memmove) |
| Go | `[]T` for both | The runtime keeps a pointer, length and capacity. `copy` writes as many elements as fit and reports a count. Keep capacity on `Vec` and require callers to select a shorter range explicitly so a packet cannot be silently truncated. [Go runtime](https://go.dev/src/runtime/slice.go#L16) · [Go copy](https://go.dev/ref/spec#Appending_and_copying_slices) |
| Swift | `Span<T>` / `MutableSpan<T>` | A copyable shared span tracks an address and count. The mutable span is noncopyable to preserve exclusivity. This is the closest precedent for the two Nex types. [Swift Span](https://github.com/swiftlang/swift/blob/main/stdlib/public/core/Span/Span.swift#L27-L48) · [MutableSpan design](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0467-MutableSpan.md) |
| C# | `ReadOnlySpan<T>` / `Span<T>` | .NET uses a reference and an integer length. `TryCopyTo` checks destination capacity first and supports overlap. Nex does the size check explicitly for short-output errors and uses a single receiver for overlap. [.NET ReadOnlySpan](https://github.com/dotnet/runtime/blob/main/src/libraries/System.Private.CoreLib/src/System/ReadOnlySpan.cs) · [.NET Span](https://github.com/dotnet/runtime/blob/main/src/libraries/System.Private.CoreLib/src/System/Span.cs#L294-L331) |

## Measurements

The [C++ stand-in](../../../../bench/view/view_bench.cpp) used two dynamic `std::span` types. Both measured 16 bytes. An optional read span measured 24 bytes. Make no ABI promise for `Option<View<T>>`. A compiler should be able to eliminate the intermediate descriptor when the caller immediately handles absence.

**Decoder.** Manual checks measured 2.68 ns per packet and the `get` / `prefix` model 2.75 ns. After normalizing labels the two compiled function bodies were identical. Both checked for the header, compared the count with remaining bytes and returned an address into the caller's packet. Treat the timing difference as noise. Both passed all 65,792 combinations of 256 header values and input lengths from 0 through 256, checking status and successful pointer identity and length.

**Writes.** Median nanoseconds per byte. The first three cases copy between distinct allocations. The last shifts the same allocation left by one and processes one fewer byte.

| Operation | 64 B | 4 KiB | 1 MiB |
|---|---:|---:|---:|
| Index the spans directly | 0.767 | 0.748 | 0.783 |
| Loop with saved pointers and length | 0.122 | 0.0109 | 0.0266 |
| Exact `copy_from` using `memcpy` | 0.096 | 0.0104 | 0.0271 |
| Overlapping `copy_within` using `memmove` | 0.114 | 0.0109 | 0.0177 |

Clang repeatedly loaded the descriptors in the first loop. It vectorized the second. On larger inputs the second loop and bulk copy were close. The lesson for Nex is to keep the address and length available as loop invariants where valid and give bulk copies a direct implementation. The compiler must prove non-overlap before using a non-overlapping primitive. Never infer it solely from a C function signature.

**Reproduction.** Windows x64, Clang 23.1.7, `-std=c++23 -O3 -march=x86-64-v3 -DNDEBUG`. Six unpinned launches alternating normal and reverse order, 25 samples per case per launch, median of launch medians. Compile with `-S` to compare decoder bodies and `-Rpass=loop-vectorize -Rpass-missed=loop-vectorize` to inspect loops. The timing uses a valid 128-byte payload in 256 bytes of storage and warmed copy buffers. These measurements exercise C++ stand-ins. They do not measure generated Nex or compare the speed of the six languages.

## Left out

`suffix`, `window`, `first`, `last` and `is_empty` repeat `v[a..]`, `slice`, `get` and `len`. `as_view` is an annotation, `let s: View<u8> = w`. `try_copy_from` is a length test before `copy_from`. There is no checked writable range: test the bounds, then write `w[a..b]`. `reverse` and rotation wait for a use. Search, ordering and sorting wait for algorithms with their own contracts. An earlier draft proposed:

| Deferred operation | Contract |
|---|---|
| `fn find(value: T) -> Option<usize>` | Needs a constraint that permits `==`, which the collections design calls `Key` |
| `fn equals(other: View<T>) -> bool` | The same constraint |
| `fn lower_bound(value: T) -> usize` | `T` is Ordered |
| `edit fn sort()` on `ViewMut` | `T` is Ordered. In place, unstable |

### Splitting, later

`split_at(mid)` lends `[0, mid)` and `[mid, len)` together, both writable from a `ViewMut` and both readable from a `View`. It traps unless `mid <= len`, and the parent stays protected until both parts are done. It waits for a way to return two borrowed results. Until then two writable parts cannot exist at once, not even as two arguments of one call (NX0204).

## Open

- A returned view comes from one parameter. "Either of these two" cannot be written.
- A view cannot be an element of a collection or a generic type argument.

## Delivery

### Slice 12 acceptance tests

| Case | Required result |
|---|---|
| Zero, exact, reversed, oversized and maximum `usize` bounds | Distinguish an empty success from absence. Invalid bracket access traps. No intermediate wrap |
| Cross-module decoder | Check source address plus one, output length and zero allocations on every path. Inspect generated code for payload copies independently. Reject clearing the owner before last use through an option, result or copied view |
| Exclusive access | Accept repeated [edit calls](../../../../tests/conformance/pass/viewmut_reborrow.nex) and an [immediate writable part](../../../../tests/conformance/pass/viewmut_part_as_edit_argument.nex). Reject [owner reads](../../../../tests/conformance/fail/viewmut_blocks_read.nex), [moving the caller's view](../../../../tests/conformance/fail/return_edit_viewmut.nex) and [binding an exclusive subrange](../../../../tests/conformance/fail/viewmut_part_bound.nex) |
| Write safety | Check exact fit, a one-byte-short destination with canaries, zero-length writes and every valid overlapping direction. Compare with a snapshot of the original bytes. Invalid bounds must trap before the first write |
| Resource elements | Swap two owners, swap an index with itself, then replace and destroy. Check each release once. Reject bulk duplication of a file and an escaping view stored through a writable range |
| Optimization | Preserve both checks in `data[8..16][2]` when needed. At length 11, `data[10]` would succeed but the original range must trap. Check the decoder and copy loops in debug and release |

## Sources

The borrowing rules, the evaluation order and the test order come from the Codex design `nex-views.md`, written against commit `24a18c4`. Its companion benchmarks compare hand-written LLVM IR with Rust and C++. They test code generation choices, not these rules, and no Nex compiler took part.
