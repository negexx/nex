---
title: Result<T, E>
module: Core
status: partly
summary: A success value, `.ok(v)`, or an error, `.err(e)`, that must be handled.
order: 20
---
`Result<T, E>` is a built-in enum with the cases `ok(T)` and `err(E)`. A `throws(E)` function returns one to its callers. The error type holds no view. `Result<T, E>` is `Copy` when `T` and `E` are, with `void` counting as `Copy`. It has no methods or fields, so `file.close().len` is rejected.

A `Result` cannot be dropped silently. See [errors and results](errors.html) for `?`, `throw` and `catch`.

## ok {status=checks group="Cases"}
```sig
Result.ok(v)      .ok(v)      .ok()
```
The success case.

For `Result<void, E>` the form is `.ok()`. An explicit `-> Result<T, E>` return type works today, and [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md) ruling 5 will reject it in favour of `throws`.

### Errors
- `NX0401`: wrong value type.
- `NX0504`: a bare value where a `Result` is expected.

### Example
```nex check
enum E { bad }

fn a() -> Result<u8, E> {
    return Result.ok(1)
}

fn b() -> Result<void, E> {
    return .ok()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Ok(v)` | `std::expected` construction |  |

## err {status=checks group="Cases"}
```sig
Result.err(e)      .err(e)
```
The error case.

`e` has type `E`, and a contextual case such as `.bad` takes it from the signature. In a `throws` function use `throw` instead.

### Errors
- `NX0401`: wrong error value.

### Example
```nex check
enum E { bad }

fn g() -> Result<u8, E> {
    return .err(.bad)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Err(e)` | `std::unexpected(e)` |  |

## match {status=checks group="Handling"}
```sig
match r { .ok(v) => a, .err(e) => b }
```
Covers both cases and so handles the result.

A non-`Copy` payload is lent to its binding, unless the arm owns it ([match](types.html#match)). A `Result` that an arm owns must be handled in turn.

### Errors
- `NX0402`, `NX0211`.

### Example
```nex check
enum E { bad }

fn load() -> u8 throws(E) {
    return 1
}

fn f() -> u8 {
    return match load() {
        .ok(v) => v,
        .err(_) => 0,
    }
}
```

```nex fails=NX0402
enum E { bad }

fn load() -> u8 throws(E) {
    return 1
}

fn f() -> u8 {
    return match load() {
        .ok(v) => v,
    }
}
```

## propagate (?) {status=checks group="Handling"}
```sig
r?
```
Yields the success value or returns the error from the caller.

A bare non-`Copy` `r?` moves the whole `Result`. See [the ? operator](errors.html#the-operator).

### Errors
- `NX0502`, `NX0203`.

### Example
```nex check
enum E { bad }

fn load() -> u8 throws(E) {
    return 1
}

fn f() -> u8 throws(E) {
    return load()?
}
```

## catch {status=checks group="Handling"}
```sig
r catch fallback
```
Yields the success value or a fallback.

The fallback is evaluated only on error, and has the success type. See [catch](errors.html#catch-with-a-fallback).

### Errors
- `NX0401`.

### Example
```nex check
enum E { bad }

fn load() -> u8 throws(E) {
    return 1
}

fn f() -> u8 {
    return load() catch 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `unwrap_or_else` | `value_or` | Lazy |

## discard {status=checks group="Handling"}
```sig
_ = r
```
Drops a result on purpose, moving it if it is not `Copy`.

### Errors
- `NX0501`: the result is neither handled nor discarded.

### Example
```nex check
enum E { bad }

fn save() throws(E) { }

fn f() {
    _ = save()
}
```

```nex fails=NX0501
enum E { bad }

fn save() throws(E) { }

fn f() {
    save()
}
```

## members {status=checks group="Handling"}
```sig
r.len
```
A `Result` has no members, even the ones its success value has.

That is the one diagnostic for that result.

### Errors
- `NX0501`.

### Example
```nex fails=NX0501
import std.fs.{File, IoError}

fn f(take file: File) {
    let n = file.close().len
}
```

## print {status=checks group="Handling"}
```sig
print(r)
```
`print` does not accept a `Result`.

### Errors
- `NX0401`.

### Example
```nex fails=NX0401
enum E { bad }

fn load() -> u8 throws(E) {
    return 1
}

fn f() {
    let r = load()
    print(r)
}
```
