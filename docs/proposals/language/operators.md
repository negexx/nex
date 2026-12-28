# Arithmetic, conversions and bit operations

**Status:** conversions and bit operations accepted, not built; method spellings proposed · **Rating:** not rated · **Decided:** named conversions and bit operators, `overflowing_*` dropped ([ADR 0021](../../decisions/0021-feature-audit-rulings.md), rulings 14 and 41). Nothing here binds the project unless an accepted decision record says so.

## What it is

Keep ordinary integer arithmetic trapping in every build. Give wrapping, saturation and recoverable failure names on integer types. Give narrowing and sign-changing conversions names too. Give AND, OR, XOR, complement and shifts familiar operators, and require parentheses where they mix with other operators. Reserve new punctuation for operations that frequently combine in expressions. This note records recommendations for discussion. The owner adopted its conversions and bit operations on 23 December 2026 and dropped `overflowing_*` ([decision 14](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). [ADR 0021](../../decisions/0021-feature-audit-rulings.md) (accepted) records it. A reference change and checker work are still needed, and nothing here is implemented. Examples marked proposed describe future behavior. This note was written against origin/main at `7b0ecf5`.

## Nex

```nex
// Proposed. All three expressions have an explicit purpose.
let end = offset + length
let next = state.wrapping_mul(multiplier).wrapping_add(increment)
let kind = (header >> 4) & 0x0F
```

## Rust

```rust
// state, multiplier and increment are u32; header is u16.
fn demo(offset: usize, length: usize, state: u32, multiplier: u32, increment: u32, header: u16) -> (usize, u32, u16) {
    let end = offset + length;  // panics in debug builds, wraps in release by default
    let next = state.wrapping_mul(multiplier).wrapping_add(increment);
    let kind = (header >> 4) & 0x0F;
    (end, next, kind)
}
```

## C++23

```cpp
#include <cstddef>
#include <cstdint>
#include <tuple>

auto demo(std::size_t offset, std::size_t length, std::uint32_t state, std::uint32_t multiplier,
          std::uint32_t increment, std::uint16_t header) {
    const std::size_t end = offset + length;  // wraps silently
    const std::uint32_t next = state * multiplier + increment;
    const auto kind = static_cast<std::uint16_t>((header >> 4) & 0x0F);
    return std::tuple{end, next, kind};
}
```

## Design

The first expression assumes a valid range. When a length comes from untrusted input, use a guard or `offset.checked_add(length)` and handle failure. The second expression intentionally cycles through a fixed width. The third extracts a field without changing its type.

### What already exists

- The [language overview](../../../Nex.md#data-representation-and-arithmetic) specifies trapping ordinary arithmetic in every build. The [feature catalogue](../../language/features.md#text-numbers-and-time) names four alternative policies. Their method spellings and result types below are proposals.
- The [grammar](../../language/reference.md#expressions) accepts unary `-`, binary `+ - * / %` and the corresponding [compound assignments](../../language/reference.md#statements). The [operand checker](../../../compiler/analysis/operators.cpp) requires matching numeric types. A literal can take its type from context. A typed `u8` plus a typed `u16` needs explicit widening. Negating an unsigned variable is invalid.
- The [constant evaluator](../../../compiler/analysis/constants.cpp) checks each typed integer operation. In `const n: u8 = 200 + 100 - 100`, the first addition fails with `NX0702`. A single out-of-range literal such as `256` for `u8` is `NX0403`. An untyped `const` is evaluated exactly and checked at each use, so `const c = 300` fails only where `c` is used as a `u8`. Bare literals differ. Where nothing expects a type, as in a comparison, they are `i64`, or `u64` when one does not fit (decision 23 makes the type `i64` whatever the value), so `comptime assert(9223372036854775807 + 1 > 0)` is `NX0702`. See [overflow and constants](../../language/reference.md#overflow-and-constants).
- The [current punctuation rules](../../language/reference.md#punctuation-tokens) omit bitwise and shift operators. The checker also rejects `a +% b` and `a.wrapping_add(b)`. Acceptance of a runtime expression by `nex check` establishes no native execution behavior. The [roadmap](../../roadmap.md#slice-sequence) separates checking, interpretation and native execution.

### Integer arithmetic

**Proposed API.** Let `T` be the receiver's integer type and `W` its target bit width. Arguments to arithmetic methods have type `T`. Keep the same literal and conversion rules as ordinary operators. Use the target width for `usize` and `isize`, even when the compiler runs on a different host.

| Policy | Addition | Subtraction | Multiplication | Result for two `u8` values, 250 and 10, added |
|---|---|---|---|---|
| Ordinary | `a + b` | `a - b` | `a * b` | Trap at runtime; compile error where literals and constants alone show it (decision 8) |
| Recoverable | `a.checked_add(b)` | `a.checked_sub(b)` | `a.checked_mul(b)` | `.none` |
| Wrapping | `a.wrapping_add(b)` | `a.wrapping_sub(b)` | `a.wrapping_mul(b)` | `4` |
| Saturating | `a.saturating_add(b)` | `a.saturating_sub(b)` | `a.saturating_mul(b)` | `255` |

- `checked_*` returns `Option<T>`. A representable result, including zero, is `.some(value)`. Use a typed application error when the caller needs to distinguish causes.
- `wrapping_*` returns the low `W` bits, interpreted as two's complement for signed types. Adding one to the largest `i8` gives `-128`. `saturating_*` clamps the mathematical result to the nearest representable value.
- Keep unary `-` for signed integers and floats. Negating the minimum signed integer overflows. For signed integers the same policies extend naturally to `checked_neg()`, `wrapping_neg()` and `saturating_neg()`.

Prefer compiler-recognized members in freestanding `core`. Nex [method lookup](../../language/reference.md#name-lookup) does not turn an imported free function into a method. A primitive member can express wrapping without evaluating a trapping addition first. Permit these pure operations in required constants once their operand widths are known.

#### Why defer extra arithmetic operators?

[Zig](https://ziglang.org/documentation/master/#Operators) makes a modular recurrence compact with `state *% factor +% delta`. [Rust's integer methods](https://doc.rust-lang.org/std/primitive.u32.html#method.wrapping_add) spell out the policy and also accommodate optional results and overflow flags. [C++](https://eel.is/c++draft/basic.fundamental) ties modular arithmetic to the unsigned operation type, which would make an accidental overflow in a Nex buffer size easy to miss.

For Nex, the strongest case for `+%`, `-%` and `*%` is a long expression in which every intermediate result wraps. Revisit them if representative code repeatedly obscures grouping or duplicates a complex assignment target. Compare the same algorithm with methods, intermediate names and operators. Avoid introducing both spellings by default. An operator and a recognized method can both lower to one [LLVM integer add](https://llvm.org/docs/LangRef.html#add-instruction) without no-wrap flags. Actual Nex performance remains unmeasured.

### Conversions

**Current rule.** `T(x)` accepts only a conversion that keeps every value on every target. A [narrowing, sign-changing or integer-to-float conversion](../../language/reference.md#narrowing-and-sign-changing-conversions) is rejected with `NX0403`. Keep that meaning for `T(x)`.

**Proposed.** Name the other conversions on the target type. Without them a program can read a big-endian number but cannot write one, because `u8(value >> 24)` narrows.

| Conversion | Source | Result |
|---|---|---|
| `T.checked(x)` | Any integer type | `Option<T>`: `.some` when `T` can hold the value, `.none` otherwise |
| `T.truncating(x)` | Any integer type | `T`, keeping the low `W` bits and reading them as two's complement when `T` is signed |
| `F.nearest(x)`, where `F` is `f32` or `f64` | Any integer type | The nearest value of `F`, ties to even |

```nex
// Proposed. value is u32, delta is i32, total is u64 and length is usize.
out[0] = u8.truncating(value >> 24)        // the high byte
let bits = u32.truncating(delta)           // -1 becomes 0xFFFF_FFFF
let small = u32.checked(length)            // .none when length does not fit
let mean = f64.nearest(total) / f64.nearest(length)
```

- None of the three traps. `T.checked` never changes a value. `truncating` and `nearest` can, and their names say so.
- `W`, `usize` and `isize` follow the target width, as for arithmetic.
- There is no `as` and no implicit conversion.
- The `NX0403` message for a rejected `T(x)` should name these forms.
- Float-to-integer conversion is by name ([decision 41](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)): `T.checked(f)` gives `.none` for a fraction, a value out of range, an infinity or NaN; `T.saturating(f)` drops the fraction, stops at the limits and gives 0 for NaN. Rounding is written first, as in `u32.checked(f.round())`. `f32.nearest(x)` narrows `f64`.
- The constant evaluator accepts only `T(x)` calls today, so these need support in required constants.

### Division and remainder

**Recommendation.** Carry the current [constant semantics](../../../tests/unit/analysis_constants_test.cpp) through to execution. Integer `/` truncates toward zero. A nonzero `%` result has the dividend's sign. For a representable quotient, the mathematical identity is `a = (a / b) * b + a % b`.

| Signed inputs | `a / b` | `a % b` | `a.div_floor(b)` | `a.div_ceil(b)` | `a.rem_euclid(b)` |
|---|---:|---:|---:|---:|---:|
| `7, 3` | 2 | 1 | 2 | 3 | 1 |
| `-7, 3` | -2 | -1 | -3 | -2 | 2 |
| `7, -3` | -2 | 1 | -3 | -2 | 1 |
| `-7, -3` | 2 | -1 | 2 | 3 | 2 |

**Proposed methods.** Floor and ceiling round the mathematical quotient toward negative and positive infinity respectively. Use `n.div_ceil(page_size)` for a page count. The common expression `(n + page_size - 1) / page_size` can overflow before division. Euclidean remainder is in the interval from zero inclusive to the divisor's mathematical magnitude exclusive. It works even when that magnitude cannot fit in `T`.

| Integer case | Ordinary result | Recoverable result |
|---|---|---|
| Zero divisor | `/`, `%`, `div_floor`, `div_ceil` and `rem_euclid` trap | `checked_div`, `checked_rem` and `checked_div_exact` return `.none` |
| Signed minimum divided by `-1` | Quotient operations trap | `checked_div` and `checked_div_exact` return `.none` |
| Signed minimum modulo `-1` | `%` and `rem_euclid` yield `0` | `checked_rem` returns `.some(0)` |
| `7` divided by `3` | `2`, remainder `1` | `checked_div` returns `.some(2)`, `checked_div_exact` returns `.none` |
| `6` divided by `3` | `2`, remainder `0` | `checked_div_exact` returns `.some(2)` |

The [exact integer evaluator](../../../compiler/analysis/integer.cpp) already computes the remainder independently. For `i8`, `-128 / -1` exceeds the range while `-128 % -1` is zero. Preserve that distinction. [LLVM signed remainder](https://llvm.org/docs/LangRef.html#srem-instruction) has undefined behavior for this pair. A native implementation needs to handle it before executing that instruction. Do not copy [Rust's panic on both operations](https://doc.rust-lang.org/reference/expressions/operator-expr.html#overflow) accidentally.

**Floating point needs a separate rule.** The current [trap table](../../language/reference.md#traps-and-runtime-failure) says zero divisors trap without qualifying the type. The constant tests accept `1.0 / 0.0` as positive infinity and `-7.5 % 2.0` as `-1.5`. Recommend explicitly limiting the integer trap rule to integers. For floats, preserve IEEE 754 division and truncating `fmod`-style remainder, including NaN for `0.0 / 0.0` and remainder by zero. Leave NaN payload guarantees and relaxed floating-point optimizations to a separate decision.

### Bitwise operators

**Proposed.** Operate on fixed-width integer bit patterns. Both binary operands must have the same type after contextual literal typing. Preserve width and signedness. Exclude booleans, floats, enums and pointers. For operations whose answer depends on width, require a concrete integer type from the operand or the surrounding context. Avoid guessing a width for an untyped complement.

| Operation | Expression | Assignment | With `a = 0xAC`, `b = 0x3C` as `u8` |
|---|---|---|---|
| AND | `a & b` | `a &= b` | `0x2C` |
| OR | `a \| b` | `a \|= b` | `0xBC` |
| XOR | `a ^ b` | `a ^= b` | `0x90` |
| Complement | `~a` | — | `0x53` |

```nex
// Proposed. All masks and flags are u8.
let enabled = (flags & mask) != 0
flags |= mask
flags &= ~mask
flags ^= mask
```

Evaluate both operands left to right. Keep `!`, `&&` and `||` for boolean logic. Only short-circuit boolean operators may skip the right operand here. Use named operations for rotations, population count, leading and trailing zeros, bit reversal and byte swapping. For an all-zero word, both zero counts should return its width.

### Shift operators

**Proposed.** Use `<<`, `>>`, `<<=` and `>>=`. The left operand determines the result type and width. A shift count measures a distance, so allow a different type from the word. Recommend `usize` for counts to match indexing and let a literal take that type. A typed `u8` count needs `usize(count)`. A negative literal cannot be a `usize`.

| Rule | Example | Outcome |
|---|---|---|
| Left shift inserts zeros and discards bits beyond the width | `0x81 << 1` on `u8` | `0x02` |
| Left shift can set the sign bit | `1 << 7` on `i8` | `-128` |
| Unsigned right shift inserts zeros | `0x81 >> 1` on `u8` | `0x40` |
| Signed right shift copies the sign bit | `-3 >> 1` on `i8` | `-2`, while `-3 / 2` is `-1` |
| A zero count preserves the word | `x << 0` or `x >> 0` | `x` |
| Counts at least `W` are invalid | `x << 8` or `x >> 9` on `u8` | Trap at runtime, diagnostic in a required constant |

The distinction is deliberate. A shift moves bits within a word. Multiplication computes a number. For `x: u8 = 0x81`, `x << 1` produces `2` and `x * 2` overflows. For sizes and capacities use arithmetic or `checked_mul`. For packing fields use shifts and masks. A caller that needs a **lossless** shift needs a separate guarantee.

- `x.checked_shl(n)` and `x.checked_shr(n)` return `.none` for an invalid count and `.some(shifted)` otherwise. They check the count only. For example, shifting `0x81` left by one as `u8` returns `.some(2)`.
- `x.rotate_left(n)` and `x.rotate_right(n)` preserve every bit and reduce the distance modulo `W`. Rotating `0x81` left by one as `u8` returns `0x03`. Rotating by eight returns `0x81`.
- Defer a separate logical right shift on signed values, masked shift operators and a lossless shift API until a workload needs them. Use unsigned words for binary formats.

Check the full count before any narrowing. For example, narrowing `256` to an eight-bit count first would incorrectly turn an invalid shift into a shift by zero. A CPU's masking behavior cannot define Nex semantics. [LLVM shifts](https://llvm.org/docs/LangRef.html#shl-instruction) also require an in-range count for a defined result.

### How the proposed syntax fits Nex

Preserve the relative precedence of every existing operator. Proposed binding order runs from tightest to loosest.

| Level | Operators |
|---|---|
| 1 | Call, subscript, member access, `?` |
| 2 | Prefix `-`, `!`, `~` |
| 3 | `*`, `/`, `%` |
| 4 | `+`, `-` |
| 5 | `<<`, `>>`, `&`, `^`, `\|` |
| 6 | `catch`, which needs parentheses next to an operator (decision 6) |
| 7 | `== != < <= > >=` |
| 8–9 | `&&`, then `\|\|` |

**Parentheses when mixing.** A shift or bitwise operator has no precedence against arithmetic or against a different shift or bitwise operator. Without parentheses, its operand may be a binary expression only when that expression uses the same operator. Call, subscript and prefix operators still bind first. Comparisons, `&&` and `||` bind more loosely, so they need no parentheses. An operator before `catch` needs them ([decision 6](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)); an operator after the fallback is an open point of [ADR 0021](../../decisions/0021-feature-audit-rulings.md#open-points).

| Expression | Result |
|---|---|
| `a \| b \| c` | Accepted, groups from the left |
| `a + b * c` | Accepted, ordinary arithmetic |
| `flags & mask != 0` | Accepted, means `(flags & mask) != 0` |
| `~mask & flags` | Accepted, the prefix operator binds first |
| `high << 8 \| low` | Rejected. Write `(high << 8) \| low` |
| `x << n + 1` | Rejected. Write `x << (n + 1)` |
| `a & b ^ c` | Rejected. Write `(a & b) ^ c` or `a & (b ^ c)` |
| `x << 1 >> 2` | Rejected. Write `(x << 1) >> 2` |

The rejection is a syntax error that shows where the parentheses can go. No diagnostic code is assigned yet. Compound assignment is a statement, so `flags |= bit << n` needs no parentheses. Start strict: allowing a combination later breaks no program, while requiring parentheses later would.

Prefix operators associate right, so `-~x` is `-(~x)`. Binary arithmetic, bitwise and shift operators, `catch`, `&&` and `||` associate left. Comparisons still cannot chain. Assignments remain statements.

```nex
// Proposed grouping
flags & mask != 0          // (flags & mask) != 0
x << (n + 1)               // parentheses required
(high << 8) | low          // parentheses required
read_flags() catch (a | b) // grouping shown; see the open point on operators after catch
```

**Existing spellings to protect**

- `data[^1]` still counts from the end. `data[i ^ j]` uses binary XOR. At the start of a bound, `^` introduces the entire bound expression. Use `data[^(i ^ j)]` for clarity.
- `read() catch |err| fallback(err)` retains its capture. A single bar between operands means OR. Two adjacent bars retain short-circuit disjunction.
- `Option<View<u8>>` closes two type arguments. In `let x: Option<View<u8>>= value`, the last three characters before the space close two arguments and assign. In `x >>= 1`, they shift and assign. Preserve the existing [contextual angle bracket rule](../../language/reference.md#punctuation-tokens).
- Follow [ADR 0005](../../decisions/0005-statement-continuation.md) for line breaks. A completed nested type must still end a line. As a conservative exception, keep a trailing `>>` like a trailing `>` outside parentheses and brackets. Break a long right shift inside parentheses. Keep the closing bar of a capture distinct from an infix continuation. A prefix `~` follows the rule for `!`.
- Preserve [evaluation order](../../language/reference.md#evaluation-order). In `words[next()] <<= amount()`, evaluate and bounds-check the target once, read its value, evaluate the count, perform the checked operation, then write. A failed bounds check skips `amount()`. An invalid count prevents the write.

## Open

1. Should counts use `usize` or accept any unsigned integer? Compare a byte-sized packet field, a loop index and a literal before relaxing the one-type rule.
2. Is discarding outgoing bits the right default for left shifts? Compare packet packing with checked size computation. If both workloads need loss detection, evaluate a separately named exact operation.
3. Should a trailing `>>` continue an expression outside brackets? Any alternative must keep a nested type declaration and the following statement separate.
4. Is a `match` on `T.checked(x)` too heavy when the caller knows the value fits? Compare real `usize`-to-`u32` uses before adding a trapping form.
5. Which rounding methods exist on floats? Decision 41 uses `f.round()` and settles the saturating form.

The examples above are intended as review cases. For the proposed [checked guarantees](../../plans/safety-and-effects.md#checked-guarantees), distinguish a potentially trapping operation from its operands. Wrapping addition itself cannot trap, but `buffer[i].wrapping_add(1)` still depends on a valid index. A proof that a shift count is below the word width removes only that count check.
