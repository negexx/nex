---
title: Access modes
module: Language
status: partly
summary: What a call may do to its arguments, when a value moves, and which uses `nex check` rejects.
order: 10
---
Every parameter has one of three modes: `read`, `edit` or `take`. The signature states the mode, and it says at a glance who owns the value after the call and whether the call may change it. A parameter with no written mode is `read`. A call may write `edit` before an argument that it lends for change, and must do so for `replace`.

A value that is not `Copy` moves when it is handed to a new owner. Nex writes no marker for a move either. After a move the old binding holds nothing, and using it is rejected. Exclusive access (`edit`) and live views add further rules, which [views and origins](views-and-origins.html) completes.

Two kinds of binding matter. An owning binding holds a non-view type, such as a `Vec<T>`, a `File`, an array, a struct or an integer. A view binding holds a `View<T>`, a `ViewMut<T>`, a `str` or an `Option` of one. The root binding of a place is the name before its first `.` or `[`, so the root of `pair.first[2]` is `pair`.

## The three modes

| Mode | The callee may | After the call |
|---|---|---|
| `read` | Read the argument. It cannot mutate, move or destroy it | The caller still owns it |
| `edit` | Read and mutate it, with exclusive access during the call | The caller still owns it |
| `take` | Own it. A non-`Copy` argument moves into the callee | A moved argument is unusable. A `Copy` argument is copied and the original stays |

## Diagnostics on this page

| Code | Raised when |
|---|---|
| `NX0201` | An owner is edited or taken while a view of it is live |
| `NX0203` | A binding is used after it was moved |
| `NX0204` | Two arguments of one call conflict over one root binding |
| `NX0207` | An `edit` use of something that is not a mutable place |
| `NX0209` | An owner is read while a `ViewMut` of it is live |
| `NX0210` | A field is moved out where it may not be |
| `NX0211` | A value is moved out of an element or out of a lent binding |
| `NX0212` | An `edit` or `take` marker at a call is wrong or missing |

## When one mistake breaks two rules

