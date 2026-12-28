---
title: Number helpers
module: Numbers and time
status: proposed
summary: Byte order, bit counting and rotation, reinterpretation, and functions such as clamp and midpoint.
order: 20
---
These are small operations on numbers. The feature catalogue calls the byte and bit operations Prototype and the arithmetic functions Later. None of them is built, and most have no chosen name or signature yet.

Each entry says whether the name comes from the sources. Entries marked "name not chosen" describe an operation that is listed without a spelling.

## Related operations

Operators and conversions are a separate design. ADR 0021 (accepted, not built) adds `T.checked`, `T.truncating`, `F.nearest`, the operators `&`, `|`, `^`, `~`, `<<`, `>>`, and the `checked_`, `wrapping_` and `saturating_` methods. It drops `overflowing_*`. Ordinary arithmetic overflow traps in every build mode. `u32.max` does not resolve today.

## Writing bytes by hand

No byte order method is named yet. With the decided conversions, a big-endian write is written out:

```nex
fn put_u32_be(value: u32, edit out: ViewMut<u8>) {
    out[0] = u8.truncating(value >> 24)
    out[1] = u8.truncating(value >> 16)
    out[2] = u8.truncating(value >> 8)
    out[3] = u8.truncating(value)
}
```

## Open

The method names for byte order, whether reads take a view or an array, and where numeric constants such as `u32.max` live.

## to_bits {status=proposed group="Reinterpretation"}
```sig
to_bits()
```
Returns the raw bit pattern of a number, for example the bits of a float as an integer.

The receiver types and result types are not written. Reinterpretation is limited to valid representations. Nothing may turn arbitrary bits into owners, references or enum cases.

### Returns
An integer with the same bits.

### Cost
Not specified.

### Example
```nex
fn sign_bit(x: f32) -> bool {
    return (x.to_bits() >> 31) != 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f32::to_bits` | `std::bit_cast<std::uint32_t>(x)` | `bit_cast` works on any same-size trivially copyable types |

## f32.from_bits {status=proposed group="Reinterpretation"}
```sig
f32.from_bits(bits)
```
Builds an `f32` from a 32-bit pattern.

The parameter type is not written; a `u32` is implied by the width. Every pattern is a float, so nothing can fail. Whether NaN payloads are preserved is not specified.

### Parameters
- `bits`: the pattern.

### Returns
The float with those bits.

### Cost
Not specified.

### Example
```nex
fn one() -> f32 {
    return f32.from_bits(0x3F80_0000)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f32::from_bits` | `std::bit_cast<float>(bits)` | Same idea |

## byte order conversion {status=proposed group="Bytes"}
```sig
// name and signature not chosen
```
Converts between a number and its bytes in big-endian or little-endian order.

Method names, and whether reading takes a view or an array, are open. Nex source never takes a wire layout from the native representation.

### Returns
Not specified.

### Cost
Not specified.

### Example
The spelled-out form that works with decided operators:

