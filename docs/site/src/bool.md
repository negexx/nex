---
title: bool
module: Primitive types
status: checks
summary: The two truth values, their operators and the rule that nothing else is truthy.
order: 50
---
`bool` has the values `true` and `false`. It is `Copy` and it satisfies no `Ordered` constraint. There is no truthiness: a condition must be a `bool`, so `if count {` is rejected, and no conversion turns a number into a `bool` or back.

## true and false {status=checks group="Literals"}
```sig
true      false
```
The two values of `bool`.

A `let` of `true` or `false` needs no annotation.

### Errors
- `NX0401`: an integer where `bool` is expected.

### Example
```nex check
fn f() {
    let a = true
    let b: bool = false
    print(a)
    print(b)
}
```

```nex fails=NX0401
fn f() {
    let x: bool = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `true`, `false` | `true`, `false` | C++ converts integers to `bool` |

## not (!a) {status=checks group="Operators"}
```sig
!a
```
Negates a `bool`.

`!` is prefix only, binds tighter than the binary operators and does not continue a line.

### Errors
- `NX0404`: the operand is not `bool`.

### Example
```nex check
fn f(a: bool) -> bool {
    return !a
}
```

```nex fails=NX0404
fn f(a: u8) -> bool {
    return !a
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `!a` also flips integer bits | `!a` converts | Nex keeps `~` for bits (decided) |

## and (a && b) {status=checks group="Operators"}
```sig
a && b
```
True only when both operands are true, skipping the second when the first is false.

Both operands are `bool`. The right side runs only when the left does not decide the result, and it counts as a branch for move checking. `&&` binds tighter than the two-bar operator.

### Errors
- `NX0404`.

### Example
```nex check
fn ready() -> bool {
    return true
}

fn f(a: bool) -> bool {
    return a && ready()
}
```

```nex fails=NX0404
fn f(a: bool, b: u8) -> bool {
    return a && b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a && b` | `a && b` | Same short-circuit |

## or (a || b) {status=checks group="Operators"}
```sig
a || b
```
True when either operand is true, skipping the second when the first is true.

Both operands are `bool`. The right side runs only when the left does not decide the result, and it counts as a branch for move checking. `&&` binds tighter than the two-bar operator.

### Errors
- `NX0404`.

### Example
```nex check
fn ready() -> bool {
    return true
}

fn f(a: bool) -> bool {
    return a || ready()
}
```

```nex fails=NX0404
fn f(a: bool, b: u8) -> bool {
    return a || b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a || b` | `a || b` | Same short-circuit |

## equal (a == b) {status=checks group="Operators"}
```sig
a == b
```
True when both are the same.

Two `bool` values. A `bool` and an integer are different types.

### Errors
- `NX0401`.

### Example
```nex check
fn f(a: bool, b: bool) -> bool {
    return a == b
}
```

```nex fails=NX0401
fn f(a: bool, b: u8) -> bool {
    return a == b
}
```

## not equal (a != b) {status=checks group="Operators"}
```sig
a != b
```
True when they differ.

Two `bool` values. A `bool` and an integer are different types.

### Errors
- `NX0401`.

### Example
```nex check
fn f(a: bool, b: bool) -> bool {
    return a != b
}
```

```nex fails=NX0401
fn f(a: bool, b: u8) -> bool {
    return a != b
}
```

## ordering {status=checks group="Operators"}
```sig
a < b
```
`bool` has no order, so `<`, `<=`, `>` and `>=` are rejected.

### Errors
- `NX0404`.

### Example
```nex fails=NX0404
fn f(a: bool, b: bool) -> bool {
    return a < b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `bool` is `Ord` | `false < true` is legal | Nex refuses |

## conditions {status=checks group="Uses"}
```sig
if c { } else { }
```
The condition of `if` has type `bool`.

`if` is a statement and has no value. There is no ternary operator, and no `if` expression.

### Errors
- `NX0404`, reported at the first line of the condition.

### Example
```nex check
fn f(a: bool) -> u8 {
    if a {
        return 1
    }
    return 0
}
```

```nex fails=NX0404
fn empty(input: View<u8>) -> bool {
    if input.len {
        return false
    }
    return true
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `if` is an expression | `?:` operator | Use `match` or assignment in Nex |

## assert and expect {status=checks group="Uses"}
```sig
assert(c)      expect.equal(a, b)
```
`bool` is what `assert` takes and one of the types `expect.equal` compares.

See [functions](functions.html).

### Example
```nex check
test "flags" {
    let ok = true
    assert(ok)
    expect.equal(ok, true)
}
```

## conversion {status=checks group="Uses"}
```sig
u8(flag)
```
There is no conversion between `bool` and a number.

### Errors
- `NX0403`.

### Example
```nex fails=NX0403
fn f(a: bool) -> u8 {
    return u8(a)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `flag as u8` | `static_cast<std::uint8_t>(flag)` | Nex has none |
