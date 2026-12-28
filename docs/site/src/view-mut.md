---
title: ViewMut<T>
module: Views
status: partly
summary: An exclusive, writable range of elements that another value owns.
order: 20
---
`ViewMut<T>` borrows a contiguous run of initialized elements and grants exclusive access to them. It owns nothing and cannot change the length. Use it for a parameter whose elements a function changes in place, as `edit dst: ViewMut<T>`. Use [`View<T>`](view.html) to read, and take the owner to grow or clear.

A `ViewMut<T>` is not `Copy`. `let w2 = w` moves it. Passing it to an `edit` parameter lends it for that call and `w` stays usable.

Today `nex check` knows `len`, element reads and writes, and ranges used immediately or as `edit` arguments. It does not know `get` or any method that writes many elements.

## Forming a ViewMut

A `ViewMut<T>` comes only from a mutable place: a `var` binding, an `edit` or `take` parameter, or a field or element of one. Forming one from a `let` or `const` binding, a `read` parameter, a call result, a literal, a `View<T>` or a `str` is rejected (NX0207).

```nex check
fn clear_first(edit packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
    w[0] = 0
}
```

A `ViewMut<T>` parameter without `edit` is rejected at the signature (NX0208). The binding cannot be reassigned. ADR 0021 decides that the call also writes `edit`, as in `fill(edit w)`; that is not built, and today a call writes no marker.

## Exclusivity

- While a `ViewMut` is live, reading its owner is rejected (NX0209). An `edit` or `take` use is NX0201.
- It is live from creation to last use. A read of the owner after that is accepted.
- Two arguments of one call with one root, where one is `edit`, are rejected (NX0204).
- The checker does not prove that two index ranges are disjoint. `w[..4]` and `w[4..8]` in one edit call conflict.

```nex fails=NX0209
fn peek(p: Buffer<u8>) { }

fn f(edit packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
    peek(packet)
    w[0] = 1
}
```

## Parts of a ViewMut

A range of a `ViewMut` is a part of it. Today a part can only be an `edit` argument, or the base of an immediate element read, element write or `len`. Binding it or returning it is rejected (NX0207), by ADR 0017.

Named and returned writable parts are proposed in the views design and need a new ruling: `let part = w[a..b]`, `let whole = w[..]`, and `return p[4..]` from a function declared `-> ViewMut<u8> from p`. While such a part lives, the parent could be neither read nor written.

```nex fails=NX0207
fn f(edit w: ViewMut<u8>) {
    let t = w[1..]
}
```

## Returning a ViewMut

A `ViewMut` result needs an `edit` origin (NX0206). A `ViewMut` formed from an owner, at the `return` or bound to a local first, may be returned. Returning an `edit` `ViewMut` parameter itself is rejected (NX0211): the caller never holds two usable exclusive views of one owner.

```nex check
fn leading(edit packet: Buffer<u8>) -> ViewMut<u8> {
    let w: ViewMut<u8> = packet
    return w
}
```

## Reading through a ViewMut

ADR 0021 decides that a `ViewMut<T>` can be lent as a `View<T>`: while that window, or anything from it, is in use, the `ViewMut` can be read and not written. The window never turns back into a `ViewMut`. `nex check` rejects this today (NX0401). The views design gets `get`, `prefix` and `slice` on a `ViewMut` this way, so their results are shared.

```nex fails=NX0401
fn send(v: View<u8>) { }

fn show(edit out: ViewMut<u8>) {
    send(out)
}
```

## Cost and guarantees

No write on this page allocates or can fail to allocate. The views proposal targets a two-word representation, address and count. Safe reborrows add nothing at run time. Nothing is measured for Nex, because none of these methods is compiled yet.

A `ViewMut` whose elements are views, such as `ViewMut<View<u8>>`, has extra store rules: after a call, each such `edit` argument is taken to hold what the other arguments lend. A view of a local stored that way is rejected (NX0202). A bulk write such as `copy_from` must follow the same rules.

## len {status=checks group="Reading"}
```sig
len: usize
```
The number of elements in the view.

It is read-only and written without parentheses. It is a plain value, so it holds no loan. A write cannot change it. In a call, `len` read by an earlier or later argument is accepted alongside the `edit` of the same view, because exclusive access begins after all arguments are evaluated.

### Returns
The element count.

### Cost
Constant time.

