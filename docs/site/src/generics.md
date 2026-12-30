---
title: Generics and interfaces
module: Language
status: partly
summary: Type parameters, constraints, declared conformance and the rules a generic body is checked by.
order: 50
---
Generic functions, structs and enums take type parameters. A generic body is type-checked once against the constraints it declares, not once per instance. A native backend would generate code for each concrete instance used (monomorphization). That is a Prototype plan, and no code is generated today.

A constraint is `Copy`, `Ordered` or an interface. A type conforms to an interface only by declaring it. Matching method names are not enough. The built-in constraints are on [Copy and Ordered](constraints.html).

## Limits of this version

- A type parameter cannot be instantiated with a view (`NX0602`). `Option` and `Result` are the exception.
- There are no explicit type arguments in a call, no value parameters in generic declarations and no `where` clause.
- There are no generic interfaces.
- No `impl` targets a type with arguments or an array (`NX0606`).

## Diagnostics on this page

| Code | Raised when |
|---|---|
| `NX0404` | An operation the constraints do not justify |
| `NX0405` | Nothing fixes a type parameter |
| `NX0601` | A type does not satisfy a constraint |
| `NX0602` | A view-bearing type argument |
| `NX0603` | A type does not implement a declared interface |
| `NX0604` | `Copy` or `Ordered` is declared for a type |
| `NX0605` | More than 10,000 instances |
| `NX0606` | An `impl` for a type with arguments or an array |

## generic function {status=checks group="Declaring"}
```sig
fn name<T: A + B, U>(params) -> R
```
A function with type parameters that each use infers from its arguments.

A call infers `T` from the arguments, so two different types for one `T` are rejected. A parameter nothing fixes is rejected. Arguments are taken in the order written. Constraints are checked at the call. A `T` is never `void`.

### Errors
- `NX0401`: the arguments disagree.
- `NX0405`: nothing fixes `T`.
- `NX0601`: a constraint fails.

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

```nex fails=NX0405
fn zero<T>() -> usize {
    return 0
}

fn f() -> usize {
    return zero()
}
```

```nex fails=NX0401
fn same<T: Copy>(a: T, b: T) { }

fn f(a: u8, b: u16) {
    same(a, b)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn min<T: Ord + Copy>(a: T, b: T) -> T` | `template<std::totally_ordered T>` | Nex has no explicit `<u8>` call syntax |

## generic struct and enum {status=checks group="Declaring"}
```sig
struct Box<T> { v: T }      enum Pick<T> { none, one(T) }
```
A type with parameters is a distinct type for each list of type arguments.

Fields, payloads, patterns and methods are read with the arguments in place. A literal, a case and a static call infer the arguments from the expected type or from the values. A static call through an alias takes the alias arguments. A generic type contains itself by value only if the arguments make it so, and `Buffer<...>` breaks the cycle.

### Errors
- `NX0405`: `Pick.none` with no expected type, or `Box { v: [] }`.
- `NX0401`: a value of the wrong type for the instance.

### Example
```nex check
struct Box<T> {
    v: T,
}

enum Pick<T> {
    none,
    one(T),
}

fn first(b: Box<u8>) -> u8 {
    return b.v
}

fn make() -> Box<u8> {
    return Box { v: 1 }
}
```

