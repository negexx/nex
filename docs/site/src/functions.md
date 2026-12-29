---
title: Built-in functions
module: Core
status: partly
summary: `print`, `assert`, `comptime assert`, `expect.equal` and `expect.error`.
order: 30
---
These names need no import. `expect` is visible inside a `test` block only, because the test runner supplies it. Nothing runs yet: `nex test` does not exist and no code is generated, so only the checking of these calls is real.

No formatting function exists in the prelude. A user declaration named `print` replaces the built-in in its module today.

## print {status=partly group="Output"}
```sig
print(value)
```
Reads one value and writes it, returning `void`.

It accepts any integer type, `bool`, `str` or a payload-free enum. Any other type is outside the corpus. The output format and whether a newline is written are not specified.

### Errors
- `NX0401`: another type, or more or fewer than one argument.

### Example
```nex check
enum Color { red, green }

fn f(n: u64, c: Color) {
    print(n)
    print(true)
    print("hello")
    print(c)
}
```

```nex fails=NX0401
fn f(a: f64) {
    print(a)
}
```

```nex fails=NX0401
enum E { a(u8), b }

fn f(e: E) {
    print(e)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `println!("{x}")` | `std::println("{}", x)` | One value, no format string |

## assert {status=checks group="Checks"}
```sig
assert(condition)
```
Traps when the condition is false.

The condition is a `bool`. A false assertion is a trap: no cleanup is promised, and there is no way to turn it into an optimizer assumption. Use a typed error for malformed input.

### Errors
- `NX0401`: not a `bool`, or a second argument today.

### Example
```nex check
fn f(n: usize) {
    assert(n > 0)
}
```

```nex fails=NX0401
fn f(a: u8) {
    assert(a)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `assert!(c)` | `assert(c)` | Nex has no release-mode removal |

## assert message {status=decided group="Checks"}
```sig
assert(condition, "message")
```
An optional string literal message, decided and not built.

Ruling 28: a literal only, with no interpolation.

### Example
```nex
// Decided, not implemented.
assert(count <= limit, "too many records")
comptime assert(block_size > 0, "block size must be positive")
```

```nex fails=NX0401
fn f(a: u8) {
    assert(a > 0, "zero")
}
```

## comptime assert {status=checks group="Checks"}
```sig
comptime assert(condition)
```
Rejects the build when a constant condition is false.

It works as an item or a statement. A true condition has no effect and no run-time cost.

### Errors
- `NX0703`: the condition is false.
- `NX0701`: not a constant expression.
- `NX0404`: not a `bool`.

### Example
```nex check
const block_size: usize = 4_096
comptime assert(block_size > 0)
```

```nex fails=NX0703
const block_size: usize = 4_096
comptime assert(block_size == 0)
```

```nex fails=NX0701
fn read() -> bool {
    return true
}

comptime assert(read())
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `const { assert!(c) }` | `static_assert(c)` |  |

## expect.equal {status=checks group="Tests"}
```sig
expect.equal(actual, expected)
```
Records a test failure when two values differ.

Both values are integers of one type or both are `bool`. Write the actual value first. A failed expectation records the call site and values, then the test continues, and a test with any failure fails.

### Errors
- `NX0401`: another type.
- `NX0301`: outside a `test` block.

### Example
```nex check
test "sum" {
    expect.equal(1 + 1, 2)
    expect.equal(true, true)
}
```

```nex fails=NX0401
test "text" {
    expect.equal("a", "a")
}
```

```nex fails=NX0301
fn f() {
    expect.equal(1, 1)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `assert_eq!(a, b)` | test framework macro | Failure does not stop the test |

## expect.error {status=checks group="Tests"}
```sig
expect.error(result, expected)
```
Records a failure unless a raw result is the given error.

Pass the call itself, without `?`: adding `?` would propagate the error under test. The expected case takes its type from the result. `expect.error` handles the result.

### Errors
- `NX0401`: not a `Result`, or the case does not fit.

### Example
```nex check
enum DecodeError { missing_length }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[1..]
}

test "empty input" {
    expect.error(payload([]), .missing_length)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `assert!(matches!(r, Err(E::X)))` | `EXPECT_EQ(r.error(), x)` |  |