### Example
```nex check
fn zero_all(edit w: ViewMut<u8>) {
    for i in 0..w.len {
        w[i] = 0
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.len()` | `s.size()` | Nex spells it as a member with no call |

## w[i] {status=checks group="Reading"}
```sig
w[i] -> T
```
Reads the element at zero-based index `i`.

The index is a `usize` (NX0406 otherwise). A `Copy` element is copied out and holds no loan. Moving a non-`Copy` element out is rejected (NX0211). ADR 0021 decides that `let p = w[i]` borrows such an element; that is not built.

### Parameters
- `i`: zero-based position.

### Returns
The element.

### Traps
Traps when `i >= len`.

### Cost
Constant time: one bounds check and one read.

### Example
```nex check
fn last_byte(edit w: ViewMut<u8>) -> u8 {
    if w.len == 0 {
        return 0
    }
    return w[w.len - 1]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w[i]` | `s[i]` | Rust panics out of range; C++ has undefined behaviour |

## w[i] = value {status=checks group="Writing"}
```sig
w[i] = value
```
Replaces the element at `i`.

The base, then the index and its bounds check, then the right side, then the write are evaluated in that order, so a bad index traps before the right side runs. The old value is dropped once and the new one stored. The view may be read on the right side, as in `w[0] = w[1]`. A right side that edits or moves the base is rejected (NX0204, NX0203). Compound assignments such as `+=` work on the same place.

### Parameters
- `i`: zero-based position.
- `value`: the new element.

### Traps
Traps when `i >= len`. `+=` and the other compound forms also trap on overflow or a zero divisor.

### Cost
Constant time.

### Example
```nex check
fn bump(edit w: ViewMut<u32>) {
    if w.len < 2 {
        return
    }
    w[0] = w[1]
    w[1] += 1
}
```
A shared view cannot be written:
```nex fails=NX0207
fn f(input: View<u8>) {
    var v: View<u8> = input
    v[0] = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w[i] = value` | `s[i] = value` | C++ does not check the index and allows other writers |

## w[a..b] {status=checks group="Parts"}
```sig
w[a..b] -> ViewMut<T>
```
Lends the exclusive part from `a` up to, but not including, `b`.

A part counts from zero and has the origin of `w`. Today it may only be passed for an `edit` `ViewMut<T>` parameter, or be the base of an immediate element read, write or `len`. Any other use is NX0207. An empty part is valid. The range forms are Prototype.

### Parameters
- `a`: first element included.
- `b`: first element excluded.

### Returns
A `ViewMut<T>` part, under the limits above.

### Traps
Traps unless `a <= b <= len`.

### Cost
Constant time, with no copy. The part holds exclusive access for its use.

### Example
```nex check
fn clear(edit part: ViewMut<u8>) {
    for i in 0..part.len {
        part[i] = 0
    }
}

fn clear_header(edit w: ViewMut<u8>) {
    if w.len >= 4 {
        clear(w[0..4])
    }
}
```
Two parts of one view conflict even when they do not overlap:
```nex fails=NX0204
fn both(edit a: ViewMut<u8>, edit b: ViewMut<u8>) { }

fn f(edit w: ViewMut<u8>) {
    both(w[0..1], w[1..2])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut w[a..b]` | `s.subspan(a, b - a)` | Rust allows binding the part; a C++ span is not exclusive |

## w[a..] {status=checks group="Parts"}
```sig
w[a..] -> ViewMut<T>
```
Lends the exclusive part from `a` to the end.

It equals `w[a..len]` and has the same limits as `w[a..b]`. `w[len..]` is empty.

### Parameters
- `a`: first element included.

### Returns
A `ViewMut<T>` part of `len - a` elements.

### Traps
Traps when `a > len`.

### Cost
Constant time.

### Example
```nex check
fn fill(edit w: ViewMut<u8>) { }

fn after_header(edit w: ViewMut<u8>) {
    if w.len > 0 {
        fill(w[1..])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut w[a..]` | `s.subspan(a)` | C++ leaves `a > size()` undefined |

## w[..b] {status=checks group="Parts"}
```sig
w[..b] -> ViewMut<T>
```
Lends the exclusive part of the first `b` elements.

It equals `w[0..b]` and has the same limits.

### Parameters
- `b`: first element excluded.

### Returns
A `ViewMut<T>` part of `b` elements.

### Traps
Traps when `b > len`.

### Cost
Constant time.

