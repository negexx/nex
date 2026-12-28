---
title: View<T>
module: Views
status: partly
summary: A shared, read-only range of elements that another value owns.
order: 10
---
`View<T>` describes a contiguous run of initialized elements. It records a start and a length and owns nothing. An array, a `Buffer<T>` (named `Vec<T>` by ADR 0034, though `nex check` still says `Buffer`), another view or static data holds the elements.

Take a `View<T>` in a parameter when a function only reads a sequence. The same function then works on stack arrays, growable buffers and literals. Take [`ViewMut<T>`](view-mut.html) to change elements in place. Take the owner to change how many elements exist.

A `View<T>` is `Copy` even when `T` is not. A copy is a second view of the same elements with the same origin. Forming a view takes constant time, copies no element and needs no heap.

Today `nex check` knows `len`, `get`, indexing and the range forms. The other members on this page are proposed or deferred and it rejects them.

## Forming a view

| Written | Result | Origin |
|---|---|---|
| An array or `Buffer<T>` passed for a `View<T>` parameter, returned as `View<T>`, or bound with `let v: View<T> = owner` | A view of the whole owner | The owner |
| `owner[a..b]`, `owner[a..]`, `owner[..b]`, `owner[..]` | A subview | The owner |
| A range form on a view | A subview | The origin of that view |
| `let w = view`, or passing a view on | Another view | The origin of that view |
| A call whose result holds a view | What the callee returns | The callee's declared or inferred origin |
| A string literal, an array literal of literals, or a named constant | A view of static data | None |

The implicit conversion from an owner or a literal happens only for a `read` `View<T>` argument, a returned value, and the initializer of a `let` or `var`. An assignment, `_ =`, a `take` parameter, a field, a payload, an array element and a `const` do not convert. Using an owner or array literal there, where a view is expected, is rejected (NX0401).

A string literal is a `str`, not a `View<u8>`. Use `bytes()` to view its bytes.

## Borrowing rules

- A view is live while some path forward reaches a use of it, or of a value derived from it. The borrow ends at the last use, not at the end of the scope.
- While a view is live, an `edit` or `take` use of its whole owner is rejected (NX0201). Reading the owner is allowed.
- The owner is the root binding. A view of `pair.first` also blocks an edit of `pair.second`. ADR 0021 decides that different named fields stop conflicting; that is not built.
- A view must not outlive its owner (NX0202). Locals, `take` parameters and temporaries end inside the function. `read` and `edit` parameters and static data outlive the call.
- A value copied out of a view, such as an element or `len`, holds no loan.
- A `var` view binding may be rebound. Its elements can never be written, and no `ViewMut<T>` can be formed from it (NX0207).

```nex fails=NX0201
fn reuse(edit packet: Buffer<u8>) -> usize {
    let bytes: View<u8> = packet
    packet.clear()
    return bytes.len
}
```

## Returning a view

A function result that holds a view borrows from one parameter. With exactly one parameter that visibly holds data (a view, array, `Buffer`, `String` or the receiver), the origin is inferred. With two or more, the signature needs `from name`, or it is rejected (NX0206). Each `return` must give a view of that origin or of static data (NX0205, NX0202). "Either of these two parameters" cannot be written.

```nex
fn skip_header(input: View<u8>, scratch: View<u8>) -> View<u8> from input {
    if input.len == 0 {
        return []
    }
    return input[1..]
}
```

## Where a view cannot go

- No struct field, enum payload, array element or `Buffer` element holds a view (NX0208).
- A `View<T>` parameter cannot be `edit` or `take` (NX0208).
- A user generic cannot be instantiated with a view type (NX0602).
- The error type of `throws` or of a `Result` holds no view (NX0208).

A view of views, such as `View<str>`, is accepted as a parameter, result or binding.

## Comparing and iterating

`==` and `!=` do not apply to views (NX0404), and neither do the ordering operators. ADR 0021 decides a `for x in items` loop, which is not built. Today, loop over `0..v.len` and index.

