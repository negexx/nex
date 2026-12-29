---
title: Integers
module: Primitive types
status: partly
summary: Fixed-width and target-sized integers, every operator and conversion on them, and the planned named operations.
order: 10
---
The integer types are `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `isize` and `usize`. `isize` and `usize` are 64 bits on the first targets. All are `Copy` and satisfy `Ordered`.

There is no implicit conversion between integer types. An operator takes two operands of one type. Ordinary arithmetic traps on overflow in every build mode. The other overflow policies are spelled by name and are not built.

## Ranges

| Type | Minimum | Maximum |
|---|---|---|
| `u8` / `i8` | 0 / -128 | 255 / 127 |
| `u16` / `i16` | 0 / -32768 | 65535 / 32767 |
| `u32` / `i32` | 0 / -2147483648 | 4294967295 / 2147483647 |
| `u64` / `i64` | 0 / -9223372036854775808 | 18446744073709551615 / 9223372036854775807 |
| `usize` / `isize` | as `u64` / `i64` on the first targets | |

Signed integers are two's complement. Code must not assume a portable wire layout from the native representation.

## Status of the operations

`+ - * / %`, unary `-`, comparisons, compound assignment and `T(x)` are checked today. `checked_`, `wrapping_` and `saturating_` methods, bitwise and shift operators, `T.checked`, `T.truncating`, `F.nearest` and float conversions are decided in [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md) (rulings 14 and 41) and not built. The other method names come from the [operator proposal](https://github.com/negexx/nex/blob/main/docs/proposals/language/operators.md) and bind nothing. No native code exists, so no runtime behaviour has been run.

## integer literals {status=checks group="Literals and types"}
```sig
1_024   0xFF   0b1010_0101
```
A literal has no type of its own: it takes the type its context needs and must fit it.

Digits may be separated by single underscores between digits. There is no octal prefix and no suffix, so `10u8` and `30s` are rejected. A literal where nothing expects a type, as in `print(1)` or `1 < 2`, is an `i64`, or a `u64` if it does not fit. An untyped `let` or `var` is rejected. A negated literal is checked as one value, so `-128` fits `i8`. Ruling 23 decides that a literal with nothing to type it is always `i64`, so `let x = 5` will be accepted.

### Errors
- `NX0403`: the value does not fit.
- `NX0405`: nothing gives the binding a type.
- `NX0101`: a suffix, a doubled or trailing underscore, or a bad digit.

### Example
```nex check
fn literals(n: usize) -> usize {
    let small: u8 = 255
    return n + 1
}
```

```nex fails=NX0403
fn f() -> u8 {
    let small: u8 = 256
    return small
}
```

```nex fails=NX0405
fn f() {
    let x = 5
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `255u8`, type defaults to `i32` | `255`, type by value | Nex takes the type from context |

## untyped const {status=checks group="Literals and types"}
```sig
const block_size = 4_096
```
A constant with an unannotated literal initializer takes the type of each use.

It is evaluated exactly and checked at each use. So `const c = 300` fails only where it is used as a `u8`.

### Errors
- `NX0403`: the value does not fit at a use.

### Example
```nex check
const block_size = 4_096

fn a(n: usize) -> usize {
    return n + block_size
}

fn b(n: u16) -> u16 {
    return n + block_size
}
```

## addition (a + b) {status=checks group="Arithmetic"}
```sig
a + b
```
Adds two values of one integer type.

An overflow at run time traps in every build mode. The checker does not fold arithmetic, so `let x: u8 = 200 + 100` is accepted and traps when it runs; only a `const` or array length is checked. Ruling 8 decides that a failure that literals and constants alone show will be rejected.

### Errors
- `NX0401`: the operand types differ.
- `NX0404`: an operand is not a number.
- `NX0702`: overflow in a `const` or array length.
- A trap at run time on overflow.

### Example
```nex check
fn f(a: u32, b: u32) -> u32 {
    return a + b
}
```

```nex fails=NX0401
fn f(a: u8, b: u16) -> u16 {
    return a + b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a + b` panics in debug, wraps in release by default | Unsigned wraps, signed overflow is undefined | Nex traps in every build |

## subtraction (a - b) {status=checks group="Arithmetic"}
```sig
a - b
```
Subtracts the right value from the left, both of one integer type.

An overflow at run time traps in every build mode. The checker does not fold arithmetic, so `let x: u8 = 200 - 100` is accepted and traps when it runs; only a `const` or array length is checked. Ruling 8 decides that a failure that literals and constants alone show will be rejected.

### Errors
- `NX0401`: the operand types differ.
- `NX0404`: an operand is not a number.
- `NX0702`: overflow in a `const` or array length.
- A trap at run time on overflow.

### Example
```nex check
fn f(a: u32, b: u32) -> u32 {
    return a - b
}
```

```nex fails=NX0401
fn f(a: u8, b: u16) -> u16 {
    return a - b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a - b` panics in debug, wraps in release by default | Unsigned wraps, signed overflow is undefined | Nex traps in every build |

## multiplication (a * b) {status=checks group="Arithmetic"}
```sig
a * b
```
Multiplies two values of one integer type.

An overflow at run time traps in every build mode. The checker does not fold arithmetic, so `let x: u8 = 200 * 100` is accepted and traps when it runs; only a `const` or array length is checked. Ruling 8 decides that a failure that literals and constants alone show will be rejected.

### Errors
- `NX0401`: the operand types differ.
- `NX0404`: an operand is not a number.
- `NX0702`: overflow in a `const` or array length.
- A trap at run time on overflow.

### Example
```nex check
fn f(a: u32, b: u32) -> u32 {
    return a * b
}
```

```nex fails=NX0401
fn f(a: u8, b: u16) -> u16 {
    return a * b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a * b` panics in debug, wraps in release by default | Unsigned wraps, signed overflow is undefined | Nex traps in every build |

## division (a / b) {status=checks group="Arithmetic"}
```sig
a / b
```
Divides two values of one integer type, truncating toward zero.

A zero divisor traps at run time, and a signed minimum divided by `-1` traps.

### Errors
- `NX0702`: zero divisor or overflow in a `const`.
- `NX0401`, `NX0404`: wrong operand types.

### Example
```nex check
fn f(a: i32, b: i32) -> i32 {
    return a / b
}
```

```nex fails=NX0702
const x: u8 = 1 / 0
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a / b` panics on zero | Zero divisor is undefined | Nex traps |

## remainder (a % b) {status=checks group="Arithmetic"}
```sig
a % b
```
Gives the remainder of truncating division, with the sign of the dividend.

A zero divisor traps. A signed minimum modulo `-1` is `0`, not a trap. The identity `a == (a / b) * b + a % b` holds when the quotient is representable.

### Errors
- `NX0702`: zero divisor in a `const`.

### Example
```nex check
fn f(a: u8, b: u8) -> u8 {
    return a % b
}
```

```nex fails=NX0702
const x: u8 = 1 % 0
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a % b` panics for `MIN % -1` | Undefined for `MIN % -1` | Nex defines it as `0` |

## negation (-a) {status=checks group="Arithmetic"}
```sig
-a
```
Negates a signed integer.

Negating the minimum of a signed type overflows and traps. An unsigned operand is rejected. A literal carries no sign, so `-1` is unary minus applied to `1`, checked as one value.

### Errors
- `NX0404`: unsigned operand.

### Example
```nex check
fn f(a: i32) -> i32 {
    return -a
}
```

```nex fails=NX0404
fn f(a: u32) {
    print(-a)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `-a` | `-a` promotes and may wrap | Nex allows signed only |

## add and assign (a += b) {status=checks group="Assignment"}
```sig
place += expression
```
Reads the place, applies `+` with the right side and writes the result back.

The target and its bounds checks are evaluated first, then its current value, then the right side, then the operation and the write. The target must be a mutable place. It traps as the plain operator does. A compound assignment is a statement and has no value.

### Errors
- `NX0207`: the target is not mutable.
- `NX0401`: the types differ.

### Example
```nex check
fn f(a: u8) -> u8 {
    var x = a
    x += 1
    return x
}
```

```nex fails=NX0207
fn f(a: u8) {
    a += 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x += y` | `x += y` | Traps in every build |

## subtract and assign (a -= b) {status=checks group="Assignment"}
```sig
place -= expression
```
Reads the place, applies `-` with the right side and writes the result back.

The target and its bounds checks are evaluated first, then its current value, then the right side, then the operation and the write. The target must be a mutable place. It traps as the plain operator does. A compound assignment is a statement and has no value.

### Errors
- `NX0207`: the target is not mutable.
- `NX0401`: the types differ.

### Example
```nex check
fn f(a: u8) -> u8 {
    var x = a
    x -= 1
    return x
}
```

```nex fails=NX0207
fn f(a: u8) {
    a -= 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x -= y` | `x -= y` | Traps in every build |

## multiply and assign (a *= b) {status=checks group="Assignment"}
```sig
place *= expression
```
Reads the place, applies `*` with the right side and writes the result back.

The target and its bounds checks are evaluated first, then its current value, then the right side, then the operation and the write. The target must be a mutable place. It traps as the plain operator does. A compound assignment is a statement and has no value.

### Errors
- `NX0207`: the target is not mutable.
- `NX0401`: the types differ.

### Example
```nex check
fn f(a: u8) -> u8 {
    var x = a
    x *= 1
    return x
}
```

```nex fails=NX0207
fn f(a: u8) {
    a *= 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x *= y` | `x *= y` | Traps in every build |

## divide and assign (a /= b) {status=checks group="Assignment"}
```sig
place /= expression
```
Reads the place, applies `/` with the right side and writes the result back.

The target and its bounds checks are evaluated first, then its current value, then the right side, then the operation and the write. The target must be a mutable place. It traps as the plain operator does. A compound assignment is a statement and has no value.

### Errors
- `NX0207`: the target is not mutable.
- `NX0401`: the types differ.

### Example
```nex check
fn f(a: u8) -> u8 {
    var x = a
    x /= 1
    return x
}
```

```nex fails=NX0207
fn f(a: u8) {
    a /= 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x /= y` | `x /= y` | Traps in every build |

## remainder and assign (a %= b) {status=checks group="Assignment"}
```sig
place %= expression
```
Reads the place, applies `%` with the right side and writes the result back.

The target and its bounds checks are evaluated first, then its current value, then the right side, then the operation and the write. The target must be a mutable place. It traps as the plain operator does. A compound assignment is a statement and has no value.

### Errors
- `NX0207`: the target is not mutable.
- `NX0401`: the types differ.

### Example
```nex check
fn f(a: u8) -> u8 {
    var x = a
    x %= 1
    return x
}
```

```nex fails=NX0207
fn f(a: u8) {
    a %= 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x %= y` | `x %= y` | Traps in every build |

## plain assignment (=) {status=checks group="Assignment"}
```sig
place = expression
```
Stores a value of the same integer type in a mutable place.

A value of another integer type is not accepted; convert with `T(x)`.

### Errors
- `NX0401`, `NX0207`.

### Example
```nex check
fn f() -> u8 {
    var x: u8 = 1
    x = 2
    return x
}
```

```nex fails=NX0401
fn f(a: u16) {
    var x: u8 = 1
    x = a
}
```

## equal (a == b) {status=checks group="Comparison"}
```sig
a == b
```
True when both values are the same.

Both operands have one integer type and the result is `bool`. Comparisons do not chain.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: u32, b: u32) -> bool {
    return a == b
}
```

```nex fails=NX0401
fn f(a: u8, b: usize) -> bool {
    return a == b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a == b` | `a == b` | C++ converts mixed types; Nex rejects them |

## not equal (a != b) {status=checks group="Comparison"}
```sig
a != b
```
True when the values differ.

Both operands have one integer type and the result is `bool`. Comparisons do not chain.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: u32, b: u32) -> bool {
    return a != b
}
```

```nex fails=NX0401
fn f(a: u8, b: usize) -> bool {
    return a != b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a != b` | `a != b` | C++ converts mixed types; Nex rejects them |

## less than (a < b) {status=checks group="Comparison"}
```sig
a < b
```
True when the left value is below the right.

Both operands have one integer type and the result is `bool`. Comparisons do not chain.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: u32, b: u32) -> bool {
    return a < b
}
```

```nex fails=NX0401
fn f(a: u8, b: usize) -> bool {
    return a < b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a < b` | `a < b` | C++ converts mixed types; Nex rejects them |

## less or equal (a <= b) {status=checks group="Comparison"}
```sig
a <= b
```
True when the left value is not above the right.

Both operands have one integer type and the result is `bool`. Comparisons do not chain.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: u32, b: u32) -> bool {
    return a <= b
}
```

```nex fails=NX0401
fn f(a: u8, b: usize) -> bool {
    return a <= b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a <= b` | `a <= b` | C++ converts mixed types; Nex rejects them |

## greater than (a > b) {status=checks group="Comparison"}
```sig
a > b
```
True when the left value is above the right.

Both operands have one integer type and the result is `bool`. Comparisons do not chain.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: u32, b: u32) -> bool {
    return a > b
}
```

```nex fails=NX0401
fn f(a: u8, b: usize) -> bool {
    return a > b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a > b` | `a > b` | C++ converts mixed types; Nex rejects them |

## greater or equal (a >= b) {status=checks group="Comparison"}
```sig
a >= b
```
True when the left value is not below the right.

Both operands have one integer type and the result is `bool`. Comparisons do not chain.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: u32, b: u32) -> bool {
    return a >= b
}
```

```nex fails=NX0401
fn f(a: u8, b: usize) -> bool {
    return a >= b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a >= b` | `a >= b` | C++ converts mixed types; Nex rejects them |

## conversion T(x) {status=checks group="Conversions"}
```sig
T(x)
```
Converts a value to `T` when every source value fits on every target.

| Target | Accepted sources |
|---|---|
| `u16` | `u8` |
| `u32` | `u8`, `u16` |
| `u64`, `usize` | `u8`, `u16`, `u32` |
| `i16` | `i8`, `u8` |
| `i32` | `i8`, `i16`, `u8`, `u16` |
| `i64` | `i8`, `i16`, `i32`, `u8`, `u16`, `u32` |
| `isize` | `i8`, `i16`, `i32`, `u8`, `u16` |

`T(x)` with `x: T` is also accepted. Narrowing, sign changes and integer-to-float conversions are rejected. `usize` to `u64` and `u64` to `usize` are rejected too.

### Errors
- `NX0403`: the conversion is not in the table.

### Example
```nex check
fn widen(input: View<u8>) -> usize {
    let count = usize(input[0])
    return count + input.len
}

fn same(a: i64) -> i64 {
    return i64(a)
}
```

```nex fails=NX0403
fn narrow(n: usize) -> u8 {
    return u8(n)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `u32::from(x)` | `static_cast<std::uint32_t>(x)` | `static_cast` also narrows; Nex never does |

## indexing and ranges {status=checks group="Uses"}
```sig
v[i]   v[a..b]   for i in a..b
```
Indexes and range bounds are `usize`, and a `for` variable takes the type of its bounds.

Both bounds of a `for` range have one integer type. A literal bound takes the other's type, and two literal bounds give `usize`.

### Errors
- `NX0406`: an index that is not `usize`, or a constant index outside a fixed array.
- `NX0401`: range bounds of different types.

### Example
```nex check
fn sum(input: View<u8>) -> usize {
    var total: usize = 0
    for i in 0..input.len {
        total += usize(input[i])
    }
    return total
}
```

```nex fails=NX0406
fn pick(input: View<u8>, index: u8) -> u8 {
    return input[index]
}
```

## print {status=checks group="Uses"}
```sig
print(n)
```
Writes an integer of any type.

See [functions](functions.html#print).

### Example
```nex check
fn f(a: u8, b: i64) {
    print(a)
    print(b)
}
```

## checked_add {status=decided group="Named arithmetic"}
```sig
a.checked_add(b) -> Option<T>
```
Adds the two values and returns `.none` when the result does not fit.

Both values have the receiver's type `T`, and the result is at the target width. `250u8 + 10` is `.none`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.checked_add(b)    // Option<u8>
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.checked_add(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.checked_add(b)` | `std::optional` by hand | Same names as Rust |

## checked_sub {status=decided group="Named arithmetic"}
```sig
a.checked_sub(b) -> Option<T>
```
Subtracts the two values and returns `.none` when the result does not fit.

Both values have the receiver's type `T`, and the result is at the target width. `3u8 - 5` is `.none`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.checked_sub(b)    // Option<u8>
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.checked_sub(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.checked_sub(b)` | `std::optional` by hand | Same names as Rust |

## checked_mul {status=decided group="Named arithmetic"}
```sig
a.checked_mul(b) -> Option<T>
```
Multiplies the two values and returns `.none` when the result does not fit.

Both values have the receiver's type `T`, and the result is at the target width. `100u8 * 3` is `.none`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.checked_mul(b)    // Option<u8>
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.checked_mul(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.checked_mul(b)` | `std::optional` by hand | Same names as Rust |

## wrapping_add {status=decided group="Named arithmetic"}
```sig
a.wrapping_add(b) -> T
```
Adds the two values and returns the low bits of the result, read as two's complement for signed types.

Both values have the receiver's type `T`, and the result is at the target width. `250u8 + 10` is `4`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.wrapping_add(b)    // u8
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.wrapping_add(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.wrapping_add(b)` | `static_cast<T>(a + b)` for unsigned | Same names as Rust |

## wrapping_sub {status=decided group="Named arithmetic"}
```sig
a.wrapping_sub(b) -> T
```
Subtracts the two values and returns the low bits of the result, read as two's complement for signed types.

Both values have the receiver's type `T`, and the result is at the target width. `3u8 - 5` is `254`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.wrapping_sub(b)    // u8
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.wrapping_sub(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.wrapping_sub(b)` | `static_cast<T>(a - b)` for unsigned | Same names as Rust |

## wrapping_mul {status=decided group="Named arithmetic"}
```sig
a.wrapping_mul(b) -> T
```
Multiplies the two values and returns the low bits of the result, read as two's complement for signed types.

Both values have the receiver's type `T`, and the result is at the target width. `100u8 * 3` is `44`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.wrapping_mul(b)    // u8
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.wrapping_mul(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.wrapping_mul(b)` | `static_cast<T>(a * b)` for unsigned | Same names as Rust |

## saturating_add {status=decided group="Named arithmetic"}
```sig
a.saturating_add(b) -> T
```
Adds the two values and returns the nearest representable value.

Both values have the receiver's type `T`, and the result is at the target width. `250u8 + 10` is `255`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.saturating_add(b)    // u8
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.saturating_add(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.saturating_add(b)` | `std::add_sat(a, b)` (C++26) | Same names as Rust |

## saturating_sub {status=decided group="Named arithmetic"}
```sig
a.saturating_sub(b) -> T
```
Subtracts the two values and returns the nearest representable value.

Both values have the receiver's type `T`, and the result is at the target width. `3u8 - 5` is `0`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.saturating_sub(b)    // u8
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.saturating_sub(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.saturating_sub(b)` | `std::sub_sat(a, b)` (C++26) | Same names as Rust |

## saturating_mul {status=decided group="Named arithmetic"}
```sig
a.saturating_mul(b) -> T
```
Multiplies the two values and returns the nearest representable value.

Both values have the receiver's type `T`, and the result is at the target width. `100u8 * 3` is `255`. Decided in ADR 0021 ruling 14; the exact signature is from the operator proposal.

### Example
```nex
// Decided, not implemented. a and b are u8.
let r = a.saturating_mul(b)    // u8
```

```nex fails=NX0301
fn f(a: u8, b: u8) {
    _ = a.saturating_mul(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.saturating_mul(b)` | `std::mul_sat(a, b)` (C++26) | Same names as Rust |

## checked_neg {status=proposed group="Named arithmetic"}
```sig
a.checked_neg()
```
Negates, returning `.none` for the minimum of a signed type.

The operator proposal says the policies extend naturally to negation. It is for signed integers.

### Example
```nex
let r = a.checked_neg()
```

```nex fails=NX0301
fn f(a: i32) {
    _ = a.checked_neg()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.checked_neg()` | none |  |

## wrapping_neg {status=proposed group="Named arithmetic"}
```sig
a.wrapping_neg()
```
Negates, wrapping the minimum of a signed type to itself.

The operator proposal says the policies extend naturally to negation. It is for signed integers.

### Example
```nex
let r = a.wrapping_neg()
```

```nex fails=NX0301
fn f(a: i32) {
    _ = a.wrapping_neg()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.wrapping_neg()` | none |  |

## saturating_neg {status=proposed group="Named arithmetic"}
```sig
a.saturating_neg()
```
Negates, turning the minimum of a signed type into the maximum.

The operator proposal says the policies extend naturally to negation. It is for signed integers.

### Example
```nex
let r = a.saturating_neg()
```

```nex fails=NX0301
fn f(a: i32) {
    _ = a.saturating_neg()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a.saturating_neg()` | none |  |

## checked_div {status=proposed group="Division"}
```sig
a.checked_div(b) -> Option<T>
```
Divides, returning `.none` for a zero divisor or `MIN / -1`.

`7 / 3` gives `.some(2)`.

### Example
```nex
let r = a.checked_div(b)
```

```nex fails=NX0301
fn f(a: i32, b: i32) {
    _ = a.checked_div(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `checked_div` (some are unstable) | none |  |

## checked_rem {status=proposed group="Division"}
```sig
a.checked_rem(b) -> Option<T>
```
Takes the remainder, returning `.none` for a zero divisor.

A signed minimum modulo `-1` gives `.some(0)`.

### Example
```nex
let r = a.checked_rem(b)
```

```nex fails=NX0301
fn f(a: i32, b: i32) {
    _ = a.checked_rem(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `checked_rem` (some are unstable) | none |  |

## checked_div_exact {status=proposed group="Division"}
```sig
a.checked_div_exact(b) -> Option<T>
```
Divides, returning `.some` only when there is no remainder.

`7` by `3` is `.none` and `6` by `3` is `.some(2)`. A zero divisor and `MIN / -1` are `.none`.

### Example
```nex
let r = a.checked_div_exact(b)
```

```nex fails=NX0301
fn f(a: i32, b: i32) {
    _ = a.checked_div_exact(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `checked_div_exact` (some are unstable) | none |  |

## div_floor {status=proposed group="Division"}
```sig
a.div_floor(b) -> T
```
Divides, rounding toward negative infinity.

`-7` by `3` is `-3`. A zero divisor and `MIN / -1` trap.

### Example
```nex
let r = a.div_floor(b)
```

```nex fails=NX0301
fn f(a: i32, b: i32) {
    _ = a.div_floor(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `div_floor` (some are unstable) | none |  |

## div_ceil {status=proposed group="Division"}
```sig
a.div_ceil(b) -> T
```
Divides, rounding toward positive infinity.

`7` by `3` is `3`. `n.div_ceil(page)` counts pages without the overflow of `(n + page - 1) / page`.

### Example
```nex
let r = a.div_ceil(b)
```

```nex fails=NX0301
fn f(a: i32, b: i32) {
    _ = a.div_ceil(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `div_ceil` (some are unstable) | none |  |

## rem_euclid {status=proposed group="Division"}
```sig
a.rem_euclid(b) -> T
```
Gives a remainder from zero up to the magnitude of the divisor.

`-7` by `3` is `2`. A zero divisor traps, and `MIN` by `-1` is `0`.

### Example
```nex
let r = a.rem_euclid(b)
```

```nex fails=NX0301
fn f(a: i32, b: i32) {
    _ = a.rem_euclid(b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `rem_euclid` (some are unstable) | none |  |

## T.checked(x) {status=decided group="Conversions"}
```sig
T.checked(x) -> Option<T>
```
Converts an integer, returning `.none` when `T` cannot hold the value.

It never changes a value and never traps.

### Example
```nex
let small = u32.checked(length)      // .none when length does not fit
```

```nex fails=NX0301
fn f(n: usize) {
    _ = u32.checked(n)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `u32::try_from(n).ok()` | `std::in_range<T>(n)` | Returns `Option` |

## T.truncating(x) {status=decided group="Conversions"}
```sig
T.truncating(x) -> T
```
Converts an integer, keeping the low bits.

The low bits are read as two's complement when `T` is signed. It never traps.

### Example
```nex
out[0] = u8.truncating(value >> 24)
let bits = u32.truncating(delta)    // -1 becomes 0xFFFF_FFFF
```

```nex fails=NX0301
fn f(n: u32) {
    _ = u8.truncating(n)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `n as u8` | `static_cast<std::uint8_t>(n)` | Named, not a cast |

## T.checked(f) from float {status=decided group="Conversions"}
```sig
T.checked(f) -> Option<T>
```
Converts a float to an integer only when the value is exact and in range.

`.none` for a fraction, a value out of range, an infinity or NaN. Rounding is written first, and the rounding methods are not designed yet (ruling 41).

### Example
```nex
let n = u32.checked(f.round())
```

```nex fails=NX0301
fn f(x: f64) {
    _ = u32.checked(x)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `num_traits` or manual checks | manual |  |

## T.saturating(f) from float {status=decided group="Conversions"}
```sig
T.saturating(f) -> T
```
Converts a float, dropping the fraction and stopping at the limits.

NaN gives `0` (ruling 41).

### Example
```nex
let n = u32.saturating(f)
```

```nex fails=NX0301
fn f(x: f64) {
    _ = u32.saturating(x)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f as u32` | `std::saturate_cast` (C++26, integers only) | Same as Rust `as` |

## bitwise and {status=decided group="Bits and shifts"}
```sig
a & b     a &= b
```
Keeps the bits set in both operands.

Operands are fixed-width integers of one type; booleans and floats are excluded. A bit or shift operator mixed with arithmetic or with a different bit or shift operator needs parentheses. With `a = 0xAC` and `b = 0x3C` as `u8` the result is `0x2C`.

### Example
```nex
// Decided, not implemented.
let r = a & b
flags &= mask
```

```nex fails=NX0101
fn f(a: u8) -> u8 {
    return a & 1
}
```

## bitwise or {status=decided group="Bits and shifts"}
```sig
a | b     a |= b
```
Keeps the bits set in either operand.

Operands are fixed-width integers of one type; booleans and floats are excluded. A bit or shift operator mixed with arithmetic or with a different bit or shift operator needs parentheses. The same operands give `0xBC`.

### Example
```nex
// Decided, not implemented.
let r = a | b
flags |= mask
```

```nex fails=NX0102
fn f(a: u8) -> u8 {
    return a | 1
}
```

## bitwise xor {status=decided group="Bits and shifts"}
```sig
a ^ b     a ^= b
```
Keeps the bits set in exactly one operand.

Operands are fixed-width integers of one type; booleans and floats are excluded. A bit or shift operator mixed with arithmetic or with a different bit or shift operator needs parentheses. The same operands give `0x90`. At the start of a range bound `^` means from the end, so write `data[^(i ^ j)]`.

### Example
```nex
// Decided, not implemented.
let r = a ^ b
flags ^= mask
```

```nex fails=NX0102
fn f(a: u8) -> u8 {
    return a ^ 1
}
```

## complement {status=decided group="Bits and shifts"}
```sig
~a
```
Flips every bit of one integer.

Operands are fixed-width integers of one type; booleans and floats are excluded. A bit or shift operator mixed with arithmetic or with a different bit or shift operator needs parentheses. `~0xAC` on `u8` is `0x53`. The type must be known.

### Example
```nex
// Decided, not implemented.
let r = ~a
```

```nex fails=NX0101
fn f(a: u8) -> u8 {
    return ~a
}
```

## shift left {status=decided group="Bits and shifts"}
```sig
x << n     x <<= n
```
Shifts bits toward the high end, discarding those that leave.

A count at least as wide as the type traps at run time, and is a diagnostic in a constant. The count type is `usize` in the proposal, and it is an open question. `0x81 << 1` on `u8` is `0x02`, and `1 << 7` on `i8` is `-128`.

### Example
```nex
// Decided, not implemented.
let kind = (header >> 4) & 0x0F
```

```nex fails=NX0102
fn f(a: u8) -> u8 {
    return a << 1
}
```

## shift right {status=decided group="Bits and shifts"}
```sig
x >> n     x >>= n
```
Shifts bits toward the low end.

A count at least as wide as the type traps at run time, and is a diagnostic in a constant. The count type is `usize` in the proposal, and it is an open question. Unsigned shifts insert zeros and signed shifts copy the sign bit, so `-3 >> 1` is `-2`.

### Example
```nex
// Decided, not implemented.
let kind = (header >> 4) & 0x0F
```

```nex fails=NX0102
fn f(a: u8) -> u8 {
    return a >> 1
}
```

## checked_shl {status=proposed group="Bits and shifts"}
```sig
x.checked_shl(n) -> Option<T>
```
Shifts left, returning `.none` for an invalid count.

It checks the count only, so `0x81` shifted by one as `u8` is `.some(2)`.

### Example
```nex
let r = x.checked_shl(3)
```

```nex fails=NX0301
fn f(x: u8) {
    _ = x.checked_shl(1)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x.checked_shl(n)` | `std::rotl`, `std::rotr` for rotations |  |

## checked_shr {status=proposed group="Bits and shifts"}
```sig
x.checked_shr(n) -> Option<T>
```
Shifts right, returning `.none` for an invalid count.

It checks the count only.

### Example
```nex
let r = x.checked_shr(3)
```

```nex fails=NX0301
fn f(x: u8) {
    _ = x.checked_shr(1)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x.checked_shr(n)` | `std::rotl`, `std::rotr` for rotations |  |

## rotate_left {status=proposed group="Bits and shifts"}
```sig
x.rotate_left(n) -> T
```
Rotates bits left, keeping every bit.

The distance is taken modulo the width, so `0x81` rotated by one as `u8` is `0x03`.

### Example
```nex
let r = x.rotate_left(3)
```

```nex fails=NX0301
fn f(x: u8) {
    _ = x.rotate_left(1)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x.rotate_left(n)` | `std::rotl`, `std::rotr` for rotations |  |

## rotate_right {status=proposed group="Bits and shifts"}
```sig
x.rotate_right(n) -> T
```
Rotates bits right, keeping every bit.

The distance is taken modulo the width.

### Example
```nex
let r = x.rotate_right(3)
```

```nex fails=NX0301
fn f(x: u8) {
    _ = x.rotate_right(1)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x.rotate_right(n)` | `std::rotl`, `std::rotr` for rotations |  |

## minimum and maximum constants {status=proposed group="Uses"}
```sig
u32.max     u32.min
```
Constants for the limits of a type, which do not resolve today.

The reference lists `u32.max` as a naming example, and says a member the stubs do not describe does not resolve until a library slice defines it.

### Example
```nex
let limit = u32.max
```

```nex fails=NX0301
fn f() -> u32 {
    return u32.max
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `u32::MAX` | `std::numeric_limits<std::uint32_t>::max()` |  |