### Example
```nex check
fn stamp(edit part: ViewMut<u8>) {
    part[0] = 78
}

fn header(edit w: ViewMut<u8>) {
    if w.len >= 2 {
        stamp(w[..2])
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut w[..b]` | `s.first(b)` | C++ does not check `b` |

## w[..] {status=checks group="Parts"}
```sig
w[..] -> ViewMut<T>
```
Lends the whole view as a part.

Today it has the limits of any part: an `edit` argument or an immediate access. Binding `let whole = w[..]` is proposed and would suspend `w` while `whole` lives.

### Returns
A `ViewMut<T>` part with all `len` elements.

### Cost
Constant time.

### Example
```nex check
fn zero(edit w: ViewMut<u8>) { }

fn f(edit w: ViewMut<u8>) {
    zero(w[..])
    zero(w)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut w[..]` | `s` | Nex makes the reborrow explicit for parts |

## w[^n] {status=checks group="Reading"}
```sig
w[^n]
```
Addresses the element `n` places before the end, for reading or writing.

`^1` is the last element. `^0` is the end boundary and does not index an element. `^` also works in range bounds. From-end bounds are labelled Prototype in the grammar and ADR 0021 keeps them.

### Parameters
- `n`: distance from the end.

### Returns
The element, or the place that an assignment writes.

### Traps
Traps when the position is outside the view.

### Cost
Constant time.

### Example
```nex check
fn terminate(edit w: ViewMut<u8>) {
    if w.len > 0 {
        w[^1] = 0
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w[w.len() - n]` | `s[s.size() - n]` | No from-end syntax in either |

## get {status=proposed group="Reading"}
```sig
fn get(i: usize) -> Option<T>
```
Would copy the element at `i`, or return `.none` when out of range.

The views design gives a `ViewMut` the read methods by lending a shared view. `T` must be `Copy`. `nex check` rejects the call today.

### Parameters
- `i`: zero-based position.

### Returns
`.some(element)` or `.none`.

### Cost
O(1). Holds no loan after the call.

