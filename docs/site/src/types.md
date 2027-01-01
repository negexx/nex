---
title: Structs, enums and match
module: Language
status: partly
summary: Declaring nominal types, building their values, taking them apart with `match`, and the type rules around them.
order: 40
---
A `struct` or `enum` declaration creates a distinct nominal type. Two identical layouts are not interchangeable. A struct holds named fields and may hold methods. An enum is one of several cases, each with optional payload types. `Option` and `Result` are built-in enums.

A `match` looks at an enum value and picks one arm. It must cover every case.

The layout of a type in memory is not specified beyond that the native representation must never be treated as a portable wire layout. `@repr(C)` is the Prototype attribute for a C layout, and `nex build` does not support it in a C export yet.

## Fundamental types

| Type | Meaning |
|---|---|
| `bool` | See [bool](bool.html) |
| `i8` to `i64`, `u8` to `u64`, `isize`, `usize` | See [integers](integers.html) |
| `f32`, `f64` | See [floats](floats.html) |
| `void` | Successful completion with no payload. An omitted result means `void` |

## Diagnostics on this page

| Code | Raised when |
|---|---|
| `NX0303` | A name is declared twice |
| `NX0401` | A type is wrong, or a type contains itself |
| `NX0402` | A `match` misses a case |
| `NX0407` | A struct literal is wrong |

## struct declaration {status=checks group="Structs"}
```sig
[pub] struct Name [<T, ...>] [: A + B] { field: Type [= default], ... methods }
```
Declares a nominal type with named fields and optional methods.

Fields are separated by commas or line breaks, and one trailing separator is allowed. Fields, and the methods of the type and of every `impl` for it, share one namespace. A field and a method cannot share a name. A field is private to its file unless `pub`. A field cannot hold a view (`NX0208`). A struct cannot contain itself by value, directly or through arrays, `Option`, `Result`, other structs or enums. Through a `Vec<T>` or a view it may.

### Errors
- `NX0303`: a duplicate member.
- `NX0401`: a containment cycle.
- `NX0208`: a field that holds a view.

### Example
```nex check
struct UserId { value: u64 }

struct Node {
    children: Vec<Node>,
    id: UserId,
}
```

```nex fails=NX0401
struct S { s: S }
```

