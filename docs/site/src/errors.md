---
title: Errors and results
module: Language
status: partly
summary: Typed failure with `throws`, `?`, `throw`, `catch` and `match`, and the rule that a `Result` must be handled.
order: 30
---
`throws(E)` gives a function one recoverable error type. It changes how the body spells successful and failing exits, and the caller receives an ordinary `Result<T, E>`. There is no exception unwinding, and an error is an ordinary value. The entries for the built-in enum are on [Result](result.html).

A failure that is a broken invariant is not an error value. It is a [trap](#s-failure-classes).

## Writing a fallible function

| Written inside a fallible function | Meaning to the caller |
|---|---|
| `fn load() -> T throws(E)` | `fn load() -> Result<T, E>` |
| `fn save() throws(IoError)` | `fn save() -> Result<void, IoError>` |
| `return value` | `.ok(value)` |
| Fall through or bare `return` when the result is `void` | `.ok()` |
| `throw .truncated` | `.err(DecodeError.truncated)` |
| `let x = load()?` | Bind the success value, or clean up and return the error |

A function may also write `-> Result<T, E>` explicitly and build values with `.ok(v)` and `.err(e)`. A returned result is never wrapped twice. [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 5, decides that only `throws` will declare a failing function. Where `?` crosses a function, the error types must be identical, or the function's error enum must have a `from` case that holds the operand's error. Otherwise convert with `catch` and `throw`.

## Failure classes

| Situation | Class |
|---|---|
| Ordinary `+ - *` or unary `-` overflow, division by zero, a dynamic index out of bounds, a false `assert` | Trap. No cleanup is promised |
| `get(i)` past the end | Not a failure. The result is `.none` |
| Allocation failure in `try_reserve` or `try_push`, a failed `File.open` or `close`, malformed input | Recoverable typed error |
| A failed `expect` in a test | Recorded, and the test fails |
| An error that reaches hosted `main` | Status 1 after normal cleanup |

## Diagnostics on this page

| Code | Raised when |
|---|---|
| `NX0501` | A `Result` is not handled |
| `NX0502` | `?` is used where it cannot propagate |
| `NX0503` | `throw` is wrong |
| `NX0504` | A `return` form or value is wrong, or a path has no value |

## throws clause {status=checks group="Declaring"}
```sig
fn name(params) -> T throws(E)
fn name(params) throws(E)
```
Declares that the function can fail with an error of type `E`.

`E` is one type, usually an enum, and it holds no view (`NX0208`). `throws` comes after the result and its `from` clause, and the header may break before it. A call of such a function yields `Result<T, E>`.

### Errors
- `NX0208`: `E` holds a view.
- `NX0102`: `throws E` without parentheses.

### Example
```nex check
enum DecodeError { missing_length, truncated }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    let n = usize(input[0])
    let body = input[1..]
    if n > body.len {
        throw .truncated
    }
    return body[..n]
}
```

```nex fails=NX0208
fn rest_of(input: View<u8>) -> usize throws(str) {
    return input.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn f() -> Result<T, E>` | `std::expected<T, E>` | Nex writes the error beside the success type |

## throw {status=checks group="Leaving"}
```sig
throw expression
```
Leaves a `throws` function with `.err(expression)` after cleaning up live bindings.

`throw` is accepted only in a function declared with `throws(E)`. The operand has type `E`, usually a contextual case such as `.bad(5)` that names a case of `E` and matches its payload. An explicit `-> Result` function, a function without `throws` and a `test` block reject it. A `throw` on a line followed by a line starting with `.` takes that line as its operand.

### Errors
- `NX0503`: no `throws`, an unknown case, a case of another enum, or a wrong payload.

### Example
```nex check
enum ParseError { bad(u8), eof }

fn first(input: View<u8>) -> u8 throws(ParseError) {
    if input.len == 0 {
        throw .eof
    }
    if input[0] == 0 {
        throw .bad(0)
    }
    return input[0]
}
```

```nex fails=NX0503
fn first_byte(input: View<u8>) -> u8 {
    throw .missing_length
}
```

```nex fails=NX0503
enum ParseError { bad(u8), eof }

fn f() -> u8 throws(ParseError) {
    throw .bad(true)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `return Err(e)` | `return std::unexpected(e)` | |

## return {status=checks group="Leaving"}
```sig
return
return expression
```
Leaves the function, and in a `throws` function wraps the value as `.ok`.

| Function | `return value` | Bare `return` or closing `}` |
|---|---|---|
| `-> T throws(E)`, `T` not `void` | A `T`, wrapped | Rejected on a path with no value |
| `throws(E)` with no result | Rejected | Gives `.ok()` |
| `-> T`, no `throws` | A `T` | Rejected on a path with no value |
| No result, no `throws` | Rejected | Allowed |
| `-> Result<T, E>` | A `Result`, `.ok(v)`, `.err(e)` or forwarded | Rejected, unless `T` is `void` and the code returns `.ok()` |

In a `throws` function, returning a `Result` value would wrap twice and is rejected. Write `return f(x)?`.

### Errors
- `NX0504`: wrong form or value type. A path reaching `}` without a value is reported at the `}`.

### Example
```nex check
enum DecodeError { missing_length }

