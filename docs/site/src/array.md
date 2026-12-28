---
title: [T; n]
module: Primitive types
status: partly
summary: A fixed number of elements stored inline and owned by the value.
order: 40
---
`[T; n]` holds exactly `n` elements of type `T`, inline. `n` is part of the type and is known while compiling. No allocator is needed, and a large local array can exhaust the stack.

An array owns its elements. It is not `Copy`, so `let b = a` moves it. A function cannot move the whole array out of a `read` or `edit` parameter. To read it from elsewhere, pass it as a [`View<T>`](view.html). To change it in place, pass it as a [`ViewMut<T>`](view-mut.html).

It has the members `len`, `v[i]`, the range forms and `get` of `View<T>`, where `len` is the constant `n`.

## Layout, cleanup and lifetime

The elements are inline in the value. Native layout is private unless a representation is specified, so do not treat an array as a wire format. Elements are cleaned up from the last to the first. A literal under construction cleans up only the parts already built when a later element fails.

A struct or enum cannot contain itself by value through an array (NX0401). An array element cannot be a view (NX0208).

## Borrowing rules

- A view of an array has the array as its origin. A local array ends with its function or block, so its views cannot escape (NX0202).
- While a view is live, an `edit` or `take` use of the array is rejected (NX0201).
- While a `ViewMut` is live, reading the array is rejected (NX0209).
- A view of one element or range borrows the whole root binding, including every other field of a containing struct.

## Constant indexes

An integer literal or a `const` name used as an index or range bound on a fixed array is checked while the program is checked (NX0406). Arithmetic such as `n - 1` is not folded, so `bytes[1 + 1]` is accepted and traps at run time. ADR 0021 decides that such provably bad operations are rejected too; that is not built.

## Choosing

| Need | Use |
|---|---|
| A size known while compiling, no heap | `[T; n]` |
| A size that changes at run time | `Buffer<T>` (named `Vec<T>` by ADR 0034) |
| Read any sequence in a function | `View<T>` |
| Change elements of any sequence | `ViewMut<T>` |

## Equality and iteration

`==` does not apply to arrays (NX0404), and arrays are not `Ordered`. ADR 0021 decides `for x in items`; today, loop over `0..a.len`.

## [a, b, c] {status=checks group="Building"}
```sig
[x0, x1, ...] -> [T; n]
```
Builds an array from a list of elements.

Elements are evaluated from left to right. The type comes from context: `let xs = [1, 2]` with no annotation is rejected (NX0405), and `[]` needs a known element type. A count that does not match the annotation is a type error. A literal made only of literals can also be static data when it converts to a `View<T>`; a literal with a non-literal element is a temporary owner.

### Parameters
- `x0, x1, ...`: the elements, moved or copied into the array.

### Returns
A new array of the listed length.

### Cost
Stores each element once, with no allocation.