```nex
fn sum(v: View<u8>) -> usize {
    var total: usize = 0
    for i in 0..v.len {
        total += usize(v[i])
    }
    return total
}
```

## Choosing between types

| You want to | Parameter | Permission |
|---|---|---|
| Read existing elements | `View<T>` | Shared; other readers may use the elements |
| Change elements in place | `edit dst: ViewMut<T>` | Exclusive access to existing elements |
| Change how many elements exist | `edit out: Buffer<T>` | Grow, clear or replace the owner |
| Read UTF-8 text | `str` | Shared, always valid UTF-8 |

## Representation and cost

The views proposal targets two machine words, an address and a count, which is 16 bytes on x64. This is a target, not a committed ABI. Indexing and ranges check bounds. A check may be removed only when the compiler proves it safe. No Nex code generator exists, so nothing here is measured for Nex.

## len {status=checks group="Reading"}
```sig
len: usize
```
The number of elements in the view.

`len` is a read-only member written without parentheses. It is a plain `usize`, so reading it keeps no loan after the read. A subview reports its own length, not the owner's. An empty view has length 0.

### Returns
The element count.

### Cost
Constant time, with no allocation.

### Example
```nex check
fn packet_size(edit packet: Buffer<u8>) -> usize {
    let bytes: View<u8> = packet
    let n = bytes.len
    packet.clear()
    return n
}
```
The `clear` is accepted because `n` borrows nothing.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.len()` | `s.size()` | Nex spells it as a member with no call |

## v[i] {status=checks group="Reading"}
```sig
v[i] -> T
```
Reads the element at zero-based index `i` and traps when `i` is out of range.

The index must be a `usize`; a `u8` index is rejected (NX0406). The result is the element, copied when `T` is `Copy`. Moving a non-`Copy` element out is rejected (NX0211). The view is evaluated, then the index, then the bounds check, then the element is read. A write through a `View<T>` is rejected (NX0207).

ADR 0021 decides that `let p = items[i]` borrows a non-`Copy` element. That is not built.

### Parameters
- `i`: zero-based position, a `usize`.

### Returns
The element at `i`.

### Traps
Traps when `i >= len`. The length of a view is not known while checking, so a constant index is not rejected either.

### Cost
Constant time: one bounds check and one read.

### Example
```nex check
fn kind(packet: View<u8>) -> u8 {
    if packet.len == 0 {
        return 0
    }
    return packet[0]
}
```
An element cannot be written through a shared view:
```nex fails=NX0207
fn mark(v: View<u8>) {
    var w: View<u8> = v
    w[0] = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v[i]` | `s[i]` | Rust panics out of range; C++ has undefined behaviour; Nex traps |

## v[^n] {status=checks group="Reading"}
```sig
v[^n] -> T
```
Reads the element `n` places before the end.

`^n` counts from the length of the view, so `^1` is the last element. `^0` is the end boundary and cannot index an element. The `^` form also works as a range bound. The grammar labels from-end bounds Prototype, ADR 0021 keeps `^n`, and `nex check` accepts it.

### Parameters
- `n`: distance from the end, a `usize`.

### Returns
The element at position `len - n`.

### Traps
Traps when the position is outside the view, which includes `^0` and `n > len`.

### Cost
Constant time.

### Example
```nex check
fn checksum_byte(frame: View<u8>) -> u8 {
    if frame.len == 0 {
        return 0
    }
    return frame[^1]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v[v.len() - n]` | `s[s.size() - n]` | Neither has from-end syntax; both subtract by hand |

## v[a..b] {status=checks group="Subviews"}
```sig
v[a..b] -> View<T>
```
Borrows the elements from `a` up to, but not including, `b`.

The result has the same origin as `v`, not `v` itself, so a subview keeps the owner borrowed after the view it was cut from is dead. Its indexes start at zero. `v` is evaluated, then `a`, then `b`, then the range check. `a == b` gives an empty view, which still carries its origin and so still blocks edits of the owner while it is live. Range forms are Prototype.

### Parameters
- `a`: first element included, a `usize`.
- `b`: first element excluded, a `usize`.

### Returns
A shared view of `b - a` elements.

### Traps
Traps unless `a <= b <= len`. Nothing clamps.

### Cost
Constant time. Copies no element. Holds a shared loan on the owner until the last use.

### Example
```nex check
fn payload(packet: View<u8>) -> View<u8> {
    if packet.len < 4 {
        return []
    }
    return packet[2..4]
}
```
A subview of a local array cannot leave the function:
```nex fails=NX0202
fn head() -> View<u8> {
    let local: [u8; 3] = [1, 2, 3]
    return local[0..2]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[a..b]` | `s.subspan(a, b - a)` | C++ takes an offset and a count and does not check them |

## v[a..] {status=checks group="Subviews"}
```sig
v[a..] -> View<T>
```
Borrows everything from index `a` to the end.

It is the same as `v[a..len]`. `v[len..]` is a valid empty view.

### Parameters
- `a`: first element included, a `usize`.

### Returns
A shared view of `len - a` elements with the origin of `v`.

### Traps
Traps when `a > len`.

### Cost
Constant time, with no copy. Holds a shared loan.

### Example
```nex check
fn body(input: View<u8>) -> View<u8> {
    if input.len == 0 {
        return []
    }
    return input[1..]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[a..]` | `s.subspan(a)` | C++ leaves `a > size()` undefined |

## v[..b] {status=checks group="Subviews"}
```sig
v[..b] -> View<T>
```
Borrows the first `b` elements.

It is the same as `v[0..b]`. `v[..0]` is empty and `v[..len]` covers everything.

### Parameters
- `b`: first element excluded, a `usize`.

### Returns
A shared view of `b` elements with the origin of `v`.

### Traps
Traps when `b > len`. Use [`prefix`](#prefix) for untrusted lengths once it exists.

### Cost
Constant time, with no copy. Holds a shared loan.

### Example
```nex check
fn magic(input: View<u8>) -> View<u8> {
    if input.len < 2 {
        return []
    }
    return input[..2]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[..b]` | `s.first(b)` | C++ leaves `b > size()` undefined |

## v[..] {status=checks group="Subviews"}
```sig
v[..] -> View<T>
```
Borrows every element as a new view.

The result has the length and origin of `v`. On an array or `Buffer` it is the explicit way to form a view without a type annotation.

### Returns
A shared view of all `len` elements.

### Cost
Constant time, with no copy. Holds a shared loan.

### Example
```nex check
fn total_len() -> usize {
    let data: [u32; 3] = [1, 2, 3]
    let all = data[..]
    return all.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[..]` | `std::span(c)` | The C++ span tracks no lifetime |

## get {status=checks group="Reading"}
```sig
fn get(i: usize) -> Option<T>
```
Copies the element at `i`, or returns `.none` when `i` is past the end.

`get` never traps. It needs `T: Copy`, because it returns the element by value; on an array of a non-`Copy` element it is rejected (NX0401). Returning a single borrowed element is not supported. The result is a plain value and keeps no loan on the view.

### Parameters
- `i`: zero-based position.

### Returns
`.some(element)` when `i < len`, otherwise `.none`.

### Cost
Constant time. Copies one element, with no allocation.

### Example
```nex check
fn first_or_zero(input: View<u8>) -> u8 {
    return match input.get(0) {
        .some(b) => b,
        .none    => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.get(i).copied()` | `i < s.size() ? std::optional(s[i]) : std::nullopt` | Rust's `get` returns a reference; Nex returns a copy |

## prefix {status=proposed group="Subviews"}
```sig
fn prefix(n: usize) -> Option<View<T>> from self
```
Borrows the first `n` elements, or returns `.none` when there are fewer.

`prefix(n)` is equivalent to `slice(0, n)`. `prefix(0)` succeeds with an empty view. It never clamps to the available length. It is meant for length-prefixed protocols. For an untrusted offset and count, check `offset <= len` and then call `v[offset..].prefix(count)`: computing `offset + count` first could overflow and trap. `nex check` does not know this method today.

### Parameters
- `n`: number of elements wanted.

### Returns
`.some` view of `n` elements when `n <= len`, otherwise `.none`. The result borrows from the receiver.

### Cost
O(1), with no copy. The successful result holds a shared loan.

### Example
```nex
fn take_frame(input: View<u8>) -> Option<View<u8>> {
    let count = match input.get(0) {
        .some(c) => usize(c),
        .none    => return .none,
    }
    return input[1..].prefix(count)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.get(..n)` | `n <= s.size() ? std::optional(s.first(n)) : std::nullopt` | C++ has no checked form |

## slice {status=proposed group="Subviews"}
```sig
fn slice(start: usize, end: usize) -> Option<View<T>> from self
```
Borrows `[start, end)`, or returns `.none` for bad bounds.

It is the checked form of `v[start..end]`. The second argument is always an end, never a count. `slice(len, len)` succeeds with an empty view. Nothing clamps. `nex check` does not know this method today.

### Parameters
- `start`: first element included.
- `end`: first element excluded.

### Returns
`.some` view when `start <= end <= len`, otherwise `.none`. The result borrows from the receiver.

### Cost
O(1), with no copy. The successful result holds a shared loan.

### Example
```nex
fn field(record: View<u8>, start: usize, end: usize) -> usize {
    return match record.slice(start, end) {
        .some(part) => part.len,
        .none       => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.get(start..end)` | `start <= end && end <= s.size() ? std::optional(s.subspan(start, end - start)) : std::nullopt` | C++ needs the check written out |

## find {status=later group="Deferred"}
```sig
fn find(value: T) -> Option<usize>
```
Would return the position of the first element equal to `value`.

This comes from an earlier draft and is deferred. It needs a constraint that permits `==`, which the collections design calls `Key`. Search order, edge cases and cost are not specified further.

### Parameters
- `value`: the element to look for.

### Returns
The position, or `.none`.

### Cost
Not specified.

### Example
```nex
fn separator(v: View<u8>) -> Option<usize> {
    return v.find(32)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.iter().position(\|x\| *x == value)` | `std::ranges::find(s, value)` | C++ returns an iterator |

## equals {status=later group="Deferred"}
```sig
fn equals(other: View<T>) -> bool
```
Would compare two views element by element.

This is deferred for the same reason as `find`: it needs a constraint that permits `==`. Today `==` on two views is rejected (NX0404).

### Parameters
- `other`: the view to compare with.

### Returns
Whether the views are equal. The exact rule is not specified.

### Cost
Not specified.

### Example
```nex
fn is_magic(v: View<u8>) -> bool {
    return v.equals([78, 88])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a == b` | `std::ranges::equal(a, b)` | Nex has no equality on views today |

## lower_bound {status=later group="Deferred"}
```sig
fn lower_bound(value: T) -> usize
```
Would return the first position in sorted data whose element is not less than `value`.

It is deferred with the other search algorithms and needs `T: Ordered`. Behaviour on unsorted data is not specified.

### Parameters
- `value`: the value to place.

### Returns
A position from 0 to `len`.

### Cost
Not specified.

### Example
```nex
fn place(sorted: View<u32>, id: u32) -> usize {
    return sorted.lower_bound(id)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.partition_point(\|x\| *x < value)` | `std::ranges::lower_bound(s, value)` | C++ returns an iterator |

## split_at {status=later group="Deferred"}
```sig
fn split_at(mid: usize)
```
Would lend `[0, mid)` and `[mid, len)` together.

It waits for a way to return two borrowed results, so the result type is not written yet. It would trap unless `mid <= len`, and the parent would stay protected until both parts are done. On a shared view you can already write the two ranges.

### Parameters
- `mid`: the split position.

### Returns
Two views. No syntax exists for this yet.

### Traps
Would trap when `mid > len`.

### Cost
Not specified.

### Example
```nex check
fn halves(v: View<u8>) -> usize {
    let mid = v.len / 2
    let left = v[..mid]
    let right = v[mid..]
    return left.len * right.len
}
```
This is the form that works today.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.split_at(mid)` | `s.first(mid)` and `s.subspan(mid)` | Rust returns both halves at once |