```nex fails=NX0303
struct S { n: usize, n: u8 }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `struct S { a: u8 }` plus `impl` blocks | `struct S { std::uint8_t a; };` | Nex writes methods inside the body |

## struct literal {status=checks group="Structs"}
```sig
Name { field: expression, ... }
```
Builds a value by naming every field that has no default.

A missing, duplicate or unknown field is rejected, as is a private field of another module. Fields are evaluated in the order written, then the defaults of omitted fields in declaration order. Directly in an `if`, `for` or `match` head, `Name {` is the head followed by its body, so parenthesise the literal: `if p == (Point { x: 1 })`.

### Errors
- `NX0407`: missing, duplicate or unknown field.
- `NX0302`: an inaccessible field.

### Example
```nex check
struct Config {
    port: u16,
    retries: u8 = 3,
}

fn config() -> Config {
    return Config { port: 8080 }
}
```

```nex fails=NX0407
struct Config {
    port: u16,
}

fn config() -> Config {
    return Config { port: 1, port: 2 }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Config { port: 8080, ..Default::default() }` | `Config{.port = 8080}` | C++ zero-initializes omitted members; Nex requires them unless they have a default |

## field default {status=partly group="Structs"}
```sig
field: Type = expression
```
Gives a value to a field that a literal omits.

The default is checked against the field type. Today it has to be constant only where constant evaluation reads the field. [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 7, decides that a default is always a constant expression and cannot call a function.

### Errors
- `NX0401`: the default has the wrong type.

### Example
```nex check
struct Config {
    port: u16,
    retries: u8 = 3,
}
```

```nex fails=NX0401
struct Config {
    retries: u8 = true,
}
```

## field access {status=checks group="Structs"}
```sig
value.field      self.field      field   // inside a method
```
Reads or writes one field of a struct.

Reading a `Copy` field copies it. A non-`Copy` field may be moved out of a struct that the function owns ([partial moves](access-modes.html#partial-moves)). Writing needs a mutable place. Inside a method a bare field name means `self.field`, and a local or parameter of the same name wins over it.

### Errors
- `NX0207`: writing through a place that is not mutable.
- `NX0210`: moving a field out where it may not be.
- `NX0301`: there is no such member.

### Example
```nex check
struct Point { x: i32, y: i32 }

fn sum(p: Point) -> i32 {
    return p.x + p.y
}
```

```nex fails=NX0207
struct Point { x: i32 }

fn move_x(p: Point) {
    p.x = 1
}
```

## methods {status=checks group="Structs"}
```sig
[pub] [edit|take|static] fn name(params) [-> T] [throws(E)] { ... }
```
A function inside a struct body, with a receiver chosen by the modifier.

See [access modes](access-modes.html#method-receivers). `Type.name(...)` calls a `static fn`, `value.name(...)` calls the others. Functions are not overloaded. An enum body takes methods after its cases, with the same rules.

### Example
```nex check
struct Counter {
    count: usize,

    static fn new() -> Counter {
        return Counter { count: 0 }
    }

    edit fn bump() {
        count += 1
    }
}

fn f() {
    var c = Counter.new()
    c.bump()
}
```

```nex fails=NX0301
struct Counter {
    static fn new() -> Counter {
        return Counter { }
    }
}

fn f(c: Counter) -> Counter {
    return c.new()
}
```

## enum declaration {status=checks group="Enums"}
```sig
[pub] enum Name [<T, ...>] [: A + B] { case, case(T1, T2), case(from T), ... methods }
```
Declares a type whose value is exactly one of its cases.

A case lists its payload types in parentheses. There is no discriminant syntax, and no explicit numbering. Cases are as visible as the enum. Two cases cannot share a name, and an enum cannot contain itself by value or hold a view. A payload-free enum is `Copy` and can be printed. An enum with a payload is not `Copy`.

### Errors
- `NX0303`: a duplicate case, or a method with the name of a case.
- `NX0208`: a payload holds a view.
- `NX0102`: `a = 1` or a missing separator.

### Example
```nex check
struct UserId { value: u64 }

enum Lookup {
    found(UserId),
    missing,
    unavailable,
}
```

An enum body may declare methods after its cases, and a local enum states its interfaces in the declaration.

```nex check
interface Sized { fn size() -> u8 }

enum Shape: Sized {
    dot,
    line(u8),

    fn size() -> u8 {
        return match self {
            .dot => 1,
            .line(n) => n,
        }
    }
}
```

```nex fails=NX0303
enum E { a, a }
```

```nex fails=NX0102
enum E { a = 1 }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `enum E { A(u8), B }` | `std::variant` or `enum class` | Nex has no discriminant values |

## enum case value {status=checks group="Enums"}
```sig
Enum.case      .case      .case(payload)
```
Names a case, fully or by the expected type.

`.name` needs a known enum type from the context. A case with a payload is constructed by calling it, so `.found(user)` and `.ok()` need no other form. A wrong number of payload values is rejected.

### Errors
- `NX0405`: nothing gives the type.
- `NX0401`: wrong payload count or type.

### Example
```nex check
enum Shape { circle(u32), empty }

fn f() {
    let a = Shape.circle(2)
    let b: Shape = .empty
}
```

```nex fails=NX0401
fn f() -> Option<u8> {
    return .some()
}
```

## match {status=checks group="Matching"}
```sig
match [edit | take] scrutinee { pattern => expression | block, ... }
```
Picks the first arm whose pattern matches the scrutinee.

The scrutinee must be an enum, `Option` or `Result`, and is evaluated once. Arms are tried in order. All arms have one type, which is the type of the `match`. A block arm has type `void`, so a `match` with a block arm is a statement. A block arm has no tail value. `match` is an expression and can also stand alone as a statement. An arm ends with a comma or a line break.

A `Copy` payload is copied. For any other payload, `match x` on a place lends it for reading, `match edit x` lends it for change, and `match take x` moves it to the arm and consumes `x` ([ADR 0056](https://github.com/negexx/nex/blob/main/docs/decisions/0056-match-payload-modes.md)). A temporary scrutinee, such as a call, gives the payload to the arm. While a lent binding is still used, changing `x` is rejected.

### Errors
- `NX0401`: the scrutinee is not an enum.
- `NX0402`: a case is not covered.
- `NX0211`: a lent payload is moved, or `match take` is used on what the function does not own.
- `NX0207`: `match edit` on a place that cannot change.
- `NX0409`: a bare name is a whole arm of `match edit` or `match take`.

### Example
```nex check
enum Shape { circle(u32), rect(u32, u32), empty }

fn area(s: Shape) -> u32 {
    return match s {
        .circle(r) => r * r * 3,
        .rect(w, h) => w * h,
        .empty => 0,
    }
}
```

```nex check
fn keep(take v: Vec<u8>) { }

fn reset(edit slot: Option<Vec<u8>>) {
    match edit slot {
        .some(buffer) => buffer.clear(),
        .none => {},
    }
}

fn drain(take slot: Option<Vec<u8>>) {
    match take slot {
        .some(buffer) => keep(buffer),
        .none => {},
    }
}
```

```nex fails=NX0401
fn f(n: u8) -> u8 {
    return match n {
        _ => 1,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `match` | `std::visit` or `switch` | A `switch` is not checked for exhaustiveness by the language |

## case pattern {status=checks group="Matching"}
```sig
.case(p1, p2)      Type.case(p1)      name      _
```
Names a case and lists one pattern per payload value.

The last segment is always the case. A bare name binds the value and `_` ignores it. Patterns nest, as in `.some(.ok(x))`. Literal, tuple, struct, or-patterns and guards are not in the grammar.

### Errors
- `NX0301`: no such case.
- `NX0401`: a case of another enum, or a wrong number of payload patterns.

### Example
```nex check
fn f(o: Option<Result<u8, u8>>) -> u8 {
    return match o {
        .some(.ok(x)) => x,
        .some(.err(e)) => e,
        .none => 0,
    }
}
```

```nex fails=NX0301
enum Lookup { found, missing }

fn f(r: Lookup) -> u8 {
    return match r {
        .found => 0,
        .vanished => 1,
        _ => 2,
    }
}
```

## catch-all arm {status=checks group="Matching"}
```sig
_ => ...      name => ...
```
`_` or a bare name as a whole pattern covers every case not named before it.

A duplicate or unreachable arm is accepted in this version. An arm no value can reach is on no path, but it is still type-checked. [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 4, decides that only `_` will catch everything and an unreachable arm will be an error.

### Errors
- `NX0402`: without it, an uncovered case.

### Example
```nex check
enum E { a, b, c }

fn f(e: E) -> u8 {
    return match e {
        .a => 1,
        _ => 2,
    }
}
```

```nex fails=NX0402
enum Lookup { found, missing, unavailable }

fn code(r: Lookup) -> u8 {
    return match r {
        .found => 0,
        .missing => 1,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `_ =>` or a binding | `default:` | Rust also warns on unreachable arms |

## Nominal type identity {status=checks group="Types"}
```sig
type Alias = Target
```
Each declared struct or enum is its own type, and a type alias names the same type as its target.

Types are identified by package, module path and name, not by the imports of the file that spells them. Using one nominal type where another is expected is rejected.

### Errors
- `NX0401`: a different type, or a cycle of aliases.

### Example
```nex check
struct UserId { value: u64 }
type Ids = UserId

fn find(id: UserId) -> u64 {
    return id.value
}

fn lookup() -> u64 {
    let alias: Ids = UserId { value: 1 }
    return find(alias)
}
```

```nex fails=NX0401
struct UserId { value: u64 }
struct OrderId { value: u64 }

fn find(id: UserId) -> u64 {
    return id.value
}

fn lookup() -> u64 {
    let order = OrderId { value: 7 }
    return find(order)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `type Ids = UserId;` | `using Ids = UserId;` | Same idea |

## Fixed arrays {status=checks group="Types"}
```sig
[T; n]      [a, b, c]      [..a, ..b]
```
An array of `n` elements held inline, where `n` is a constant expression.

An array has `len`, indexing, ranges and `get`. A literal lists its elements. A spread `..a` copies the elements of another array and needs a `Copy` element type. A `[value; count]` repeat form is decided and not built. Without context `[]` has no type.

### Errors
- `NX0405`: a literal with nothing to type it.
- `NX0401`: a spread of a non-array or of non-`Copy` elements.
- `NX0406`: a constant index out of bounds.

### Example
```nex check
fn f() {
    let a: [u8; 3] = [1, 2, 3]
    let b: [u8; 5] = [0, ..a, 4]
    let n = a.len + b.len
}
```

```nex fails=NX0405
fn f() {
    let xs = [1, 2]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `[u8; 3]` | `std::array<std::uint8_t, 3>` | Nex arrays are never `Copy` |

## Equality and printing {status=checks group="Types"}
```sig
a == b      print(e)
```
`==` and `!=` apply to scalars only, not to structs, enums, views or `str`.

Use `match` to test an enum. `print` accepts a payload-free enum. A struct cannot be declared `Ordered` or `Copy` today (`NX0604`).

### Errors
- `NX0404`: comparing a struct or enum.
- `NX0401`: printing an enum with a payload.

### Example
```nex check
enum E { a, b }

fn f(e: E) {
    print(e)
}
```

```nex fails=NX0404
struct S { a: u8 }

fn f(s: S) -> bool {
    return s == s
}
```

## drop block {status=checks group="Types"}
```sig
drop { ... }
```
A struct's cleanup hook.

See [cleanup](cleanup.html#drop-block).

### Example
```nex check
fn unregister_best_effort(id: u64) { }

struct Registration {
    id: u64,
    active: bool,

    drop {
        if active {
            unregister_best_effort(id)
        }
    }
}
```
