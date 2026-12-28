---
title: Cleanup
module: Language
status: partly
summary: When owned values are released, in what order, and the planned `drop` hook.
order: 70
---
A value with cleanup is a `Buffer`, a `String`, a `File`, or a type that contains one. Each has one current owner, and that owner releases it. A move transfers the duty. A borrow leaves it with the original owner. No tracing collector or reference counting is involved.

Cleanup is observable only when a program runs, and nothing runs today. It never makes a program accepted or rejected, except through the move and view rules on [access modes](access-modes.html) and [views](views-and-origins.html). `nex check --emit=cfg` shows the scope ends that a backend would use. There is no `defer` or `errdefer`: an owning value carries its obligation with it.

## Summary of the order

- Scope exit cleans bindings in reverse initialization order. `take` parameters were initialized before locals, so they go last, in reverse parameter order.
- `return`, `throw` and a failing `?` clean every initialized binding, innermost scope first.
- A temporary is cleaned at the end of its statement, in reverse creation order.
- A trap promises no cleanup.

## Scope exit {status=checks group="Order"}
```sig
{ let a = ...  let b = ... }     // b, then a
```
When a scope ends, each binding that holds a value with cleanup is released in reverse initialization order.

A moved value is not released at its old place. A value moved on only some paths is released only on the paths where it is still held. `?`, `catch` and `_ =` move a bare operand, so `r` in `r?` is not released twice. An unused value is still released, and there is no unused-value diagnostic.

### Example
```nex check
import std.fs.{File, IoError}

fn touch(file: File) { }

fn run() throws(IoError) {
    let first = File.open("a.bin")?
    let second = File.open("b.bin")?
    second.close()?
    touch(first)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Locals drop in reverse declaration order | Destructors run in reverse construction order | Same shape |

## Early exit {status=partly group="Order"}
```sig
return    throw    expr?
```
Leaving early releases everything initialized so far, innermost scope first, then returns.

A binding not yet initialized is not released. Returned values and errors are handed to the caller without also being released here. In the example, a failed second `open` releases `first` before the error returns, and a failed `second.close()?` releases `first` only, since `close` consumed `second`.

### Example
```nex check
import std.fs.{File, IoError}

fn run() throws(IoError) {
    let first = File.open("a.bin")?
    let second = File.open("b.bin")?
    second.close()?
    first.close()?
}
```

## Temporaries and arguments {status=partly group="Order"}
```sig
f(make(), may_fail()?)
```
A temporary owner is released at the end of the statement that creates it.

If `return`, `throw` or a failing `?` leaves the statement early, its temporaries and the bindings of its `match` arms and `catch` blocks are released in reverse creation order before outer bindings. Arguments and field initializers are evaluated left to right. If a later one fails, the earlier results are released first. A struct or array under construction releases only the parts already built.

### Example
```nex check
fn pass(take b: Buffer<u8>) -> Buffer<u8> {
    return b
}

fn temp_len(take b: Buffer<u8>) -> usize {
    return pass(b)[..1].len
}
```

## Assignment over a value {status=partly group="Order"}
```sig
var x = old
x = new
```
The new value is evaluated, then the old value is released, then the new one is stored.

The `var` keeps its place in the cleanup order. If evaluating the new value fails, the old one is untouched until scope exit. Assigning to a moved `var` releases nothing.

### Example
```nex check
fn consume(take packet: Buffer<u8>) { }

fn refill(take first: Buffer<u8>, take second: Buffer<u8>) {
    var current = first
    current = second
    consume(current)
}
```

```nex fails=NX0203
fn consume(take packet: Buffer<u8>) { }

fn refill(take first: Buffer<u8>) {
    var current = first
    consume(current)
    consume(current)
}
```

## Order inside one value {status=decided group="Order"}
```sig
struct S { a: A, b: B }      // b, then a
```
Fields are released in reverse declaration order, and array and `Buffer` elements from the last to the first.

A `Buffer` is released after its elements. An enum releases the payloads of the case it holds, last to first. The reference marks this Draft. For a partly built struct, only completed fields are released in reverse actual initialization order, which the ownership proposal recommends and no accepted record decides.

### Example
```nex
struct Pair { first: Buffer<u8>, second: Buffer<u8> }
// a Pair releases second, then first
```

## Consuming calls {status=checks group="Order"}
```sig
file.close()?      files.try_push(file)?
```
A consuming call transfers the duty to the callee, on success and on failure.

So `close` releases the file exactly once, and the old binding cannot release it again. A `File` never closed is released at scope end, and that fallback cannot report a flush failure. See [access modes](access-modes.html#consuming-methods-and-close).

### Errors
- `NX0203`: the consumed binding is used again.

### Example
```nex check
import std.fs.{File, IoError}

fn run() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
}
```

```nex fails=NX0203
import std.fs.{File, IoError}

fn run() throws(IoError) {
    let file = File.open("records.bin")?
    _ = file.close()
    file.close()?
}
```

## drop block {status=decided group="User cleanup"}
```sig
drop { ... }
```
A struct's own cleanup hook, run before its fields are released.

Decided in [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md) (rulings 17 and 40) and not built: `nex check` rejects the syntax. The block has no name, parameters or result, cannot be called and cannot fail. It runs before the fields, which are cleaned in reverse declaration order. A type with `drop` cannot be `Copy` and no single field can be moved out of it. `drop` always runs, exactly once for every value: a `take fn close()` that releases the resource marks it released, for example by zeroing the handle, and `drop` checks that. No word switches `drop` off. How this reads with a trap or a partly built value is an open point of the ADR.

### Example
```nex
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

```nex fails=NX0102
struct Registration {
    id: u64,
    drop { }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `impl Drop for T` | Destructor | Nex's block cannot be called or fail |

## Unclosed written files {status=decided group="User cleanup"}
```sig
file.close()?      _ = file.close()
```
Letting a `File` that was written to go unclosed on a successful path will be an error.

Decided in ADR 0021 ruling 34 and not built. It applies when a function writes to a `File` it owns. Read-only use, early exits by `?` or `throw`, and files that are returned, passed on or stored are not reported. `_ = file.close()` ignores failure on purpose. Which operations count as writing is open.

### Example
```nex
fn save(take file: File) throws(IoError) {
    write_header(file)      // a write operation; the file API is not designed yet
    file.close()?
}
```
