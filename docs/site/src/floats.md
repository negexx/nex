---
title: Floats
module: Primitive types
status: partly
summary: The `f32` and `f64` types, their operators and the planned conversions.
order: 20
---
`f32` and `f64` are binary floating point. Both are `Copy`. Neither is `Ordered`, because NaN needs a deliberate ordering policy. Reassociation and relaxed approximations need explicit permission, and cross-platform bit identity is not claimed.

There is no implicit conversion, neither between the two float types nor between floats and integers. An integer literal where a float is expected is rejected.

## Division and remainder by zero

The sources disagree here. The reference's trap table says `/` and `%` trap on a zero divisor without naming a type. The operator proposal recommends limiting that rule to integers and keeping IEEE 754 results for floats, and `nex check` accepts `const x = 1.0 / 0.0`. No accepted record decides the float case. Nothing runs yet, so no behaviour is confirmed.

## float literals {status=checks group="Literals"}
```sig
1.5   2.5e-3   1e9   1_000.5
```
A float literal takes `f32` or `f64` from its context and is rounded to the nearest value.

A float needs a digit on both sides of the point, so `1.` and `.5` do not parse, and `1e9` is a float. A loss of precision is accepted, but the rounded value must be finite. A literal where nothing expects a type, as in `_ = 1.5`, is an `f64`. Ruling 23 decides that an unannotated `let` with a float literal will be an `f64`.

### Errors
- `NX0405`: an unannotated binding.
- `NX0403`: the value rounds to infinity.
- `NX0401`: a float literal where an integer is expected.

### Example
```nex check
fn scaled(x: f32) -> f32 {
    let half: f32 = 0.1
    return x * 2.5 + half
}
```

```nex fails=NX0405
fn untyped() {
    let x = 0.5
}
```