### Example
```nex check
fn main() {
    let magic: [u8; 2] = [78, 88]
    print(magic[0])
}
```
```nex fails=NX0405
fn main() {
    let xs = [1, 2]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `[x0, x1]` | `std::array{x0, x1}` | Nex needs a typed context for literal elements |

## [..a, b] {status=checks group="Building"}
```sig
[..a, x, ..c] -> [T; n]
```
Copies the elements of fixed arrays into a new array.

A spread takes a fixed array and adds its length. It is evaluated in its place among the elements. Spreading anything else, or elements that are not `Copy`, is rejected (NX0401). The source stays usable. The source is lent to the literal until the elements are copied, so editing it later in the same literal is rejected (NX0204). Spreads are Prototype.

### Parameters
- `a`: a fixed array of `Copy` elements.

### Returns
A new array whose length is the sum of the parts.

### Cost
Copies every spread element.

### Example
```nex check
fn main() {
    let body: [u8; 2] = [2, 3]
    let frame: [u8; 4] = [1, ..body, 4]
    print(frame[3])
}
```
```nex fails=NX0401
fn f(input: View<u8>) -> usize {
    let a: [u8; 2] = [..input]
    return a.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `[x, y, z]` built by hand | `std::array` filled by hand | Neither has array spread syntax |

## [value; count] {status=decided group="Building"}
```sig
[value; count] -> [T; count]
```
Repeats a `Copy` value to fill an array.

ADR 0021 decides it: `value` is evaluated once, `count` is known while compiling, and very large arrays are rejected. The limit is not specified. `nex check` does not accept the form today.

### Parameters
- `value`: a `Copy` value.
- `count`: a compile-time length.

### Returns
An array of `count` copies.

### Cost
Writes `count` elements.

### Example
```nex
let scratch: [u8; 4096] = [0; 4096]
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `[value; count]` | `std::array<T, N> a; a.fill(value);` | Same spelling as Rust |

## len {status=checks group="Reading"}
```sig
len: usize
```
The number of elements, which is the constant `n`.

It is a member written without parentheses. It holds no loan.

### Returns
`n`.

### Cost
Constant time.

### Example
```nex check
fn main() {
    let a: [u32; 3] = [1, 2, 3]
    var sum: u32 = 0
    for i in 0..a.len {
        sum += a[i]
    }
    print(sum)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.len()` | `a.size()` | Nex spells it as a member with no call |

## a[i] {status=checks group="Reading"}
```sig
a[i] -> T
```
Reads the element at zero-based index `i`.

The index is a `usize`. A `Copy` element is copied out. Moving a non-`Copy` element out is rejected (NX0211). The array is evaluated, then the index, then the bounds check.

### Parameters
- `i`: zero-based position.

### Returns
The element.

### Traps
Traps when `i >= n`. A constant index outside the array is rejected while checking (NX0406) instead.

### Cost
Constant time: a bounds check and one read.

### Example
```nex check
fn main() {
    let a: [u8; 3] = [1, 2, 3]
    print(a[2])
}
```
```nex fails=NX0406
fn main() {
    let a: [u8; 2] = [1, 2]
    print(a[5])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a[i]` | `a[i]` | C++ does not check the index |

## a[i] = value {status=checks group="Writing"}
```sig
a[i] = value
```
Replaces the element at `i`.

The array must be a mutable place: a `var`, an `edit` or `take` parameter, or a part of one. The index and its check run before the right side. The old value is dropped once. `a[i] += x` and the other compound forms work.

### Parameters
- `i`: zero-based position.
- `value`: the new element.

### Traps
Traps when `i >= n`.

### Cost
Constant time.

### Example
```nex check
fn main() {
    var a: [u8; 3] = [1, 2, 3]
    a[0] = 9
    a[1] += 1
    print(a[1])
}
```
A `let` array cannot be written:
```nex fails=NX0207
fn main() {
    let a: [u8; 2] = [1, 2]
    a[0] = 3
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a[i] = value` | `a[i] = value` | Rust also needs `mut` |

## a[^n] {status=checks group="Reading"}
```sig
a[^k]
```
Addresses the element `k` places before the end.

`^1` is the last element and `^0` is the end boundary, which does not index an element. `^` also works as a range bound. From-end bounds are Prototype and ADR 0021 keeps them.

### Parameters
- `k`: distance from the end.

### Returns
The element, or the place an assignment writes.

### Traps
Traps when the position is outside the array.

### Cost
Constant time.

### Example
```nex check
fn main() {
    var a: [u8; 3] = [1, 2, 3]
    a[^1] = 7
    print(a[2])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a[a.len() - k]` | `a[a.size() - k]` | No from-end syntax in either |

## get {status=checks group="Reading"}
```sig
fn get(i: usize) -> Option<T>
```
Copies the element at `i`, or returns `.none` when out of range.

`T` must be `Copy` (NX0401 otherwise). It never traps and holds no loan.

### Parameters
- `i`: zero-based position.

### Returns
`.some(element)` when `i < n`, otherwise `.none`.

### Cost
Constant time. Copies one element.

### Example
```nex check
fn main() {
    let a: [u8; 3] = [1, 2, 3]
    match a.get(7) {
        .some(x) => print(x),
        .none    => print("out of range"),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.get(i).copied()` | `i < a.size() ? std::optional(a[i]) : std::nullopt` | C++ `at` throws instead |

## a[a..b] {status=checks group="Views"}
```sig
a[x..y] -> View<T>
```
Borrows the elements from `x` up to, but not including, `y`.

The result is a shared `View<T>` unless a `ViewMut<T>` is expected, as for an `edit` argument. Its origin is the array. Constant bounds need `x <= y <= n` (NX0406). Range forms are Prototype.

### Parameters
- `x`: first element included.
- `y`: first element excluded.

### Returns
A view of `y - x` elements.

### Traps
Traps unless `x <= y <= n` when the bounds are not constant.

### Cost
Constant time, with no copy. Holds a loan on the array until the last use.

### Example
```nex check
fn main() {
    let a: [u8; 4] = [1, 2, 3, 4]
    let mid = a[1..3]
    print(mid.len)
}
```
The view cannot outlive the local array:
```nex fails=NX0202
fn first_two() -> View<u8> {
    let a: [u8; 3] = [1, 2, 3]
    return a[0..2]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&a[x..y]` | `std::span(a).subspan(x, y - x)` | C++ tracks no lifetime and does not check |

## a[a..] {status=checks group="Views"}
```sig
a[x..] -> View<T>
```
Borrows the elements from `x` to the end.

It equals `a[x..n]`. A constant `x` greater than `n` is rejected (NX0406).

### Parameters
- `x`: first element included.

### Returns
A view of `n - x` elements.

### Traps
Traps when a non-constant `x` is greater than `n`.

### Cost
Constant time. Holds a loan.

### Example
```nex fails=NX0406
fn main() {
    let a: [u8; 2] = [1, 2]
    let tail = a[3..]
}
```
```nex check
fn main() {
    let a: [u8; 3] = [1, 2, 3]
    let tail = a[1..]
    print(tail[0])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&a[x..]` | `std::span(a).subspan(x)` | Rust checks, C++ does not |

## a[..b] {status=checks group="Views"}
```sig
a[..y] -> View<T>
```
Borrows the first `y` elements.

It equals `a[0..y]`.

### Parameters
- `y`: first element excluded.

### Returns
A view of `y` elements.

### Traps
Traps when a non-constant `y` is greater than `n`; a constant one is NX0406.

### Cost
Constant time. Holds a loan.

### Example
```nex check
fn main() {
    let a: [u8; 4] = [1, 2, 3, 4]
    let head = a[..2]
    print(head.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&a[..y]` | `std::span(a).first(y)` | C++ does not check `y` |

## a[..] {status=checks group="Views"}
```sig
a[..] -> View<T>
```
Borrows the whole array as a view.

It is the way to get a view without writing the type.

### Returns
A view of all `n` elements.

### Cost
Constant time. Holds a loan.

### Example
```nex check
fn main() {
    let a: [u8; 3] = [1, 2, 3]
    let all = a[..]
    print(all.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&a[..]` | `std::span(a)` | Nex tracks the loan |

## as View<T> {status=checks group="Views"}
```sig
let v: View<T> = a
```
Converts the whole array to a shared view where a view is expected.

This happens for a `read` `View<T>` argument, a returned value and a `let` or `var` initializer. It does not happen at an assignment, `_ =`, a `take` parameter, a field, a payload, an array element or a `const` (NX0401).

### Returns
A view with the array as origin.

### Cost
Constant time, with no copy. Shared loan.

### Example
```nex check
fn total(v: View<u8>) -> usize {
    return v.len
}

fn main() {
    let a: [u8; 3] = [1, 2, 3]
    print(total(a))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `let v: &[u8] = &a;` | `std::span<const std::uint8_t> v = a;` | Nex converts without `&` |

## as ViewMut<T> {status=checks group="Views"}
```sig
let w: ViewMut<T> = a
```
Converts a mutable array to an exclusive writable view.

The array must be a mutable place, or it is rejected (NX0207). The conversion happens for an `edit` `ViewMut<T>` argument, a returned value and a `let` initializer. ADR 0021 decides that the call writes `edit`, which is not built.

### Returns
An exclusive view with the array as origin.

### Cost
Constant time. Exclusive loan.

### Example
```nex check
fn zero(edit w: ViewMut<u8>) {
    for i in 0..w.len {
        w[i] = 0
    }
}

fn main() {
    var a: [u8; 3] = [1, 2, 3]
    zero(a)
    print(a[0])
}
```
```nex fails=NX0207
fn f(a: [u8; 3]) {
    let w: ViewMut<u8> = a
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `let w: &mut [u8] = &mut a;` | `std::span<std::uint8_t> w = a;` | A C++ span is not exclusive |

## prefix {status=proposed group="Views"}
```sig
fn prefix(n: usize) -> Option<View<T>> from self
```
Would borrow the first `n` elements, or return `.none`.

The views design says arrays share this contract with `View<T>`. `nex check` does not know it. See [`View<T>`](view.html).

### Parameters
- `n`: number of elements.

### Returns
`.some` view when `n` is at most the length, otherwise `.none`.

### Cost
O(1). Holds a loan.

### Example
```nex
fn head_len(a: [u8; 8], n: usize) -> usize {
    return match a.prefix(n) {
        .some(h) => h.len,
        .none    => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.get(..n)` | `std::span(a).first(n)` after a check | C++ has no checked form |

## slice {status=proposed group="Views"}
```sig
fn slice(start: usize, end: usize) -> Option<View<T>> from self
```
Would borrow `[start, end)`, or return `.none` for bad bounds.

It succeeds when `start <= end <= n`. Not built.

### Parameters
- `start`: first element included.
- `end`: first element excluded.

### Returns
`.some` view or `.none`.

### Cost
O(1). Holds a loan.

### Example
```nex
fn part_len(a: [u8; 8]) -> usize {
    return match a.slice(2, 4) {
        .some(p) => p.len,
        .none    => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.get(start..end)` | `std::span(a).subspan(start, end - start)` after checks | C++ needs the checks written |

## fill {status=proposed group="Writing"}
```sig
edit fn fill(value: T)
```
Would write `value` into every element.

`T` is `Copy`. A mutable owner can use the `ViewMut` write methods through the same conversion as an `edit` `ViewMut<T>` argument. Not built.

### Parameters
- `value`: the element to store, evaluated once.

### Cost
O(n), with no allocation.

### Example
```nex
var scratch: [u8; 4] = [1, 2, 3, 4]
scratch.fill(0)
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.fill(value)` | `a.fill(value)` | Same work |

## swap {status=proposed group="Writing"}
```sig
edit fn swap(i: usize, j: usize)
```
Would exchange two elements.

Both indexes are checked first. Equal valid indexes do nothing. Owners are exchanged without cloning or dropping. Not built.

### Parameters
- `i`: first position.
- `j`: second position.

### Traps
Traps when an index is out of range.

### Cost
O(1) elements.

### Example
```nex
var a: [u8; 3] = [1, 2, 3]
a.swap(0, 2)
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.swap(i, j)` | `std::swap(a[i], a[j])` | C++ does not check |

## copy_from {status=proposed group="Writing"}
```sig
edit fn copy_from(src: View<T>)
```
Would copy `src` over the whole array.

`T` is `Copy`. The lengths must be equal and the loans must not overlap. Not built.

### Parameters
- `src`: a view of exactly `n` elements.

### Traps
Traps on a length mismatch, before any write.

### Cost
O(n), with no allocation.

### Example
```nex
var header: [u8; 2] = [0, 0]
header.copy_from(input[..2])
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.copy_from_slice(src)` | `std::ranges::copy(src, a.begin())` | C++ does not check the length |

## copy_within {status=proposed group="Writing"}
```sig
edit fn copy_within(start: usize, end: usize, dest: usize)
```
Would copy `[start, end)` to the range that starts at `dest`, even when they overlap.

`T` is `Copy`. It traps before writing unless `start <= end <= n`, `dest <= n` and `end - start <= n - dest`. Not built.

### Parameters
- `start`: first source element.
- `end`: end of the source, excluded.
- `dest`: first destination element.

### Traps
Traps on a bad range.

### Cost
O(end - start).

### Example
```nex
var q: [u8; 4] = [10, 20, 30, 40]
q.copy_within(1, 4, 0)        // [20, 30, 40, 40]
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.copy_within(start..end, dest)` | `std::memmove(a.data() + dest, a.data() + start, n * sizeof(T))` | `memmove` checks nothing |