```nex
fn read_u16_be(bytes: View<u8>) -> u16 {
    return (u16(bytes[0]) << 8) | u16(bytes[1])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `to_be_bytes`, `from_be_bytes`, `to_le_bytes` | `std::byteswap` with `std::endian` | C++ has no direct number-to-bytes call |

## byte swap {status=proposed group="Bytes"}
```sig
// name not chosen
```
Reverses the order of the bytes of an integer.

It is listed with the prototype operations. Name, receiver types and signature are not written.

### Returns
The integer with its bytes reversed.

### Example
Written with shifts for a `u16`:

```nex
fn swap16(x: u16) -> u16 {
    return (x << 8) | (x >> 8)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `swap_bytes` | `std::byteswap` | Both work on integers only |

## population count {status=proposed group="Bits"}
```sig
// name not chosen
```
Counts the bits that are set in an integer.

The sources list bit counts and give no method name.

### Returns
The number of one bits.

### Example
The operation written as a loop, for `u32`:

```nex
fn ones(value: u32) -> u32 {
    var x = value
    var count = u32(0)
    for x != 0 {
        x &= x - 1
        count += 1
    }
    return count
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `count_ones` | `std::popcount` | C++ accepts unsigned types only |

## leading zero count {status=proposed group="Bits"}
```sig
// name not chosen
```
Counts the zero bits above the highest set bit.

For an all-zero word it returns the width. The method name is not chosen.

### Returns
A count from 0 to the width.

### Example
Proposed spelling is absent, so a loop shows the rule:

```nex
fn lead8(value: u8) -> u32 {
    var x = value
    var n = u32(8)
    for x != 0 {
        x >>= 1
        n -= 1
    }
    return n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `leading_zeros` | `std::countl_zero` | Both also return the width for zero |

## trailing zero count {status=proposed group="Bits"}
```sig
// name not chosen
```
Counts the zero bits below the lowest set bit.

For an all-zero word it returns the width. The method name is not chosen.

### Returns
A count from 0 to the width.

### Example
```nex
fn trail8(value: u8) -> u32 {
    var x = value
    if x == 0 {
        return 8
    }
    var n = u32(0)
    for (x & 1) == 0 {
        x >>= 1
        n += 1
    }
    return n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `trailing_zeros` | `std::countr_zero` | Same result for zero |

## rotate_left {status=proposed group="Bits"}
```sig
fn rotate_left(n) -> T
```
Rotates the bits left by `n`, moving bits off the top back in at the bottom.

Every bit is kept and the distance is reduced modulo the width. Rotating `0x81` as `u8` left by one gives `0x03`, and by eight gives `0x81`. The type of `n` is not stated for rotation; shift counts are proposed as `usize`.

### Parameters
- `n`: the distance.

### Returns
The rotated value, same type.

### Cost
Not specified.

### Example
```nex
fn mix(x: u32) -> u32 {
    return x ^ x.rotate_left(13)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `rotate_left(n: u32)` | `std::rotl(x, n)` | C++ rotates the other way for a negative count |

## rotate_right {status=proposed group="Bits"}
```sig
fn rotate_right(n) -> T
```
Rotates the bits right by `n`, moving bits off the bottom back in at the top.

The distance is reduced modulo the width, and every bit is kept.

### Parameters
- `n`: the distance.

### Returns
The rotated value, same type.

### Cost
Not specified.

### Example
```nex
fn back(x: u32) -> u32 {
    return x.rotate_right(13)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `rotate_right` | `std::rotr` | Same operation |

## bit reversal {status=proposed group="Bits"}
```sig
// name not chosen
```
Reverses the order of all bits in an integer.

Listed with the prototype operations; name and signature are not written.

### Returns
The value with bit 0 moved to the top, and so on.

### Example
For `u8`, written by hand:

```nex
fn reverse8(value: u8) -> u8 {
    var x = value
    var r = u8(0)
    for i in 0..8 {
        r = (r << 1) | (x & 1)
        x >>= 1
    }
    return r
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `reverse_bits` | No standard function | C++ code writes its own |

## power of two test {status=proposed group="Bits"}
```sig
// name not chosen
```
Tells whether an integer is a power of two.

Name and signature are not written. Whether signed types have it is not specified.

### Returns
A `bool`.

### Example
```nex
fn is_power(x: u32) -> bool {
    return x != 0 && (x & (x - 1)) == 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `is_power_of_two` | `std::has_single_bit` | Both are for unsigned types |

## clamp {status=later group="Arithmetic"}
```sig
clamp(low, high)
```
Limits a value to a range.

The signature is not written, and so is the behaviour when `low` is greater than `high`. It is a Later helper.

### Parameters
- `low` and `high`: the bounds.

### Returns
`low`, `high` or the value.

### Example
```nex
fn percent(level: i32) -> i32 {
    return level.clamp(0, 100)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Ord::clamp` | `std::clamp` | Rust panics and C++ is undefined when `high < low` |

## gcd {status=later group="Arithmetic"}
```sig
gcd(a, b)
```
Returns the greatest common divisor of two integers.

Signature, negative inputs and `gcd(0, 0)` are not specified.

### Returns
Not specified in detail.

### Example
```nex
fn ratio(w: u32, h: u32) -> u32 {
    return gcd(w, h)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Not in the standard library | `std::gcd` | C++ takes absolute values and is undefined if they do not fit |

## lcm {status=later group="Arithmetic"}
```sig
lcm(a, b)
```
Returns the least common multiple of two integers.

Signature and overflow handling are not specified. A result can be far larger than the inputs.

### Returns
Not specified in detail.

### Example
```nex
fn period(a: u32, b: u32) -> u32 {
    return lcm(a, b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Not in the standard library | `std::lcm` | C++ is undefined if the result does not fit |

## midpoint {status=later group="Arithmetic"}
```sig
midpoint(a, b)
```
Returns the value halfway between two numbers.

The proposal asks to check the extreme integer cases, where `(a + b) / 2` overflows. Rounding direction and signature are not specified.

### Returns
The midpoint.

### Example
```nex
fn middle(lo: u64, hi: u64) -> u64 {
    return midpoint(lo, hi)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `u64::midpoint` | `std::midpoint` | C++ rounds integers toward the first argument, Rust rounds unsigned down |

## lerp {status=later group="Arithmetic"}
```sig
lerp(a, b, t)
```
Interpolates linearly between `a` and `b` by the factor `t`.

The proposal asks to check numerical error. Types, the formula and behaviour outside 0 to 1 are not specified.

### Returns
The interpolated value.

### Example
```nex
fn fade(from: f32, to: f32, t: f32) -> f32 {
    return lerp(from, to, t)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| No stable standard method | `std::lerp` | C++ guarantees the exact endpoints |

## hypot {status=later group="Arithmetic"}
```sig
hypot(x, y)
```
Returns the length of the hypotenuse of a right triangle with sides `x` and `y`.

The proposal asks to check numerical error. Signature and special values are not specified.

### Returns
The length.

### Example
```nex
fn distance(dx: f64, dy: f64) -> f64 {
    return hypot(dx, dy)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f64::hypot` | `std::hypot` | C++ also has a three-argument form |

## numeric constants {status=later group="Constants"}
```sig
// names and location not chosen
```
Named values such as the largest integer of a type.

Where they live, for example `u32.max`, is open. `u32.max` does not resolve today, and `nex check` rejects it until a library slice defines it.

### Example
```nex
const ANSWERS: u32 = u32.max
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `u32::MAX`, `std::f64::consts::PI` | `std::numeric_limits<std::uint32_t>::max()`, `std::numbers::pi` | Nex has not chosen a spelling |