### Example
```nex fails=NX0301
fn f(edit w: ViewMut<u8>) {
    let x = w.get(0)
}
```
Today, test `w.len` and index.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.get(i).copied()` | `i < s.size() ? std::optional(s[i]) : std::nullopt` | Nex does not build this on `ViewMut` yet |

## prefix {status=proposed group="Parts"}
```sig
fn prefix(n: usize) -> Option<View<T>> from self
```
Would borrow the first `n` elements as a shared view, or return `.none`.

On a `ViewMut` the result is always shared. `prefix(0)` succeeds. While the result is live, `w` cannot be written. `nex check` does not know this method.

### Parameters
- `n`: number of elements wanted.

### Returns
`.some` view when `n <= len`, otherwise `.none`.

### Cost
O(1), with no copy. Holds a shared loan.

### Example
```nex
fn head_len(edit w: ViewMut<u8>) -> usize {
    return match w.prefix(4) {
        .some(head) => head.len,
        .none       => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.get(..n)` | `s.first(n)` after a size check | The Nex result is read-only |

## slice {status=proposed group="Parts"}
```sig
fn slice(start: usize, end: usize) -> Option<View<T>> from self
```
Would borrow `[start, end)` as a shared view, or return `.none`.

It succeeds when `start <= end <= len`; `slice(len, len)` is empty. There is no checked writable range: test the bounds, then write `w[a..b]`.

### Parameters
- `start`: first element included.
- `end`: first element excluded.

### Returns
`.some` view or `.none`.

### Cost
O(1). Holds a shared loan.

### Example
```nex
fn field_len(edit w: ViewMut<u8>) -> usize {
    return match w.slice(2, 4) {
        .some(f) => f.len,
        .none    => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.get(start..end)` | `s.subspan(start, end - start)` after checks | The Nex result is read-only |

## fill {status=proposed group="Writing"}
```sig
edit fn fill(value: T)
```
Would write `value` into every element.

`T` must be `Copy`. `value` is evaluated once. An empty view is valid. An exclusive local may call it even if its binding is `let`, because only elements change. It is proposed for slice 12 and not in the compiler.

### Parameters
- `value`: the element to store.

### Cost
O(len), with no allocation.

### Example
```nex
fn wipe(edit w: ViewMut<u8>) {
    w.fill(0)
}
```
Holding a view across it would be rejected:
```nex
let head = bytes.prefix(4)
bytes.fill(0)                 // rejected if head is used below
inspect_optional(head)
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.fill(value)` | `std::ranges::fill(s, value)` | Same work |

## swap {status=proposed group="Writing"}
```sig
edit fn swap(i: usize, j: usize)
```
Would exchange the elements at `i` and `j`.

Both indexes are checked before anything moves. Equal valid indexes do nothing. Owners are exchanged without cloning or dropping, so `T` need not be `Copy`. In `w.swap(0, w.len - 1)`, `len` is read before the edit begins.

### Parameters
- `i`: first position.
- `j`: second position.

### Traps
Traps when either index is `>= len`, before any element changes. On an empty view, `w.len - 1` traps first on underflow.

### Cost
O(1) elements, with no allocation.

### Example
```nex
fn rotate_ends(edit w: ViewMut<u32>) {
    if w.len >= 2 {
        w.swap(0, w.len - 1)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.swap(i, j)` | `std::ranges::swap(s[i], s[j])` | C++ does not check the indexes |

## copy_from {status=proposed group="Writing"}
```sig
edit fn copy_from(src: View<T>)
```
Would copy all of `src` over the whole of this view.

`T` must be `Copy`. The lengths must be equal and the two loans must not overlap. A length mismatch traps before any write. To copy less, narrow the destination with a range first. For two regions of one allocation, use `copy_within`: `bytes[..4].copy_from(bytes[4..8])` is rejected because both arguments have one root.

### Parameters
- `src`: the elements to copy. Same length as the view.

### Traps
Traps when `src.len != len`.

### Cost
O(len), with no allocation.

### Example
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
A short destination stays untouched and a longer one keeps its tail.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.copy_from_slice(src)` | `std::ranges::copy(src, s.begin())` | Rust panics on a length mismatch; C++ does not check the destination |

## copy_within {status=proposed group="Writing"}
```sig
edit fn copy_within(start: usize, end: usize, dest: usize)
```
Would copy the elements `[start, end)` to the range that begins at `dest`.

`T` must be `Copy`. The source and destination may overlap in either direction, and the original source values are what arrive. Source elements outside the destination are unchanged. The checks are `start <= end <= len`, `dest <= len` and `end - start <= len - dest`. An empty copy to `len` is valid.

### Parameters
- `start`: first source element.
- `end`: end of the source, not included.
- `dest`: first destination element.

### Traps
Traps before any write when a check fails.

### Cost
O(end - start), with no allocation.

### Example
```nex
fn compact(edit bytes: ViewMut<u8>, consumed: usize) -> Option<usize> {
    if consumed > bytes.len {
        return .none
    }
    bytes.copy_within(consumed, bytes.len, 0)
    return .some(bytes.len - consumed)
}
```
For `[10, 20, 30, 40]` and `consumed = 1` the result is `.some(3)` and the storage holds `[20, 30, 40, 40]`.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.copy_within(start..end, dest)` | `std::memmove(s.data() + dest, s.data() + start, n * sizeof(T))` | `memmove` needs trivially copyable elements and checks nothing |

## sort {status=later group="Deferred"}
```sig
edit fn sort()
```
Would sort the elements in place.

It comes from an earlier draft, needs `T: Ordered`, and is described as in place and unstable. It waits for algorithms with their own contracts.

### Cost
Not specified.

### Example
```nex
fn order(edit w: ViewMut<u32>) {
    w.sort()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.sort_unstable()` | `std::ranges::sort(s)` | Nex has no sort yet |

## split_at {status=later group="Deferred"}
```sig
edit fn split_at(mid: usize)
```
Would lend `[0, mid)` and `[mid, len)` as two writable parts at once.

Nex cannot yet express or check two borrowed results, so the result type is not written. It would trap unless `mid <= len`, and the parent would stay protected until both parts are done. Until then two writable parts cannot exist at once, not even as two arguments of one call (NX0204).

### Parameters
- `mid`: the split position.

### Traps
Would trap when `mid > len`.

### Cost
Not specified.

### Example
```nex fails=NX0204
fn mix(edit a: ViewMut<u8>, edit b: ViewMut<u8>) { }

fn f(edit w: ViewMut<u8>) {
    mix(w[..1], w[1..])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `w.split_at_mut(mid)` | `s.first(mid)` and `s.subspan(mid)` | C++ spans do not check exclusivity |
