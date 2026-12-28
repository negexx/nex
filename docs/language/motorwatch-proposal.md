# Shorter Nex programs with Motorwatch

**Design proposal · Release undecided.** The two language changes below stand on their own. The library ideas are separate candidates. The [current reference](reference.md) and [Motorwatch sources](https://github.com/negexx/nex/blob/765a180/examples/motorwatch/src/main.nex) still describe the existing syntax.

## What the two changes buy

```nex
fn main() throws(DecodeError) {
    let packet = [3, 72, 81, 80, 1, 99]
    var report = Report {}
    scan(packet, report)?
    report.display()
}

fn scan<T: Sink>(packet: View<u8>, edit sink: T) throws(DecodeError) {
    for reading in payload(packet)? {
        sink.record(reading)
    }
}
```

The packet owns six inline bytes. The decoder borrows three readings. The report sees 72, 81 and 80 in that order, so its peak is 81 °C and its alert count is two. The next frame, `[1, 99]`, stays outside the loop.

## 1. Infer the element type from local uses

The [feature catalogue](features.md#collections-and-views) already calls for fixed array inference. The new decision is how far the checker looks for the element type when the initializer contains only integer literals.

- Count the elements at the declaration. For this example the initial type is a fixed array of six elements with one unknown element type.
- Collect type requirements within the enclosing function, including later uses of the same local. A parameter of type `View<u8>` requires an array with element type `u8`. Resolve the binding to `[u8; 6]` and form a shared view at the call. The binding remains an owner.
- Require one consistent type across uses, regardless of statement order or branch. Check that every literal fits that type. Never choose a width from the largest value or silently narrow an existing typed array.
- Preserve explicit annotations and existing rules for bare numeric bindings, public signatures and untyped empty arrays. An unconstrained integer array needs an annotation. The initial proposal covers ordinary nonempty local array literals without spreads.

| Case | Expected outcome |
|---|---|
| `let a = [1, 2]` used as `View<u8>` | `[u8; 2]` |
| The same initializer used only as `View<u16>` | `[u16; 2]` |
| `let a = [256]` used as `View<u8>` | Point to `256` and show the use requiring `u8` |
| One binding passed to both `View<u8>` and `View<u16>` | Report the conflicting uses. Swapping them must still fail |
| `let a = [1, 2]` used only for `a.len` | Ask for an element type |
| `let a = []` without context | Keep the existing inference error |

This needs checker work in slice 5. The parser already accepts the shorter declaration. Editors should show the inferred array type on hover, since changing a distant use can change its width.

## 2. Loop directly over contiguous data

Proposed grammar change to [statements](reference.md#statements)

```ebnf
for_stmt = "for" ( IDENT | "_" ) "in" expr [ ".." expr ] block
```

Keep both range bounds mandatory when `..` appears. After `in`, the existing restriction on struct literals in a loop head applies to either form.

- Evaluate the source once. In `payload(packet)?`, propagate failure before entering the loop. A heartbeat runs zero iterations.
- Start with `[T; n]`, `View<T>` and `Buffer<T>` where `T: Copy`. Read elements in increasing index order. Each iteration binds an immutable value. The loop borrows the storage and copies one element at a time. It never consumes the collection or builds a second collection.
- Keep that shared borrow through iteration. Reject clearing, growing or moving the owner inside the loop. Allow reuse afterward if no other borrow remains. A loop over a temporary owner keeps that owner alive through the loop. A returned view still has to satisfy the existing origin rules.
- Reject unsupported sources and non-copyable elements during type checking. Keep indexed ranges for paired arrays and mutable output. Defer user-defined iterators, consuming loops, implicit references and mutable element bindings.

Test an empty view, a one-byte zero reading, a truncated frame, a decoder called exactly once, a rejected `buffer.clear()` inside the loop, and a successful clear afterward. Preserve existing range loops and diagnostics for incomplete ranges. This spans parsing, typing, control flow, borrowing and cleanup.

## Keep construction, calls and views distinct

**Construction.** Prefer `Report {}` when every field has a declared default. A required field must still be supplied. A separate generic default operation becomes useful when an algorithm needs to construct an unknown `T`.

**Calls.** Keep `scan(packet, report)?` under [ADR 0003](../decisions/0003-language-surface.md). The cost is that a reader cannot identify the mutated argument from the call alone. Test whether editors showing the `edit` and `take` modes at calls is enough before adding a mandatory marker.

**Views.** Keep `View<u8>`. It describes a borrowed span of bytes, just as Rust's `&[u8]` does here. A fixed array owns its elements. Passing it to this parameter borrows those elements. A shorter type spelling would have no effect on copying.

## Library candidates

The [library design priorities](library-priorities.md) cover the proposed contracts, their dependencies and the next step from an embedded packet to file replay.

### Decode a complete frame

```nex
pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    let count = input.get(0).ok_or(DecodeError.missing_length)?
    return input[1..].prefix(usize(count)).ok_or(DecodeError.truncated)?
}
```

Only `get(0)` already has a [documented signature](reference.md#described-signatures) among these three helpers. Add `Option<T>.ok_or(error)` to turn absence into a typed failure. Add `View<T>.prefix(n)` to return an optional subview from the receiver. It succeeds for zero and the exact length and returns `.none` for an oversized request. The first successful read makes `input[1..]` safe. No unchecked addition is needed.

Rust combines the first read and suffix with [`split_first`](https://doc.rust-lang.org/std/primitive.slice.html#method.split_first) and converts absence with [`ok_or`](https://doc.rust-lang.org/std/option/enum.Option.html#method.ok_or). Copying that spelling requires a way to return and destructure a pair containing a borrow. Nex currently lacks tuple destructuring and restricts [returning structs that hold views](reference.md#views-stored-in-structs). The two proposed methods avoid both dependencies.

### Record the maximum

```nex
pub edit fn record(celsius: u8) {
    peak = max(peak, .some(celsius))
    if celsius >= limit_c {
        alerts += 1
    }
}
```

The existing generic `max` needs `Ordered + Copy`. For this version, allow `Option<T>` to be ordered when `T` is ordered, placing `.none` below every `.some`. This is a broader policy than a convenience method. It affects sorting missing values everywhere, just as [Rust's ordering](https://doc.rust-lang.org/std/option/index.html#comparison-operators) does. If that convention is undesirable, keep the explicit match. In either version, a heartbeat leaves the peak absent and a first reading of zero sets it to `.some(0)`.

### Archive one validated frame

```nex
pub fn capture(input: View<u8>, edit history: Buffer<u8>)
    -> View<u8> from input throws(CaptureError) {
    let data = records.payload(input) catch |reason| { throw .invalid(reason) }
    history.try_extend(input[..data.len + 1]) catch { throw .allocation_failed }
    return data
}
```

The existing grammar parses these `catch` blocks. Their [early-exit semantics](reference.md#catch-with-a-fallback-value) still need a decision. A failure maps to the enclosing function's error and exits. Success passes through unchanged. Here `data.len` is at most 255 and decoding already proved that the header and payload fit.

Propose `Buffer<T>.try_extend(values: View<T>) throws(AllocError)` for `T: Copy`. Reserve the whole append before writing. Leave the old contents intact on failure. Reject a live view into the same buffer as the source. Copy the header and first frame once for replay. The returned view continues to borrow only `input`, so moving the history into a queue remains legal.

Verify that malformed input leaves history unchanged, allocation failure preserves existing bytes, and a successful capture of the sample appends exactly `[3, 72, 81, 80]`. The live scan itself needs no archive.

### Optional chart window

The operator can request a number of readings to display. Default to 30, allow 1 through 120 and cap the result at the available history. This illustrative helper leaves an empty history empty.

```nex
fn chart_window(requested: Option<usize>, available: usize) -> usize {
    let count = requested.unwrap_or(30)
    return min(available, clamp(count, 1, 120))
}
```

```rust
fn chart_window(requested: Option<usize>, available: usize) -> usize {
    let count = requested.unwrap_or(30);
    available.min(count.clamp(1, 120))
}
```

### Alternative decoder after destructuring

This version would replace the checked-prefix decoder above if Nex supports returning a pair containing a borrowed view. Copy the first byte and borrow the remaining bytes from the same input.

```nex
pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    let (count, body) = input.split_first().ok_or(DecodeError.missing_length)?
    return body.prefix(usize(count)).ok_or(DecodeError.truncated)?
}
```
