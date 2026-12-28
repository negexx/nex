---
title: Operators and evaluation order
module: Numbers and time
status: partly
summary: Precedence, associativity, evaluation order and every operator the grammar knows.
order: 10
---
Operators apply to built-in scalar types only. There is no operator overloading and no implicit conversion. The type-specific behaviour is on [integers](integers.html), [floats](floats.html) and [bool](bool.html).

## Precedence

| Level | Operators, tightest first | Associativity |
|---|---|---|
| 1 | Call, index and slice, `.`, `?` | Left |
| 2 | Prefix `-` and `!` | Right |
| 3 | `*` `/` `%` | Left |
| 4 | `+` `-` | Left |
| 5 | `catch` | Left |
| 6 | `== != < <= > >=` | None, so `a < b < c` is a syntax error |
| 7 | `&&` | Left |
| 8 | The two-bar `or` | Left |

Assignment, `..` and `=>` are not expression operators.

## Evaluation order

| Form | Order |
|---|---|
| Call | Receiver, then arguments left to right, then the call |
| Struct literal | Written fields in order, then defaults in declaration order |
| Binary operator | Left, right, operation |
| Index `v[i]` | `v`, `i`, bounds check, element |
| `match` | Scrutinee once, then arms in order |
| `?`, `catch` | The operand first; the fallback only on error |
| `for i in a..b` | `a`, then `b`, once, before the first pass |

An operand takes its value when it is evaluated, so a later change in the same expression does not affect it. A compiler may reorder or remove work only if observable behaviour is unchanged.

## parentheses {status=checks group="Grouping"}
```sig
( expression )
```
Groups an expression without adding an evaluation step.

Redundant parentheses never change a program: ownership, access modes and place identity are unaffected. They also free a struct literal inside an `if`, `for` or `match` head.

### Example
```nex check
fn f(a: u32, b: u32, c: u32) -> u32 {
    return (a + b) * c
}
```

## arithmetic {status=checks group="Arithmetic"}
```sig
+  -  *  /  %  and unary -
```
Work on two operands of one integer or float type, or one signed or float operand for unary minus.

See [integers](integers.html) for traps and overflow.

### Errors
- `NX0401`: mixed types.
- `NX0404`: a type the operator does not take.

