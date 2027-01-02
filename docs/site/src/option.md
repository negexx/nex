---
title: Option<T>
module: Core
status: partly
summary: A value that is present, `.some(x)`, or absent, `.none`.
order: 10
---
`Option<T>` is a built-in enum with the cases `some(T)` and `none`. It is how `get` reports a missing element without trapping, and it is used with `match`. It has no methods: there is no `is_some`, `unwrap` or `take`, and looping over an `Option` is cut (ADR 0021, ruling 31). `Option<T>` is `Copy` when `T` is.

`.some` and `.none` need a known type from the context. `?` and `catch` work on `Result` only.

## some {status=checks group="Cases"}
```sig
Option.some(x)      .some(x)
```
Wraps a present value.

`.some` takes exactly one value of type `T`. `Option<void>` is spelled `.some()`.

### Errors
- `NX0401`: wrong count or type.
- `NX0405`: `let a = Option.some(1)` with no annotation, as the literal has no type.

### Example
```nex check
fn f() -> Option<u8> {
    let a: Option<u8> = .some(1)
    return Option.some(2)
}
```

```nex fails=NX0401
fn f() -> Option<u8> {
    return .some()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Some(x)` | `std::optional<T>(x)` | The dot form needs a known type |

## none {status=checks group="Cases"}
```sig
Option.none      .none
```
The absent value.

`none` carries no value. It needs a type from the context.

### Errors
- `NX0405`: nothing gives `T`.

### Example
```nex check
fn f() -> Option<u8> {
    let b: Option<u8> = .none
    return b
}
```

```nex fails=NX0405
fn f() {
    let c = Option.none
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `None` | `std::nullopt` |  |

## match {status=checks group="Reading"}
```sig
match o { .some(x) => a, .none => b }
```
Takes the value out of an `Option`, covering both cases.

A `Copy` payload is copied. A non-`Copy` payload is lent by `match x` and `match edit x`, and moved to the arm by `match take x` or a match on a call ([match](types.html#match)). Patterns nest, as in `.some(.ok(x))`.

### Errors
- `NX0402`: a case is missing.
- `NX0211`: moving a lent payload out of its arm.

### Example
```nex check
fn f(o: Option<u8>) -> u8 {
    return match o {
        .some(x) => x,
        .none => 0,
    }
}
```

```nex fails=NX0402
fn f(o: Option<u8>) -> u8 {
    return match o {
        .some(x) => x,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `match o { Some(x) => ..., None => ... }` | `o.value_or(0)` | Nex has no `unwrap_or` |

## from get {status=checks group="Reading"}
```sig
v.get(i) -> Option<T>
```
`get` on an array, `Vec` or `View` returns an `Option` instead of trapping.

`T` is `Copy`. An index past the end gives `.none`.

### Cost
O(1), no allocation; the element is copied.

### Example
```nex check
fn first_or_zero(input: View<u8>) -> u8 {
    return match input.get(0) {
        .some(b) => b,
        .none => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `v.get(i).copied()` | `i < s.size() ? std::optional(s[i]) : std::nullopt` |  |

## views inside {status=checks group="Reading"}
```sig
Option<View<u8>>
```
An `Option` may hold a view, and then borrows from the view's owner.

The origin passes through the wrapping and the payload is a copy of the view. See [views](views-and-origins.html#views-through-results-options-and-match). An `Option<ViewMut<u8>>` cannot be a parameter (`NX0208`).

### Example
```nex check
fn len_of(o: Option<View<u8>>) -> usize {
    return match o {
        .some(v) => v.len,
        .none => 0,
    }
}
```

## equality {status=checks group="Reading"}
```sig
o == .none
```
`Option` has no `==`. Use `match`.

### Errors
- `NX0404`.

### Example
```nex fails=NX0404
fn f(o: Option<u8>) -> bool {
    return o == .none
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `o == None` works | `o == std::nullopt` works | Nex requires `match` |

## ? and catch {status=checks group="Reading"}
```sig
o?      o catch x
```
Neither operator applies to an `Option`.

### Errors
- `NX0502` for `?`.
- `NX0401` for `catch`.

### Example
```nex fails=NX0502
fn f(o: Option<u8>) -> u8 {
    return o?
}
```

```nex fails=NX0401
fn f(o: Option<u8>) -> u8 {
    return o catch 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `?` works on `Option` | none | Nex reserves `?` for `Result` |

## methods {status=checks group="Reading"}
```sig
o.is_some()
```
`Option` has no members.

### Errors
- `NX0301`.

### Example
```nex fails=NX0301
fn f(o: Option<u8>) {
    _ = o.is_some()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `is_some`, `unwrap_or`, `map` | `has_value`, `value_or`, `and_then` | Nex has none |