`nex check` reports one diagnostic for one mistake. For one access, the first of these applies: `NX0210` or `NX0211`, `NX0208`, `NX0207`, `NX0201`, `NX0203`, `NX0202`, `NX0209`, `NX0204` ([ADR 0019](https://github.com/negexx/nex/blob/main/docs/decisions/0019-loan-rulings.md)).

## read parameter {status=checks group="Modes"}
```sig
fn name(x: T)
fn name(read x: T)
```
Lends the argument to the callee, which may read it and nothing else. `read` is the default when no mode is written.

The caller keeps the value and may use it again at once. A `read` parameter is not a mutable place, so the callee cannot assign to it, pass it on for `edit`, or move it out. A read owner may be passed to several `read` parameters of one call.

A written `read` is decided to be cut ([ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 30), and it is still accepted today.

### Errors
- `NX0207`: the callee edits the parameter.
- `NX0211`: the callee moves it, for example with `let y = x` on a non-`Copy` type.

### Example
```nex check
fn len_of(packet: Vec<u8>) -> usize {
    return packet.len
}

fn twice(packet: Vec<u8>) -> usize {
    return len_of(packet) + len_of(packet)
}
```

```nex fails=NX0211
fn consume(take packet: Vec<u8>) { }

fn leak(packet: Vec<u8>) {
    consume(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn f(x: &T)` | `void f(const T& x)` | Nex writes no `&` at the call or in the type |

## edit parameter {status=checks group="Modes"}
```sig
fn name(edit x: T)
```
Gives the callee exclusive read and write access to the caller's value for the length of the call.

The argument must be a mutable place: a `var` binding, an `edit` or `take` parameter, `self` in an `edit fn` or `take fn`, or a field or element of one of these. The call may mark the argument with [`edit`](#edit-at-the-call-site). The callee may change the value but may not move it out, because the caller still owns it.

A `View<T>`, `str`, or an `Option` or `Result` of a view cannot be an `edit` parameter (`NX0208`). A `ViewMut<T>` parameter must be `edit`.

### Errors
- `NX0207`: the argument is not a mutable place.
- `NX0204`: another argument of the same call has the same root binding.
- `NX0201`: a live view of the argument's root exists.

### Example
```nex check
fn reset(edit packet: Vec<u8>) {
    packet.clear()
}

fn tidy(edit scratch: Vec<u8>, take spare: Vec<u8>) {
    reset(scratch)
    reset(spare)
}
```

```nex fails=NX0207
fn reset(edit packet: Vec<u8>) {
    packet.clear()
}

fn tidy(packet: Vec<u8>) {
    reset(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn f(x: &mut T)` | `void f(T& x)` | Rust requires `&mut` at the call. In Nex the `edit` marker is optional, and C++ does not check exclusivity |

## take parameter {status=checks group="Modes"}
```sig
fn name(take x: T)
```
Transfers the argument to the callee, which owns it from then on.

A non-`Copy` argument moves, and the caller's binding cannot be used again. A `Copy` argument is copied and the original stays usable. A `take` argument moves its binding when it is evaluated, not when the call starts, so a later argument of the same call that mentions it is already a use after move. The callee may move the value on, or leave it, in which case it is cleaned up when the callee returns.

A `take` parameter is consumed even when the call fails. A view cannot be a `take` parameter (`NX0208`), because a view is not owned.

### Errors
- `NX0203`: the caller uses the binding afterwards.
- `NX0211`: the argument is a `read` or `edit` parameter of the caller.
- `NX0204`: an earlier `read` or `edit` argument names the same root.

### Example
```nex check
fn consume(take packet: Vec<u8>) { }

fn send(take packet: Vec<u8>) {
    consume(packet)
}
```

```nex fails=NX0203
fn consume(take packet: Vec<u8>) { }

fn send(take packet: Vec<u8>) {
    consume(packet)
    consume(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn f(x: T)` | `void f(T x)` with `std::move` at the call | Nex needs no `std::move` and rejects use after move. C++ leaves a valid but unspecified object |

## Method receivers {status=checks group="Modes"}
```sig
fn name()
edit fn name()
take fn name()
static fn name()
```
A method receiver follows the same three modes, written before `fn`, and a `static fn` has none.

A plain `fn` reads `self`. An `edit fn` mutates it and needs a mutable place as its receiver. A `take fn` consumes it, on success and on failure. A `static fn` is called on the type, as in `File.open(path)`, and calling it through a value is `NX0301`. Inside a method a bare field name means `self.field`. A method is not found by a bare name: write `self.name()`.

### Errors
- `NX0207`: an `edit fn` is called on something that is not a mutable place.
- `NX0203`: the receiver is used after a `take fn`.
- `NX0301`: a `static fn` is called on a value.

### Example
```nex check
struct Counter {
    count: usize,

    fn is_empty() -> bool {
        return count == 0
    }

    edit fn bump() {
        count += 1
    }

    take fn finish() -> usize {
        return count
    }

    static fn new() -> Counter {
        return Counter { count: 0 }
    }
}

fn run() -> usize {
    var c = Counter.new()
    c.bump()
    let empty = c.is_empty()
    return c.finish()
}
```

```nex fails=NX0203
struct Counter {
    count: usize,

    take fn finish() -> usize {
        return count
    }
}

fn run(take c: Counter) -> usize {
    let a = c.finish()
    return c.finish()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&self`, `&mut self`, `self`, no `self` | `const` member, member, `&&`-qualified member, `static` member | A consumed receiver in C++ stays usable by the language |

## Mutable place {status=checks group="Modes"}
```sig
var x    edit x    take x    self    x.field    x[i]
```
A mutable place is a location that may be assigned to or lent for `edit`.

These are mutable places:
- A `var` binding.
- An `edit` or `take` parameter. A `take` parameter is never a view.
- `self` inside an `edit fn` or `take fn`.
- A field or element of a mutable place.
- An element reached through a `ViewMut<T>` that is an `edit` parameter or a local `let` or `var` binding.

These are not: a `let` or `const` binding that is not a `ViewMut`, a `read` parameter, the `self` of a plain method, a call result, and any element reached through a `View<T>` or `str`, even when a `var` holds the view. A `var` view binding may be rebound to another view, which writes no element.

### Errors
- `NX0207`: an assignment or an `edit` use of something else.

### Example
```nex check
fn rebind_view(input: View<u8>, other: View<u8>) -> usize {
    var view: View<u8> = input
    view = other
    return view.len
}
```

```nex fails=NX0207
fn count_up() {
    let total: usize = 0
    total += 1
}
```

```nex fails=NX0207
fn write_shared(input: View<u8>) {
    var view: View<u8> = input
    view[0] = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `let mut`, `&mut T` | Non-`const` lvalue | A `let` owner in Nex can still be consumed by a `take` use |

## Copy types {status=checks group="Moves"}
```sig
T: Copy
```
A `Copy` value is duplicated wherever another value would move, and the original stays usable.

| Type | `Copy` |
|---|---|
| `bool`, every integer type, `f32`, `f64` | Yes |
| `View<T>`, `str` | Yes. A copy is another view with the same origin |
| An enum with no payload case | Yes |
| `Option<T>`, `Result<T, E>` | Yes when every type argument is `Copy`, and `void` is |
| A struct, or an enum with a payload | No, unless declared `@derive(Copy)` with `Copy` fields (Prototype, not built) |
| `ViewMut<T>`, `[T; n]`, `Vec<T>`, `String`, `File` | No |

A struct or enum that contains a type marked No is not `Copy`. No deep copy is ever implicit. Copying a view does not end the borrow.

### Errors
- `NX0203`: a non-`Copy` value is used after the binding that was meant to copy it moved it.

### Example
```nex check
fn total(input: View<u8>, n: usize) -> usize {
    let again = input
    let m = n
    return again.len + input.len + m
}
```

```nex fails=NX0203
fn peek(packet: Vec<u8>) { }

fn dup(take packet: Vec<u8>) {
    let copy = packet
    peek(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Copy` trait, derived | Copy constructor | Nex has no user-defined copy. Deep copies will be named calls such as `clone`, which is not built |

## Implicit transfer {status=checks group="Moves"}
```sig
take argument    let x = v    x = v    return v    throw v    v?    _ = v    match arm    field, element, payload
```
A move gives ownership of a whole non-`Copy` value to another place, at a fixed set of sites and with no marker.

| Site | Example |
|---|---|
| Argument for a `take` parameter, or receiver of a `take fn` | `consume(packet)`, `file.close()` |
| Initializer of a binding | `let moved = packet` |
| Right side of an assignment | `holder.buf = packet` |
| Operand of `return` or `throw` | `return packet` |
| Operand of `?`, of `_ =`, and operand and fallback of `catch`, when a bare binding | `r?`, `_ = r` |
| Value of a `match` arm, when a bare binding or a movable field | `.some(_) => packet` |
| Field initializer, array element, case payload | `Holder { buf: packet }`, `[packet]`, `.some(packet)` |

Any other mention is a use and moves nothing: passing to a `read` or `edit` parameter, reading `len`, indexing and forming a view. Parentheses change nothing. A `match` arm and a `catch` fallback pass their position through, so the binding moves when that path is taken. Only a `let` or `var` binding, a `take` parameter and `self` in a `take fn` can be moved from. A scrutinee that is a place is not moved unless [`match take`](types.html#match) is written. A field that may be moved is listed under [partial moves](#partial-moves).

### Errors
- `NX0211`: the value is lent to this function (`read` or `edit` parameter) or by a pattern, or is an element.
- `NX0210`: a field is moved out where it may not be.

### Example
```nex check
fn consume(take packet: Vec<u8>) { }

fn pass_on(take packet: Vec<u8>) {
    let moved = packet
    consume(moved)
}
```

```nex fails=NX0211
fn consume(take packet: Vec<u8>) { }

fn pass_on(edit packet: Vec<u8>) {
    consume(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Move on by-value use | `std::move` | Nex has no explicit move operator. A `ViewMut` moves too, and passing it for `edit` reborrows it |

## Use after move {status=checks group="Moves"}
```sig
consume(v)
use(v)        // NX0203
```
Using a moved binding in any way is rejected until a new value is assigned to it.

Reading a field or `len`, indexing, calling a method, forming a view, moving again and returning all count. The diagnostic is at the first rejected use and also shows the move and the kind of site. A use needs the value on every path that reaches it. Code that cannot be reached gets no ownership diagnostics. Assigning to a moved `var` makes it usable again and cleans up nothing.

### Errors
- `NX0203`.

### Example
```nex check
fn consume(take packet: Vec<u8>) { }
fn peek(packet: Vec<u8>) { }

fn restart(take first: Vec<u8>, take second: Vec<u8>) {
    var current = first
    consume(current)
    current = second
    peek(current)
}
```

```nex fails=NX0203
fn consume(take packet: Vec<u8>) { }
fn peek(packet: Vec<u8>) { }

fn twice(take packet: Vec<u8>) {
    consume(packet)
    peek(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `error[E0382]` | Accepted by the language | C++ tools may warn, but the program compiles |

## Moves across branches {status=checks group="Moves"}
```sig
if c { consume(v) }
use(v)        // NX0203
```
After an `if` chain or a `match`, a binding is available only if every branch that continues leaves it available.

A branch ending in `return` or `throw` does not continue. A successful `?` does continue. An `if` with no `else` has an empty branch that continues. The right operand of `&&` and `||` and the fallback of `catch` each count as a branch. A `var` moved on a branch and assigned again on that branch is available.

### Errors
- `NX0203`, at the first use after the merge.

### Example
```nex check
fn consume(take packet: Vec<u8>) { }
fn peek(packet: Vec<u8>) { }

fn route(take packet: Vec<u8>, flag: bool) {
    if flag {
        consume(packet)
        return
    }
    peek(packet)
}
```

```nex fails=NX0203
fn consume(take packet: Vec<u8>) { }
fn peek(packet: Vec<u8>) { }

fn route(take packet: Vec<u8>, flag: bool) {
    if flag {
        consume(packet)
    }
    peek(packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Same flow analysis | Not checked | |

## Moves in loops {status=checks group="Moves"}
```sig
for _ in a..b { consume(v) }    // NX0203
```
A move in a loop body must be undone before the next pass, and may leave the binding moved after the loop.

A move that reaches the end of the body without a restoring assignment is a use after move in the next pass, reported at the move. After the loop a binding is moved if some path that leaves the loop normally has it moved: the zero-pass path, or a finished pass. A path that moves and then leaves by `return`, `throw` or a failing `?` does not count. A binding declared inside the body is new in every pass.

### Errors
- `NX0203`.

### Example
```nex check
fn consume(take packet: Vec<u8>) { }
fn peek(packet: Vec<u8>) { }

fn first_only(take packet: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(packet)
        return
    }
    peek(packet)
}
```

```nex fails=NX0203
fn consume(take packet: Vec<u8>) { }

fn drain(take packet: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(packet)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `value moved here, in previous iteration of loop` | Not checked | |

## Partial moves {status=checks group="Moves"}
```sig
let x = owner.field      // moves one field out of an owned struct
```
One field may be moved out of a struct that the function owns ([ADR 0055](https://github.com/negexx/nex/blob/main/docs/decisions/0055-field-moves-and-replace.md)).

The owner is a `let`, a `var`, a `take` parameter, an owned pattern binding, or `self` in a `take fn`. The field is unusable, and the struct cannot be used as a whole, until the field is assigned again, which needs a mutable place. The other fields stay usable. Nested fields, fields of a temporary, of an element or of a borrowed struct, and any field of a struct with a `drop` block, do not move. Reading a `Copy` field copies it.

### Errors
- `NX0210`: the field may not be moved.
- `NX0203`: a moved field, or the whole value, is used.

### Example
```nex check
struct Pair { first: Vec<u8>, second: Vec<u8> }

fn peek(packet: Vec<u8>) { }

fn inspect_first(pair: Pair) {
    peek(pair.first)
}
```

```nex fails=NX0210
struct Pair { first: Vec<u8>, second: Vec<u8> }

fn split(pair: Pair) -> Vec<u8> {
    return pair.first
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Partial moves allowed for types without `Drop` | `std::move(p.first)` leaves the object alive | Nex moves one level only, and rejects a later use of the field |

## replace {status=checks group="Moves"}
```sig
fn replace<T>(edit place: T, take fresh: T) -> T
```
Puts `fresh` into a mutable place and returns the value that the place held.

It takes a value out of a place that the function does not own, such as an `edit` parameter, an element or an `Option` slot. It is a prelude function, and a program's own `replace` hides it. The first argument is written with `edit`. The place is evaluated once, with its index check, before `fresh`, and nothing is cleaned up during the call. `T` may not hold a view or an `Allocator`.

### Errors
- `NX0212`: the first argument has no `edit`.
- `NX0207`: the place cannot change.
- `NX0602`: `T` may not be a type argument.

### Example
```nex check
fn rotate(edit current: Vec<u8>, take fresh: Vec<u8>) -> Vec<u8> {
    return replace(edit current, fresh)
}
```

```nex fails=NX0212
fn rotate(edit current: Vec<u8>, take fresh: Vec<u8>) -> Vec<u8> {
    return replace(current, fresh)
}
```

## Edit exclusivity {status=checks group="Exclusivity"}
```sig
f(edit_param, any_other_use_of_same_root)     // NX0204
```
An `edit` argument has sole access to its root binding for the length of the call.

Arguments are evaluated left to right, the receiver first. The exclusive access of an `edit` argument begins after all arguments are evaluated. A `read` argument or a view holds a read borrow until the call returns. A `Copy` value such as `p.len` is copied when it is evaluated and holds no borrow. Conflicts are decided by root binding, so a view of one field conflicts with an edit of another.

| Arguments of one call with one root | Outcome |
|---|---|
| `take`, then any mention of the root | `NX0203` at the later argument |
| `read` or `edit`, then `take` of a non-`Copy` root | `NX0204` |
| `edit` with `edit` or `read`, in either order | `NX0204` at the later argument |
| `read` with `read` | Accepted |
| A `Copy` value read from the root, with an `edit` argument | Accepted |
| A live view binding of the root, with `edit` or `take` | `NX0201` |

A later argument whose evaluation edits or moves a root that an earlier argument holds is rejected: `NX0204` for an edit, `NX0203` for a move. A call that only reads the root conflicts with nothing.

Decided, not implemented (ruling 19): different named fields will not conflict within a function.

### Errors
- `NX0204`, `NX0203`, `NX0201`.

### Example
```nex check
fn exchange(edit a: Vec<u8>, edit b: Vec<u8>) { }
fn resize(edit packet: Vec<u8>, n: usize) { }

fn merge(edit first: Vec<u8>, edit second: Vec<u8>) {
    exchange(first, second)
    resize(first, first.len)
}
```

```nex fails=NX0204
fn exchange(edit a: Vec<u8>, edit b: Vec<u8>) { }

fn merge(edit packet: Vec<u8>) {
    exchange(packet, packet)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Two `&mut` borrows are `error[E0499]`, field-precise | Aliasing references are legal | Nex decides by the whole root binding today |

## ViewMut exclusivity {status=checks group="Exclusivity"}
```sig
let w: ViewMut<T> = owner
use(owner)        // NX0209 while w is live
```
A live `ViewMut` is exclusive, so its owner may not even be read.

A `ViewMut` is live from its creation to its last use. A read of the owner in that span is rejected. A read after the last use is accepted. An `edit` or `take` use of the owner in that span is `NX0201`.

### Errors
- `NX0209`, `NX0201`.

### Example
```nex check
fn peek(packet: Vec<u8>) { }

fn read_after_last_use(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    w[0] = 1
    peek(packet)
}
```

```nex fails=NX0209
fn peek(packet: Vec<u8>) { }

fn fill_then_read(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    peek(packet)
    w[0] = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut` blocks all other use until its last use | `std::span` has no such rule | |

## Consuming methods and close {status=checks group="Consumption"}
```sig
take fn close() throws(IoError)
```
A `take fn` consumes its receiver whether it succeeds or fails.

After `file.close()` the binding `file` is moved, and a second `close` is a use after move. When `close` fails, `?` returns the error and the file is not cleaned up twice. A `File` that is never closed is cleaned up at the end of its scope, and that fallback cannot report a flush failure.

Decided, not implemented (ruling 34): letting a written `File` go on a successful path without `close()` will be an error.

### Errors
- `NX0203`, `NX0501` when the result of `close` is discarded.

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
    file.close()?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `drop` ignores close errors | `std::fstream::close` sets a flag | Nex makes `close` a consuming, fallible call |

## Take arguments of failing calls {status=checks group="Consumption"}
```sig
files.push(file)?     // file is consumed even on failure
```
A `take` argument is consumed even when the call returns an error.

`push` and `push_reserved` follow the rule. On success the vector owns the element. On failure the callee cleans the value up once, and the caller does not. A `Copy` value is copied. In `match files.push(file) { ... }` the binding has moved in every arm.

### Errors
- `NX0203`.

### Example
```nex check
import std.fs.{File}

fn store(edit files: Vec<File>, take file: File) throws(AllocError) {
    files.push(file)?
}
```

```nex fails=NX0203
import std.fs.{File}

fn touch(file: File) { }

fn store(edit files: Vec<File>, take file: File) throws(AllocError) {
    files.push(file)?
    touch(file)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| The value is moved into the call | A moved-from object remains | |

## edit at the call site {status=partly group="Calls"}
```sig
f(edit x)
```
A call may write `edit` before an argument that the callee can change.

The marker changes no meaning and may be left out, except on the first argument of `replace` ([ADR 0054](https://github.com/negexx/nex/blob/main/docs/decisions/0054-call-site-edit.md)). Nothing is written for a `read` argument or a method receiver. A `take` parameter has its own marker, `take`, which a named non-`Copy` argument needs ([ADR 0058](https://github.com/negexx/nex/blob/main/docs/decisions/0058-call-site-take.md)). [ADR 0021](https://github.com/negexx/nex/blob/main/docs/decisions/0021-feature-audit-rulings.md), ruling 1, decides that `edit` will be required everywhere; that is not built.

### Errors
- `NX0212`: the parameter of a marked argument is not `edit`.

### Example
```nex check
fn reset(edit packet: Vec<u8>) {
    packet.clear()
}

fn run(edit scratch: Vec<u8>) {
    reset(edit scratch)
    scratch.clear()      // a receiver takes no marker
}
```

```nex fails=NX0212
fn size(packet: Vec<u8>) -> usize {
    return packet.len
}

fn run(edit scratch: Vec<u8>) -> usize {
    return size(edit scratch)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f(&mut x)` | `f(x)` | Nex marks only mutation, and does not require it yet |