### Example
```nex check
fn f(a: u32, b: u32) -> u32 {
    return a + b * b - a / b % 3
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
| `+ - * / %` | the same | C++ promotes; Nex does not |

## comparison {status=checks group="Comparison"}
```sig
==  !=  <  <=  >  >=
```
Give `bool`; `==` and `!=` work on two scalars of one type, ordering on integers and floats.

### Errors
- `NX0102`: chained comparisons.
- `NX0404`: a view, `str`, struct or enum operand.
- `NX0401`: different types.

### Example
```nex check
fn f(a: i32, b: i32, x: bool, y: bool) -> bool {
    return a < b && x == y
}
```

```nex fails=NX0102
fn f(a: u32, b: u32, c: u32) -> bool {
    return a < b < c
}
```

```nex fails=NX0404
fn f(a: View<u8>, b: View<u8>) -> bool {
    return a == b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Ordering on many types | Spaceship operator | Scalars only |

## logical {status=checks group="Logic"}
```sig
!  &&  two bars
```
Operate on `bool`, and the two binary forms short-circuit.

See [bool](bool.html).

### Errors
- `NX0404`.

### Example
```nex check
fn f(a: bool, b: bool) -> bool {
    return !a && b || a
}
```

## assignment {status=checks group="Assignment"}
```sig
=  +=  -=  *=  /=  %=
```
Assignment is a statement with no value.

The place ends in a name, a member or an index. There is no `++`, no `--` and no `:=`. With an index in the target, the base and indexes are evaluated and checked before the right side; with no index the right side comes first; a compound form reads the current value before the right side.

### Errors
- `NX0102`: chained assignment or `f() = 1`.
- `NX0207`: not a mutable place.

### Example
```nex check
fn f() -> u32 {
    var x: u32 = 1
    x = 2
    x += 3
    return x
}
```

```nex fails=NX0102
fn f() {
    var a: u32 = 0
    var b: u32 = 0
    a = b = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Assignment returns `()` | Assignment is an expression | Nex forbids chains |

## member and call {status=checks group="Postfix"}
```sig
a.b   f(x)   T.f(x)   .case
```
Select a member, call a function, or name an enum case.

See [modules](modules.html#qualified-access). Calls take no explicit generic arguments, so `foo<u8>(x)` parses as comparisons and fails.

### Example
```nex check
struct P { x: u32 }

fn double(n: u32) -> u32 {
    return n * 2
}

fn f(p: P) -> u32 {
    return double(p.x)
}
```

## conversion call {status=checks group="Postfix"}
```sig
T(x)
```
Writes a conversion as a call on a type name.

Only lossless integer conversions are accepted. There is no `as`.

### Example
```nex check
fn f(a: u8) -> u32 {
    return u32(a)
}
```

```nex fails=NX0102
fn f(a: u32) -> u8 {
    return a as u8
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `x as u8`, `u32::from(x)` | `static_cast` | Nex has no cast syntax |

## index and slice {status=checks group="Postfix"}
```sig
v[i]   v[a..b]   v[a..]   v[..b]   v[..]
```
Read an element, or form a view of a range.

Indexes and bounds are `usize`. A dynamic index out of range traps, and `get` returns `Option` instead. A `str` cannot be indexed, but a range of one is a `str`. Range forms are Prototype.

### Errors
- `NX0406`: a bad index type or constant index.
- `NX0404`: indexing a `str`.

### Example
```nex check
fn f(input: View<u8>) -> usize {
    let a = input[0]
    let b = input[1..]
    return b.len
}
```

```nex fails=NX0404
fn f(s: str) -> u8 {
    return s[0]
}
```

## from end (^) {status=partly group="Postfix"}
```sig
v[^1]   v[^n..]
```
`^n` counts from the end of the base inside a subscript bound.

`input[^1]` needs a nonempty input and `^0` is the end boundary. The bound is computed from the length of the base after both bounds are evaluated. It is a Prototype form. `^` may only start a bound.

### Example
```nex check
fn last(input: View<u8>) -> u8 {
    return input[^1]
}
```

## propagate and catch {status=checks group="Errors"}
```sig
r?      r catch fallback
```
Handle a `Result` in an expression.

`catch` takes an additive expression as its right side, so `x catch 0 + 1` is `x catch (0 + 1)`. Ruling 6 will require parentheses where `catch` meets an operator. See [errors](errors.html).

### Example
```nex check
enum E { bad }

fn load() -> u32 throws(E) {
    return 1
}

fn f() -> u32 throws(E) {
    let a = load()?
    let b = load() catch 0 + a
    return a + b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `?`, `unwrap_or` | none | Nex has no other error operators |

## ranges and spreads {status=checks group="Postfix"}
```sig
a..b      [..a]
```
`..` appears in subscripts, `for` headers and array spreads only, and a range is not a value.

A range is half open. There is no `..=`.

### Errors
- `NX0102`.

### Example
```nex check
fn f() {
    let a: [u8; 2] = [1, 2]
    let b: [u8; 3] = [0, ..a]
    for i in 0..b.len {
        print(i)
    }
}
```

```nex fails=NX0102
fn f() {
    let r = 1..5
}
```

## line continuation {status=checks group="Layout"}
```sig
a +
    b
```
A statement ends at a newline unless a rule continues it.

A line may end in an arithmetic or comparison operator (not `>`), `&&`, the two-bar `or`, `,`, `.`, `=`, `->`, `=>` or `catch`. It may not start with a binary operator. A line starting with `.` continues the chain, except in a match body. Inside `(` and `[` no newline counts.

### Errors
- `NX0102`.

### Example
```nex check
fn f(a: u32, b: u32) -> u32 {
    let total = a +
        b
    return total
}
```

```nex fails=NX0102
fn f(a: u32, b: u32) -> u32 {
    let total = a
        + b
    return total
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Free-form with `;` | Free-form with `;` | Nex has no `;` statements |

## bitwise and shift {status=decided group="Planned"}
```sig
&  |  ^  ~  <<  >>
```
Bit operators are decided, at one level between `+` and `catch`, and not built.

A shift or bitwise operator needs parentheses when mixed with arithmetic or with a different shift or bitwise operator. So `high << 8 | low` will be rejected. Comparisons bind looser, so `flags & mask != 0` means `(flags & mask) != 0`. The operands are described under [integers](integers.html).

### Example
```nex
// Decided, not implemented.
let kind = (header >> 4) & 0x0F
```

```nex fails=NX0101
fn f(a: u8) -> u8 {
    return a & 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&`, `<<`, with a precedence table | the same | Nex requires parentheses |