```nex fails=NX0405
enum Pick<T> {
    none,
    one(T),
}

fn f() {
    let p = Pick.none
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `struct Box<T>` | `template<class T> struct Box` | Nex infers arguments only; there is no turbofish |

## Operations on a type parameter {status=checks group="Bodies"}
```sig
a < b      x.method()      T.method()
```
A generic body may use only what a constraint justifies.

| On a value of type `T` | Needs |
|---|---|
| `< <= > >=` | `T: Ordered`, two values of one type. No constraint gives `==` |
| Returning a bare value that is only read | `T: Copy`, or take it |
| `get` on an array of `T` | `T: Copy` |
| `x.f()` or `T.f()` | A constraint interface with that signature |

Other moves of a `T` are left to the ownership checker, which treats a `T` without `Copy` as not `Copy`. A `catch` block whose success type is `T` must give a value. A conflicting method name from two constraints is `NX0401`, as is naming a method without calling it. `T { v: 1 }` is `NX0407`.

### Errors
- `NX0404`: an unjustified operator, condition, index or bound, or returning a read-only `T`.
- `NX0301`: a member no constraint supplies.

### Example
```nex check
fn keep<T>(take a: T) -> T {
    return a
}
```

```nex fails=NX0404
fn pick<T: Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}
```

```nex fails=NX0404
fn pick<T: Ordered>(a: T, b: T) -> bool {
    return a == b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Same: bounds justify operations | Unconstrained templates check at instantiation | Nex checks the body once |

## interface {status=checks group="Interfaces"}
```sig
[pub] interface Name { [edit|take|static] fn method(params) [-> R] [throws(E)] }
```
Declares a set of method signatures a type can promise to have.

Members are signatures without bodies, separated by commas or line breaks. A call through a constraint uses the parameter types, modes, result and `throws` of the signature. `Self` is not accepted yet (ruling 15 of ADR 0021 decides it). A call through the interface name, such as `Make.make()`, names no implementation and is `NX0401`.

### Errors
- `NX0102`: a member with a body.

### Example
```nex check
interface Area {
    fn area() -> u32
}

fn total<A: Area>(a: A, b: A) -> u32 {
    return a.area() + b.area()
}
```

```nex fails=NX0102
interface Area {
    fn area() -> u32 { return 1 }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `trait Area { fn area(&self) -> u32; }` | A concept, or a pure virtual class | No default methods or associated types |

## conformance {status=checks group="Interfaces"}
```sig
struct S: I { ... }      enum E: I { ... }
```
States that a type implements an interface, and the checker verifies every method.

For each signature the type needs one method with the same receiver, the same parameter types and modes, result and `throws`, the same generic parameters and constraints, and the same returned origin. Parameter names and attributes do not matter. A method with no origin conforms to any origin, as one that says `from static` does. An interface method with no origin takes only such a method, and one that says `from static` takes only a method that says it too. A broken conformance still counts when a constraint is checked. A type conforms only by declaration.

The method must be visible from the declaring module: `pub`, built in, or declared there. One conformance declared on `struct Box<T>: I` covers every instance. A second declaration of the same pair is `NX0303`.

### Errors
- `NX0603`: a method is missing or differs.
- `NX0302`: a private method of another module.

### Example
```nex check
interface Area {
    fn area() -> u32
}

struct Square: Area {
    side: u32,

    fn area() -> u32 {
        return side * side
    }
}

fn total<A: Area>(a: A) -> u32 {
    return a.area()
}

fn f() -> u32 {
    return total(Square { side: 2 })
}
```

```nex fails=NX0603
interface Area {
    fn area() -> u32
}

struct Square: Area {
    side: u32,
}
```

```nex fails=NX0601
interface Area {
    fn area() -> u32
}

struct Square {
    side: u32,

    fn area() -> u32 {
        return side * side
    }
}

fn total<A: Area>(a: A) -> u32 {
    return a.area()
}

fn f() -> u32 {
    return total(Square { side: 2 })
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `impl Area for Square` | Concepts match structurally | Nex conformance is explicit, as in Rust |

## impl {status=checks group="Interfaces"}
```sig
impl Interface for Type { [methods] }
```
Declares conformance apart from the type, optionally adding methods.

`impl` targets may be `File`, `str`, `String` or a plain struct or enum. A type with arguments or an array is rejected. Built-in methods count, with their receiver modes: `close` is `take`, and `clear`, `try_reserve`, `push_reserved` and `try_push` are `edit`. A field such as `len` never satisfies a method. Today an `impl` may be written for any type; [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 37, limits it to types declared elsewhere.

### Errors
- `NX0606`: a type with arguments or an array.
- `NX0603`: a missing method.

### Example
```nex check
import std.fs.{File, IoError}

interface Closable {
    take fn close() throws(IoError)
}

impl Closable for File { }
```

```nex check
interface Area {
    fn area() -> u32
}

struct Rect { w: u32, h: u32 }

impl Area for Rect {
    fn area() -> u32 {
        return w * h
    }
}
```

```nex fails=NX0606
interface Make {
    static fn make() -> u8
}

struct Box<T> { v: T }

impl Make for Box<u8> { }
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `impl Trait for Type` | Free functions or inheritance | No blanket or generic impls |

## static interface method {status=checks group="Interfaces"}
```sig
static fn name() -> R      // called as T.name()
```
A method with no receiver, reached through a type parameter or a concrete type.

`T.name()` calls the implementation of the type `T` stands for. `T.size` is not a member of anything: in a signature `[u8; T.size]` cannot be evaluated (`NX0701`), and in a body it is `NX0301`.

### Errors
- `NX0401`: calling through the interface name.

### Example
```nex check
interface Zero {
    static fn zero() -> u32
}

struct N: Zero {
    static fn zero() -> u32 {
        return 0
    }
}

fn get<T: Zero>(x: T) -> u32 {
    return T.zero()
}
```

```nex fails=NX0401
interface Zero {
    static fn zero() -> u32
}

fn f() -> u32 {
    return Zero.zero()
}
```

## Views as type arguments {status=checks group="Limits"}
```sig
Box<View<u8>>      // NX0602
```
A user generic cannot take a view, a `str`, or an `Option` or `Result` of one, as a type argument.

The check is made at the call, the literal or the written type, before the constraint check, so a view is `NX0602` and not `NX0601`. `Option<View<u8>>` and `Result<View<u8>, IoError>` are accepted.

### Errors
- `NX0602`.

### Example
```nex check
fn id<T: Copy>(x: T) -> T {
    return x
}

fn use_id(a: u32) -> u32 {
    return id(a)
}
```

```nex fails=NX0602
fn id<T: Copy>(x: T) -> T {
    return x
}

fn view_id() -> usize {
    let l: [u8; 2] = [1, 2]
    let v = id(l[..])
    return v.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `id(&l[..])` works with lifetimes | `id(std::span(l))` works | Nex has no rule for origins through a parameter yet |

## Result type arguments {status=checks group="Limits"}
```sig
drops(save())      // NX0501 if drops does not handle its T
```
A type argument may be a `Result`, and the duty to handle it survives inside the generic.

The body is checked as if each bare `T` could be a `Result`. Where it drops one, a condition "this `T` must not be a `Result`" is recorded, and a use that makes `T` a `Result` is rejected there. The conditions are solved over the whole call graph. `_ = value`, `return`, passing it on and storing it handle it. For struct and enum parameters the report is per type, once per module. A call through a constraint to a generic method cannot take a `Result`.

Decided, not implemented (ruling 24): a generic that throws a value away declares `T: Discard`.

### Errors
- `NX0501`.

### Example
```nex check
import std.fs.{File, IoError}

fn sink<T>(take value: T) {
    _ = value
}

fn f(take file: File) {
    sink(file.close())
}
```

```nex fails=NX0501
import std.fs.{File, IoError}

fn drops<T>(take value: T) {
}

fn example(take file: File) {
    drops(file.close())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `#[must_use]` does not survive generics | `[[nodiscard]]` does not either | Nex tracks it |

## Instances {status=checks group="Limits"}
```sig
nex check --emit=instances
```
The compiler lists the concrete instances a package reaches, and stops at 10,000.

Roots are non-generic code, fields, payloads, constants and test blocks. `--emit=instances` prints lines such as `fn lib.min<u32>` and `type lib.Box<u8>`, sorted. The text is for people and not a stable format, and it cannot be combined with `--json`. A generic that calls itself with a larger type never ends, so past 10,000 the request is `NX0605`. That check runs only when nothing else failed.

### Errors
- `NX0605`.

### Example
```nex check
fn min<T: Ordered + Copy>(a: T, b: T) -> T {
    if a < b {
        return a
    }
    return b
}

fn f() -> u32 {
    return min(1, 2)
}
```
