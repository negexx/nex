# Number helpers

**Status:** proposed, not built · **Rating:** not rated; the catalogue calls the bit and endian operations Prototype and the rest Later. Nothing here binds the project unless an accepted decision record says so.

## What it is

Small operations on numbers: byte order, bit counting and rotation, reinterpretation, and functions such as `clamp` and `midpoint`. Operators and conversions are in [operators](../../language/operators.md).

## Nex

No method names are chosen for byte order yet. With the proposed [conversions](../../language/operators.md#conversions), a big-endian write is by hand:

```nex
fn put_u32_be(value: u32, edit out: ViewMut<u8>) {
    out[0] = u8.truncating(value >> 24)
    out[1] = u8.truncating(value >> 16)
    out[2] = u8.truncating(value >> 8)
    out[3] = u8.truncating(value)
}
```

## Rust

```rust
fn demo(value: u32, out: &mut [u8], level: i32) -> (u32, i32) {
    out[..4].copy_from_slice(&value.to_be_bytes());
    (value.count_ones(), level.clamp(0, 100))
}
```

## C++23

```cpp
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>

std::pair<int, int> demo(std::uint32_t value, unsigned char* out, int level) {
    const std::uint32_t big = std::endian::native == std::endian::little ? std::byteswap(value) : value;
    std::memcpy(out, &big, sizeof big);
    return {std::popcount(value), std::clamp(level, 0, 100)};
}
```

## Design

| Group | Operations | What to check |
|---|---|---|
| Bytes and bits (prototype) | `to_bits`, `f32.from_bits`, endian byte conversions, bit counts, leading and trailing zeros, rotates, bit reversal, byte swap, power-of-two tests | Restrict reinterpretation to valid representations. Never turn arbitrary bits into owners, references or enum cases |
| Arithmetic helpers (later) | `clamp`, `gcd`, `lcm`, `midpoint`, `lerp`, `hypot`, numeric constants | Extreme integer midpoints and numerical error |

Both rows are in the [feature catalogue](https://github.com/negexx/nex/blob/765a180/docs/language/features.md#text-numbers-and-time). Rotates are described in [operators](../../language/operators.md#shift-operators): they reduce the distance modulo the width. For an all-zero word, both zero counts return its width.

## Open

- The method names for byte order, and whether reads take a view or an array.
- Where numeric constants live, for example `u32.max`.