fn first_byte(input: View<u8>) -> u8 throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[0]
}
```

```nex fails=NX0504
enum DecodeError { missing_length }

fn falls_off(input: View<u8>) -> u8 throws(DecodeError) {
    if input.len > 0 {
        return input[0]
    }
}
```

```nex fails=NX0504
enum DecodeError { missing_length }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn wrap(input: View<u8>) -> View<u8> throws(DecodeError) {
    return payload(input)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `return Ok(v)` | `return v;` into `std::expected` | Nex writes `return v` |

## The ? operator {status=checks group="Handling"}
```sig
expression?
```
Yields the success value of a `Result`, or returns its error from the enclosing function.

On `.ok` it yields the payload, which is `void` for `Result<void, E>`. On `.err` it cleans up live bindings and returns the error. A bare binding operand moves the whole `Result`, unless it is `Copy`, so a second `r?` is a use after move. `?` applies to one call or value, so chaining is `fetch()?.decode()?`. A `test` block also accepts `?` with any error type, and a propagated error fails the test.

### Errors
- `NX0502`: the operand is not a `Result` (an `Option`, a scalar and a view are refused), the function is not fallible, or the error types differ and no `from` case takes the operand's error.
- `NX0505`: two `from` cases of one enum hold the same type, or a `from` payload mentions a type parameter.
- `NX0203`, `NX0211`: a bare operand that was moved or is lent.

### Example
```nex check
enum DecodeError { missing_length }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[1..]
}

fn size_of(input: View<u8>) -> usize throws(DecodeError) {
    let data = payload(input)?
    return data.len
}
```

A case marked `from` lets `?` wrap one error type into the function's own. Only `?` converts, in one step.

```nex check
enum ParseError { short }

enum LoadError {
    parse(from ParseError),
    over_limit(u32),
}

fn parse() throws(ParseError) {
    throw .short
}

fn load() throws(LoadError) {
    parse()?
}
```

```nex fails=NX0505
enum ParseError { short }
enum LoadError { a(from ParseError), b(from ParseError) }
```

```nex fails=NX0502
fn f(o: Option<u8>) -> u8 {
    return o?
}
```

```nex fails=NX0502
import std.fs.{File, IoError}

enum DecodeError { short }

fn f() throws(DecodeError) {
    let file = File.open("a")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `expr?`, converts with `From` | No operator; test and return | Nex converts only through a `from` case, which runs no user code |

## catch with a fallback {status=checks group="Handling"}
```sig
expression catch fallback
```
Yields the success value, or evaluates the fallback when the result is an error.

The fallback is evaluated only on `.err`, the error value is dropped, and the fallback must have the success type. `catch` handles the result in any function. It binds looser than `+` and tighter than comparisons, so `a + b catch c` is `(a + b) catch c` today, which [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md) ruling 6 will reject. A view result borrows from both sides.

### Errors
- `NX0401`: the fallback type differs, or the operand is not a `Result`.
- `NX0202`: the fallback is a view of a local and the result escapes.

### Example
```nex check
enum DecodeError { short }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn size_or_zero(input: View<u8>) -> usize {
    let data = payload(input) catch []
    return data.len
}
```

```nex fails=NX0401
enum DecodeError { short }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn size_or_zero(input: View<u8>) -> usize {
    let data = payload(input) catch 0
    return data.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `unwrap_or_else(\|_\| fallback)` | `e.value_or(fallback)` | Nex evaluates the fallback lazily, as `unwrap_or_else` does |

## catch with a block {status=checks group="Handling"}
```sig
expression catch { ... }
expression catch |err| { ... }
```
Runs a block on error, with `err` naming the error.

A block has no value, so it is accepted when it returns or throws on every path, or when the success type is `void`. It is how a result is mapped to another error type.

### Errors
- `NX0401`: the block can complete normally and the success type is not `void`.

### Example
```nex check
import std.fs.{File, IoError}

enum AppError { open_failed }

fn run(path: str) throws(AppError) {
    let file = File.open(path) catch |err| {
        throw .open_failed
    }
    _ = file.close()
}
```

```nex fails=NX0401
enum E { bad }

fn load() -> u8 throws(E) {
    return 1
}

fn f() -> u8 {
    let x = load() catch |e| {
        print(e)
    }
    return x
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `let Ok(x) = r else { return }` | `if (!r) { return; }` | The block can name the error |

## match on a Result {status=checks group="Handling"}
```sig
match result { .ok(value) => ...  .err(error) => ... }
```
A `match` on a `Result` handles it, and must cover `.ok` and `.err` or use `_`.

For `Result<void, E>` the success pattern is `.ok()`. A pattern that binds a payload that is not `Copy` is rejected (`NX0210`), so use `?` for a `File`. All arms have one type, and a block arm is `void`.

### Errors
- `NX0402`: a case is not covered.
- `NX0210`: a non-`Copy` payload is bound.

### Example
```nex check
enum DecodeError { short }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn describe(input: View<u8>) -> usize {
    let r = payload(input)
    return match r {
        .ok(data) => data.len,
        .err(_) => 0,
    }
}
```

```nex fails=NX0402
enum DecodeError { short }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn describe(input: View<u8>) -> usize {
    let r = payload(input)
    return match r {
        .ok(data) => data.len,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `match r { Ok(d) => ..., Err(e) => ... }` | `if (r) ... else ...` | |

## Discarding with _ {status=checks group="Handling"}
```sig
_ = expression
```
Evaluates once and drops the result on purpose, including an owned payload.

With a bare non-`Copy` binding it moves the binding. `_ = save()?` propagates failure and ignores only success. `_ = expr` is accepted when `expr` is not a `Result`.

### Example
```nex check
import std.fs.{File, IoError}

fn finish(take file: File) {
    _ = file.close()
}
```

```nex fails=NX0501
import std.fs.{File, IoError}

fn close_it(take file: File) throws(IoError) {
    file.close()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `let _ = f();` | `static_cast<void>(f());` | Rust only warns on an unused `Result` |

## Unhandled results {status=checks group="Handling"}
```sig
let r = save()      // NX0501 if r is never handled
```
A value of type `Result` must be handled on every path that leaves its scope normally or by `return`.

A result is handled by `?`, `match`, `catch`, `_ =`, returning it, passing it as an argument, or storing it in a field, element or payload. Moving it to another binding passes the duty on. Paths that leave by `?` or `throw` are not counted. A bare call whose result is a `Result` is reported at the statement, a binding at its `let`, a parameter at the `return` or `}` that drops it, and a `var` assigned over while unhandled at the assignment. A member access on a `Result` is `NX0501` too.

### Errors
- `NX0501`.

### Example
```nex check
import std.fs.{File, IoError}

fn keep(take file: File) throws(IoError) {
    let r = file.close()
    _ = r?
}
```

```nex fails=NX0501
import std.fs.{File, IoError}

fn keep(take file: File) {
    let r = file.close()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `#[must_use]` lint | `[[nodiscard]]` warning | An error in Nex |

## Errors from main {status=partly group="Program boundary"}
```sig
fn main() throws(E)
```
An error that leaves `main` gives process status 1 after normal cleanup.

A hosted `main` may be `fn main()` (status 0), `fn main() -> i32` (explicit status) or `fn main() throws(E)`. The runtime adapter attempts to write a short static error name to standard error, and a failure to report does not change the status. No native code exists yet, so only the checking of these forms is real.

### Example
```nex check
import std.fs.{File, IoError}

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn main() -> Result<(), E>` | Return a status from `main` | |

## Errors from other modules {status=partly group="Program boundary"}
```sig
throws(records.DecodeError)
```
A type of another module is written with its module path and is the same type however it is spelled.

`records.DecodeError`, `DecodeError` after `import records.{DecodeError}`, and `DecodeError` inside `records` are one type, so `?` works across them. A `throw .truncated` then names a case of it. A single-file check cannot show two modules.

### Errors
- `NX0502`: the error types differ.

### Example
```nex
// src/records.nex
pub enum DecodeError { missing_length, truncated }

pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    return input[1..]
}

// src/decode.nex
import records

fn first_len(input: View<u8>) -> usize throws(records.DecodeError) {
    let data = records.payload(input)?
    return data.len
}
```
