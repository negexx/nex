---
title: Copy and Ordered
module: Core
status: partly
summary: The two built-in constraints, which types satisfy them and what they let a generic body do.
order: 40
---
`Copy` and `Ordered` are constraint names used in `T: Copy + Ordered`. A type parameter satisfies exactly the constraints it declares, so one with none satisfies neither. Both are `Prototype`. Neither can be declared for a user type today, and both are checked at each use. See [generics](generics.html).

| Constraint | Satisfied by | Gives |
|---|---|---|
| `Copy` | Scalars, `View`, `str`, payload-free enums, `Option` and `Result` of `Copy` types | Duplication instead of a move; `get` on an array of `T` |
| `Ordered` | `i8` to `i64`, `u8` to `u64`, `isize`, `usize` | `< <= > >=` |

A user `interface Ordered` or `interface Copy` replaces the built-in name in its module, with no diagnostic today. Ruling 25 decides that they cannot be redeclared.

## Copy {status=checks group="Constraints"}
```sig
T: Copy
```
Requires that `T` is duplicated at sites where another type would move.

Without `Copy`, the ownership checker treats `T` as moving, and returning a `T` that is only read is rejected. A `T: Copy` cannot take a view argument (`NX0602`). No struct satisfies `Copy` yet, since `@derive(Copy)` does not exist.

### Errors
- `NX0601`: the type is not `Copy`.
- `NX0604`: declaring `struct S: Copy`.

### Example
```nex check
fn id<T: Copy>(x: T) -> T {
    return x
}

fn f(a: u32, v: View<u8>) -> u32 {
    return id(a)
}
```

```nex fails=NX0601
struct S { a: u8 }

fn id<T: Copy>(x: T) -> T {
    return x
}

fn f(s: S) -> S {
    return id(s)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `T: Copy` | `std::is_trivially_copyable_v` is close | Nex has no user `Clone` |

## Ordered {status=checks group="Constraints"}
```sig
T: Ordered
```
Requires that `T` has `<`, `<=`, `>` and `>=`.

It does not give `==` or `!=`. `bool`, `f32`, `f64`, `str`, views, arrays, `Option`, `Result`, structs and enums are not `Ordered`.

### Errors
- `NX0601`.
- `NX0404`: ordering a `T` without the constraint.

### Example
```nex check
fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}

fn smaller(a: u32, b: u32) -> u32 {
    return min(a, b)
}
```

```nex fails=NX0601
fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}

fn newest(a: bool, b: bool) -> bool {
    return min(a, b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `T: Ord` | `std::totally_ordered` | Nex has no comparison method yet |

## declaring a built-in constraint {status=checks group="Constraints"}
```sig
struct S: Ordered      impl Ordered for S
```
Neither can be declared for a type.

### Errors
- `NX0604`, at the constraint name.

### Example
```nex fails=NX0604
struct Release: Ordered { major: u32 }
```

```nex fails=NX0604
struct S: Copy { a: u8 }
```

## combining constraints {status=checks group="Constraints"}
```sig
T: A + B
```
A parameter may need several constraints, checked in order.

One use gives one diagnostic: the view rule first (`NX0602`), else the first failing parameter and constraint. Where two constraints give one method name with different signatures, using it is `NX0401`.

### Errors
- `NX0601`, `NX0401`.

### Example
```nex check
interface Named {
    fn id() -> u32
}

fn pick<T: Named + Copy>(x: T) -> T {
    return x
}
```

## derived Copy {status=decided group="Planned"}
```sig
@derive(Copy)
```
A struct becomes `Copy` only with this attribute, when every field is `Copy`.

Ruling 16. A type with a `drop` block cannot be `Copy`.

### Example
```nex
// Decided, not implemented.
@derive(Copy)
struct UserId { value: u64 }
```

```nex fails=NX0301
@derive(Copy)
struct UserId { value: u64 }
```

## derived Ordered {status=decided group="Planned"}
```sig
@derive(Ordered)      fn compare(other: Self) -> Order
```
A user type may be `Ordered` by derivation or a written `compare`.

Ruling 15. Deriving compares fields in order. `f32` and `f64` stay unordered.

### Example
```nex
// Decided, not implemented.
@derive(Ordered)
struct Version { major: u32, minor: u32 }
```

## Discard {status=decided group="Planned"}
```sig
T: Discard
```
A generic that throws a value away declares that `T` is not a `Result`.

Ruling 24, replacing the call-graph conditions described under [generics](generics.html#result-type-arguments).

### Example
```nex
// Decided, not implemented.
fn drops<T: Discard>(take value: T) { }
```