```nex fails=NX0403
fn too_large() -> f32 {
    return 1e39
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `0.5` is `f64` by default | `0.5f` is `float`, `0.5` is `double` | Nex picks from context |

## addition (a + b) {status=checks group="Arithmetic"}
```sig
a + b
```
Applies addition to two floats of one type.

Both operands have one float type, and `f32` with `f64` is rejected. The reference defines no rounding mode beyond the documented evaluation rules.

### Errors
- `NX0401`: mixed types.

### Example
```nex check
fn f(a: f64, b: f64) -> f64 {
    return a + b
}
```

```nex fails=NX0401
fn f(a: f32, b: f64) -> f64 {
    return a + b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a + b` | `a + b`, or `std::fmod` for remainder | C++ promotes `float` to `double`; Nex rejects the mix |

## subtraction (a - b) {status=checks group="Arithmetic"}
```sig
a - b
```
Applies subtraction to two floats of one type.

Both operands have one float type, and `f32` with `f64` is rejected. The reference defines no rounding mode beyond the documented evaluation rules.

### Errors
- `NX0401`: mixed types.

### Example
```nex check
fn f(a: f64, b: f64) -> f64 {
    return a - b
}
```

```nex fails=NX0401
fn f(a: f32, b: f64) -> f64 {
    return a - b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a - b` | `a - b`, or `std::fmod` for remainder | C++ promotes `float` to `double`; Nex rejects the mix |

## multiplication (a * b) {status=checks group="Arithmetic"}
```sig
a * b
```
Applies multiplication to two floats of one type.

Both operands have one float type, and `f32` with `f64` is rejected. The reference defines no rounding mode beyond the documented evaluation rules.

### Errors
- `NX0401`: mixed types.

### Example
```nex check
fn f(a: f64, b: f64) -> f64 {
    return a * b
}
```

```nex fails=NX0401
fn f(a: f32, b: f64) -> f64 {
    return a * b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a * b` | `a * b`, or `std::fmod` for remainder | C++ promotes `float` to `double`; Nex rejects the mix |

## division (a / b) {status=checks group="Arithmetic"}
```sig
a / b
```
Applies division to two floats of one type.

See the note on zero divisors above. Both operands have one float type, and `f32` with `f64` is rejected. The reference defines no rounding mode beyond the documented evaluation rules.

### Errors
- `NX0401`: mixed types.

### Example
```nex check
fn f(a: f64, b: f64) -> f64 {
    return a / b
}
```

```nex fails=NX0401
fn f(a: f32, b: f64) -> f64 {
    return a / b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a / b` | `a / b`, or `std::fmod` for remainder | C++ promotes `float` to `double`; Nex rejects the mix |

## remainder (a % b) {status=checks group="Arithmetic"}
```sig
a % b
```
Applies remainder to two floats of one type.

The remainder truncates like `fmod`, so `-7.5 % 2.0` is `-1.5` in constant evaluation. Both operands have one float type, and `f32` with `f64` is rejected. The reference defines no rounding mode beyond the documented evaluation rules.

### Errors
- `NX0401`: mixed types.

### Example
```nex check
fn f(a: f64, b: f64) -> f64 {
    return a % b
}
```

```nex fails=NX0401
fn f(a: f32, b: f64) -> f64 {
    return a % b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `a % b` | `a % b`, or `std::fmod` for remainder | C++ promotes `float` to `double`; Nex rejects the mix |

## negation (-a) {status=checks group="Arithmetic"}
```sig
-a
```
Flips the sign of a float.

Unary `-` applies to floats and signed integers.

### Example
```nex check
fn f(a: f64) -> f64 {
    return -a
}
```

## add and assign (a += b) {status=checks group="Arithmetic"}
```sig
place += expression
```
Updates a mutable float place with `+`.

The place is read before the right side runs.

### Errors
- `NX0207`: not mutable.

### Example
```nex check
fn f(a: f64) -> f64 {
    var x = a
    x += 2.0
    return x
}
```

```nex fails=NX0207
fn f(a: f64) {
    a += 2.0
}
```

## subtract and assign (a -= b) {status=checks group="Arithmetic"}
```sig
place -= expression
```
Updates a mutable float place with `-`.

The place is read before the right side runs.

### Errors
- `NX0207`: not mutable.

### Example
```nex check
fn f(a: f64) -> f64 {
    var x = a
    x -= 2.0
    return x
}
```

```nex fails=NX0207
fn f(a: f64) {
    a -= 2.0
}
```

## multiply and assign (a *= b) {status=checks group="Arithmetic"}
```sig
place *= expression
```
Updates a mutable float place with `*`.

The place is read before the right side runs.

### Errors
- `NX0207`: not mutable.

### Example
```nex check
fn f(a: f64) -> f64 {
    var x = a
    x *= 2.0
    return x
}
```

```nex fails=NX0207
fn f(a: f64) {
    a *= 2.0
}
```

## divide and assign (a /= b) {status=checks group="Arithmetic"}
```sig
place /= expression
```
Updates a mutable float place with `/`.

The place is read before the right side runs.

### Errors
- `NX0207`: not mutable.

### Example
```nex check
fn f(a: f64) -> f64 {
    var x = a
    x /= 2.0
    return x
}
```

```nex fails=NX0207
fn f(a: f64) {
    a /= 2.0
}
```

## remainder and assign (a %= b) {status=checks group="Arithmetic"}
```sig
place %= expression
```
Updates a mutable float place with `%`.

The place is read before the right side runs.

### Errors
- `NX0207`: not mutable.

### Example
```nex check
fn f(a: f64) -> f64 {
    var x = a
    x %= 2.0
    return x
}
```

```nex fails=NX0207
fn f(a: f64) {
    a %= 2.0
}
```

## comparisons {status=checks group="Comparison"}
```sig
==  !=  <  <=  >  >=
```
Compare two floats of one type and give `bool`.

`<` on floats is allowed in non-generic code, although `f64` is not `Ordered`. How NaN compares is not specified beyond that floats need a deliberate ordering policy.

### Errors
- `NX0401`: different types.

### Example
```nex check
fn f(a: f64, b: f64) -> bool {
    return a < b || a == b
}
```

```nex fails=NX0401
fn f(a: f64, b: u8) -> bool {
    return a < b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `PartialOrd` and `PartialEq` | `std::partial_ordering` | Nex has no comparison traits for floats |

## not Ordered {status=checks group="Comparison"}
```sig
T: Ordered
```
A float does not satisfy `Ordered`, so it cannot be used with an ordered generic.

See [constraints](constraints.html). `Ordered` user types are decided, and `f32` and `f64` stay unordered.

### Example
```nex fails=NX0601
fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}

fn f(a: f64, b: f64) -> f64 {
    return min(a, b)
}
```

## constant floats {status=checks group="Literals"}
```sig
const x: f64 = 1.5 * 2.0
```
A float constant is evaluated while checking, and the checker does not reject infinity or NaN results of arithmetic.

Only a literal that itself overflows is rejected. The reference does not state whether an infinite or NaN constant is intended.

### Example
```nex check
const h: f64 = 1.5e308
const i: f64 = h * 10.0
const n: f64 = 0.0 / 0.0
```

## conversion T(x) {status=checks group="Conversions"}
```sig
f64(x)
```
Only the identity conversion of a float is accepted today.

`f32` to `f64` keeps every value, yet it is not in the reference's conversion table and is rejected. Integer and float types never convert through `T(x)`.

### Errors
- `NX0403`.

### Example
```nex check
fn f(a: f32) -> f32 {
    return f32(a)
}
```

```nex fails=NX0403
fn f(a: f32) -> f64 {
    return f64(a)
}
```

```nex fails=NX0403
fn f(a: u8) -> f64 {
    return f64(a)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f64::from(x)` | `static_cast<double>(x)` | Nex accepts fewer |

## F.nearest(n) from integer {status=decided group="Conversions"}
```sig
f64.nearest(n)
```
Rounds an integer to the nearest float, ties to even.

It never traps. `usize` follows the target width.

### Example
```nex
// Not built.
let mean = f64.nearest(total) / f64.nearest(length)
```

```nex fails=NX0301
fn f(n: u64) {
    _ = f64.nearest(n)
}
```

## f32.nearest(x) from f64 {status=decided group="Conversions"}
```sig
f32.nearest(x)
```
Narrows an `f64` to the nearest `f32`.

Decided in ruling 41.

### Example
```nex
// Not built.
let small = f32.nearest(big)
```

```nex fails=NX0301
fn f(n: f64) {
    _ = f32.nearest(n)
}
```

## round {status=proposed group="Conversions"}
```sig
f.round()
```
Rounding to a whole value, which is not designed.

Ruling 41 writes `u32.checked(f.round())`, and its open points say the float rounding methods are not designed.

### Example
```nex
// Not built.
let n = u32.checked(f.round())
```

```nex fails=NX0301
fn f(x: f64) {
    _ = x.round()
}
```

## converting to an integer {status=decided group="Conversions"}
```sig
T.checked(f)      T.saturating(f)
```
Floats convert to integers by name only.

See [integers](integers.html#t-checked-f-from-float). `checked` gives `.none` for a fraction, out of range, infinity or NaN. `saturating` drops the fraction, stops at the limits and gives 0 for NaN.

### Example
```nex
// Decided, not implemented.
let a = u32.checked(f)
let b = u32.saturating(f)
```

```nex fails=NX0403
fn f(a: f64) -> i32 {
    return i32(a)
}
```

## print and expect.equal {status=checks group="Uses"}
```sig
print(x)      expect.equal(a, b)
```
Neither accepts a float today.

See [functions](functions.html).

### Errors
- `NX0401`.

### Example
```nex fails=NX0401
fn f(a: f64) {
    print(a)
}
```

```nex fails=NX0401
test "floats" {
    expect.equal(1.0, 1.0)
}
```
