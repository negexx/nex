---
title: Views and origins
module: Language
status: partly
summary: How a view is formed, how long it lives, which owner it borrows from, and how a signature states that.
order: 20
---
A view type is `View<T>`, `ViewMut<T>` or `str`. A view owns no elements. It records a start and a length into storage that another binding owns. That binding is the owner, and it is the view's origin. A view of static data has no owner.

Two rules are Core. A view never outlives its owner, and a live view blocks changes to its whole owner. `nex check` enforces both inside one function at a time, and it follows what a call returns or may store from the signature of the callee alone. Origin inference and the `from` clause are Prototype hypotheses ([ADR 0006](https://github.com/negexx/nex/blob/main/docs/decisions/0006-origin-clause.md)).

The types that contain borrowable storage, and so can own views, are the view types, `[T; n]`, `Buffer<T>`, `String`, and any struct, enum, `Option` or `Result` with such a field or payload. A `File` is not one.

## Diagnostics on this page

| Code | Raised when |
|---|---|
| `NX0201` | An owner is edited or taken while a view of it is live |
| `NX0202` | A view is used after its owner is gone |
| `NX0205` | A returned view has an origin other than the declared or inferred one |
| `NX0206` | A signature's origin is missing or wrong |
| `NX0207` | A `ViewMut` is formed from something that is not a mutable place |
| `NX0208` | A view is stored where none may be |

## Known rejections of safe programs

The checker reads only a callee's signature, so some safe programs are rejected. After `fill(out, scratch)` with `edit out: ViewMut<View<u8>>`, a later edit through `scratch` is `NX0201`. A local array used as scratch space beside a `ViewMut` of views is `NX0202`. Element types are not compared. See [ADR 0023](https://github.com/negexx/nex/blob/main/docs/decisions/0023-call-loans.md).

## Forming a view {status=checks group="Forming"}
```sig
owner            // as a View<T> parameter, result or annotated binding
owner[a..b]   owner[a..]   owner[..b]   owner[..]
view[a..b]
```
A view is formed in constant time, copies no element, and takes its origin from what it was formed from.

| Written | Result | Origin |
|---|---|---|
| An array or `Buffer<T>` where a `View<T>` is expected (argument, `return`, `let` or `var`) | View of the whole owner | The owner |
| A range of an array or `Buffer<T>` (Prototype) | Subview | The owner |
| A range of a view (Prototype) | Subview | The origin of that view |
| `let w = view` or passing a view on | Another view | The same origin |
| A call whose result holds a view | The callee's view | See [the from clause](#from-clause) |
| A string literal, an all-literal array literal, a named constant | View of static data | None |

Bounds are `usize`. The range checks `a <= b <= len` run when the program runs and trap. A constant bound past a fixed array's length is `NX0406`. A subview of a subview keeps the first owner borrowed. A view formed through a field path has the root binding as its owner. An assignment, `_ =`, a field, a payload, an array element and a `const` do not convert an owner to a view. A `ViewMut<T>` does not convert to `View<T>` (`NX0401`; ruling 20 of ADR 0021 plans it). Parentheses change nothing.

### Errors
- `NX0401`: an owner where a view is expected in a position that does not convert.
- `NX0406`: a constant bound outside a fixed array.

### Example
```nex check
fn demo(input: View<u8>, edit packet: Buffer<u8>) -> usize {
    let whole: View<u8> = packet
    let tail = input[1..]
    let again = tail
    return whole.len + tail.len + again.len
}
```

```nex fails=NX0406
fn f() -> usize {
    let bytes: [u8; 2] = [1, 2]
    let tail = bytes[3..]
    return tail.len
}
```

### Cost
No allocation and no element copy. The result holds a loan on the owner.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&v[a..b]` | `std::span(v).subspan(a, b - a)` | Rust checks the borrow. `std::span` does not |

## Forming a ViewMut {status=checks group="Forming"}
```sig
let w: ViewMut<T> = owner      // owner must be a mutable place
```
A `ViewMut<T>` grants exclusive access and can only be formed from a mutable place.

A mutable place is a `var` binding, an `edit` or `take` parameter, or a field or element of one. A `let` or `const`, a `read` parameter, a call result and a literal are refused. A `View<T>` or `str` binding is shared, so no `ViewMut` can come from it, even when it is a `var`.

A range of a `ViewMut` is a `ViewMut`. A part of one may only be an `edit` argument, such as `fill(w[1..])`, or the base of an immediate element read, write or `len`.

### Errors
- `NX0207`.

### Example
```nex check
fn demo(edit packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
    w[0] = 1
}
```

```nex fails=NX0207
fn demo(packet: Buffer<u8>) {
    let w: ViewMut<u8> = packet
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut v[..]` | `std::span<T>` over non-`const` data | C++ does not enforce exclusivity |

## Uses of a view {status=checks group="Lifetime"}
```sig
v.len   v[i]   v.get(i)   f(v)   return v   let w = v   v[a..b]
```
These uses keep a view live up to the point where they happen.

Reading it, passing it in any mode, returning it, storing it, deriving a subview, and using a value derived from it that still holds a view (a `Result<View<u8>, E>`, or `data` bound in a `match` arm) all count. A value that holds no view, such as `v[0]` or `v.len`, does not keep it live. Declaring a view and never using it, shadowing it and the end of its scope are not uses. A view stored through a `ViewMut` of views is held by that parameter, and the function's exit counts as a use.

### Errors
- `NX0201` at a conflicting edit or take that comes before a later use.

### Example
```nex check
enum DecodeError { missing }

fn first_and_size(edit packet: Buffer<u8>) -> usize throws(DecodeError) {
    let bytes: View<u8> = packet
    let first = bytes[0]
    let size = bytes.len
    packet.clear()
    return size + usize(first)
}
```

```nex fails=NX0201
fn f(edit packet: Buffer<u8>) -> usize {
    let bytes: View<u8> = packet
    packet.clear()
    return bytes.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Non-lexical lifetimes | Not tracked | |

## Borrow lifetime and last use {status=checks group="Lifetime"}
```sig
let v: View<T> = owner
use(v)          // last use: the loan ends here
owner.clear()
```
A borrow ends at the last use of the view, not at the end of its scope.

A view is live where some path forward reaches a use without first reassigning the binding. A view created before a loop and used inside it is live throughout the loop. A view never used is dead at once. Inside one call, a value read only to compute an argument, such as `bytes.len`, has its last use at that read. A `take` argument moves at its own position, so a view that a later argument reads is still live at the move.

### Errors
- `NX0201`.

### Example
```nex check
fn grow(edit packet: Buffer<u8>) throws(AllocError) {
    let bytes: View<u8> = packet
    packet.try_reserve(bytes.len)?
}
```

```nex fails=NX0201
fn loop_clear(edit packet: Buffer<u8>, n: usize) {
    let bytes: View<u8> = packet
    for _ in 0..n {
        print(bytes.len)
        packet.clear()
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Borrow ends at last use | `std::span` can dangle | |

## Whole-owner conflicts {status=checks group="Lifetime"}
```sig
view of owner.part    live
edit or take owner    // NX0201
```
While any view of an owner is live, an `edit` or `take` use of that owner is rejected.

The owner is the root binding, so a view of `pair.first` blocks an edit of `pair.second`. A `read` use of the owner is allowed, except that a live `ViewMut` makes it `NX0209`. An `edit` use includes passing it to an `edit` parameter, calling `clear`, `try_reserve`, `push_reserved` or `try_push`, assigning to it or an element, and forming a `ViewMut`. A `take` use includes `let b = owner`, `return owner` and calling `close`. A view of static data or of another owner blocks nothing.

Decided, not implemented (ruling 19): different named fields will not conflict.

### Errors
- `NX0201`, reported at the conflicting use, with the view's start and last use as related locations.

### Example
```nex check
fn inspect(edit packet: Buffer<u8>) -> usize {
    let bytes: View<u8> = packet
    let size = bytes.len
    packet.clear()
    return size
}
```

```nex fails=NX0201
struct Pair { first: Buffer<u8>, second: Buffer<u8> }

fn reset(edit packet: Buffer<u8>) { }

fn two_parts(edit pair: Pair) {
    let v: View<u8> = pair.first
    reset(pair.second)
    print(v.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Field-precise borrows | No rule | Nex is coarser today |

## A view must not outlive its owner {status=checks group="Lifetime"}
```sig
return local[..]     // NX0202
```
A view may be used only while its origin is alive in the current function.

A local array or `Buffer` and a `take` parameter end when the function returns, and a local also ends with its block. A `read` or `edit` parameter and static data outlive the call. The diagnostic is at the use of the dead view, which for a return is the `return` line.

### Errors
- `NX0202`.

### Example
```nex check
fn head(input: View<u8>) -> View<u8> {
    return input[..1]
}
```

```nex fails=NX0202
fn local_view() -> View<u8> {
    let local: [u8; 3] = [1, 2, 3]
    return local[..2]
}
```

```nex fails=NX0202
fn keep(take b: Buffer<u8>) -> View<u8> {
    return b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `error[E0515]`, `error[E0597]` | Dangling `std::span`, undefined behavior | |

## Temporary owners {status=checks group="Lifetime"}
```sig
make_buffer()[..1].len      // accepted
let v = make_buffer()[..1]  // NX0202
```
An owning value that no binding holds lives to the end of the statement that creates it.

The result of a call such as `pass(b)` in `pass(b)[..1]` is a temporary owner, and so is an array literal with a non-literal element. A view of it may be used within the statement but not bound, assigned or returned. Static data is not a temporary.

### Errors
- `NX0202`, once, at the `let`, assignment or `return`.

### Example
```nex check
fn pass(take b: Buffer<u8>) -> Buffer<u8> {
    return b
}

fn temp_len(take b: Buffer<u8>) -> usize {
    let n = pass(b)[..1].len
    let s: View<u8> = [1, 2]
    return n + s.len
}
```

```nex fails=NX0202
fn pass(take b: Buffer<u8>) -> Buffer<u8> {
    return b
}

fn temp_bound(take b: Buffer<u8>) -> usize {
    let v = pass(b)[..1]
    return v.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Temporaries may be extended by `let` | Temporaries end at the full expression | Nex never extends |

## Static data {status=checks group="Lifetime"}
```sig
"text"    [1, 2, 3]    []    const k: [u8; 2] = [1, 2]
```
Static data exists for the whole run, has no owner and may be returned from any function on any path.

It is a string literal, an array literal whose elements are all literals (including `[]`), or the storage of a named constant. An array literal is static data only where it becomes a `View<T>`: as an argument, in a `return`, or in a `let` or `var` typed `View<T>`. Bound to an array type it initializes a local array. `let a = k` copies a constant into a local, so a view of `a` cannot be returned. A constant is never a mutable place.

### Errors
- `NX0202`: a view of an array literal with a non-literal element is returned.
- `NX0207`: a `ViewMut` is formed from a literal or a constant.

### Example
```nex check
const header: [u8; 2] = [1, 2]

fn first_or_empty(input: View<u8>) -> View<u8> {
    if input.len == 0 {
        return []
    }
    return header[1..]
}
```

```nex fails=NX0202
fn temp(n: u8) -> View<u8> {
    return [n]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&'static [u8]` | `constexpr std::array` with static storage | Nex writes no lifetime |

## Loans through calls {status=checks group="Calls"}
```sig
let v = head(p)       // v borrows what the callee's origin argument holds
```
The result of a call holds what the argument at the callee's origin holds, and nothing from the other arguments.

Only the signature counts, so a changed body changes no diagnostic in a caller. The rules apply to functions, methods, built-ins such as `text.bytes()` and calls through a constraint. Every view rule applies to the result, including through `?`, `match`, `catch`, `Option`, `Result` and subviews. A result that no binding holds is still a loan inside its expression. A `ViewMut` result holds its owner exclusively. After `x = f(x)` with `x` a `var` of type `ViewMut<T>`, the new `x` does not hold the old `x`.

### Errors
- `NX0201`, `NX0204` and the other view codes.

### Example
```nex check
fn head(v: View<u8>) -> View<u8> {
    return v[..1]
}

fn peek(edit p: Buffer<u8>) -> usize {
    let n = head(p).len
    p.clear()
    return n
}
```

```nex fails=NX0204
fn head(v: View<u8>) -> View<u8> {
    return v[..1]
}

fn append_view(edit dst: Buffer<u8>, src: View<u8>) { }

fn twice(edit p: Buffer<u8>) {
    append_view(p, head(p))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Lifetime parameters | Nothing checked | Nex infers or names one origin |

## Calls that can store a view {status=partly group="Calls"}
```sig
put(edit_viewmut_of_views, source)
```
After a call, an `edit` argument that is a `ViewMut` of views is taken to hold what every other argument lends.

The callee body is not read, so this holds even if it stores nothing. A `usize` or static data gives nothing. A view of a local, a `take` parameter or a temporary beside such an argument is `NX0202` at the call. See the known rejections above.

### Errors
- `NX0201`, `NX0202`, `NX0209`.

### Example
```nex check
fn put(edit w: ViewMut<View<u8>>, v: View<u8>) {
    w[0] = v
}
```

```nex fails=NX0202
fn put(edit w: ViewMut<View<u8>>, v: View<u8>) {
    w[0] = v
}

fn remember_local(edit w: ViewMut<View<u8>>) {
    let local: [u8; 3] = [1, 2, 3]
    put(w, local[..])
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Explicit lifetimes say what is stored | Nothing checked | Nex assumes the worst |

## Inferred origin {status=checks group="Signatures"}
```sig
fn f(input: View<u8>) -> View<u8>      // origin: input
```
With exactly one parameter that visibly holds data, a view result takes that parameter as its origin.

A parameter visibly holds data when its type, after aliases, is a view, a fixed array, a `Buffer`, a `String`, an `Option` of one, or a `Result` with one as its success type. The receiver of a plain method or `edit fn` counts when its type contains borrowable storage. A struct parameter, or a bare `T`, is never inferred from. A `take` parameter and every scalar are not eligible. `nex check --emit=interface` prints each inferred origin.

### Errors
- `NX0205`: a `return` gives a view of something else.

### Example
```nex check
struct Packet { bytes: Buffer<u8> }

fn rest(packet: Packet, input: View<u8>) -> View<u8> {
    return input[1..]
}
```

```nex fails=NX0205
struct Packet { bytes: Buffer<u8> }

fn unnamed(packet: Packet) -> View<u8> {
    return packet.bytes[..1]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Lifetime elision | None | Nex ignores struct fields for inference |

## from clause {status=checks group="Signatures"}
```sig
fn f(a: View<u8>, edit b: Buffer<u8>) -> View<u8> from a
fn m() -> View<u8> from self
fn kind(bytes: View<u8>) -> str from static
```
`from` names the one eligible parameter, or `self`, whose storage a view result borrows.

It is needed when two or more parameters visibly hold data. It may name a struct or a type parameter. `from` cannot name a `take` parameter, a type with no borrowable storage, a name that is not a parameter, or `self` outside a method with an eligible receiver. A result with no view cannot have `from`. `from a, b` is a syntax error. A method that names its `self` through a bare field borrows the receiver.

`from static` names no parameter: every return is static data and the caller's result borrows nothing. It may be written whatever parameters the function has, but not on a `ViewMut` result.

### Errors
- `NX0206`: missing or invalid origin, at the `->` line.
- `NX0102`: two names.
- `NX0205`: a `return` of another origin.

### Example
```nex check
fn select_field(input: View<u8>, edit scratch: Buffer<u8>)
    -> View<u8> from input {
    return input[1..]
}

struct Frame {
    bytes: Buffer<u8>,

    fn body() -> View<u8> from self {
        return bytes[1..]
    }
}
```

```nex fails=NX0206
fn pick(a: View<u8>, b: View<u8>) -> View<u8> {
    return a
}
```

```nex fails=NX0205
fn pick(input: View<u8>, edit scratch: Buffer<u8>) -> View<u8> from input {
    return scratch[..1]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn f<'a>(a: &'a [u8], b: &mut Vec<u8>) -> &'a [u8]` | None | One clause instead of lifetime parameters |

## ViewMut results {status=checks group="Signatures"}
```sig
fn whole_mut(edit packet: Buffer<u8>) -> ViewMut<u8>
```
A `ViewMut` result needs an `edit` origin.

Forming one from an owner at the `return` is accepted, and so is returning a local `ViewMut` that was formed from the owner. Returning an `edit` parameter of type `ViewMut<T>` is rejected, because the caller only lent it. A reborrow of a `ViewMut` parameter cannot be returned in this version, and neither can a subview.

### Errors
- `NX0206`: the origin is `read`, or no parameter is eligible.
- `NX0211`: a lent `ViewMut` parameter is returned.

### Example
```nex check
fn leading(edit packet: Buffer<u8>) -> ViewMut<u8> {
    let w: ViewMut<u8> = packet
    return w
}
```

```nex fails=NX0206
fn whole_mut(packet: Buffer<u8>) -> ViewMut<u8> {
    return packet
}
```

```nex fails=NX0211
fn again(edit w: ViewMut<u8>) -> ViewMut<u8> {
    return w
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `fn f(v: &mut Vec<u8>) -> &mut [u8]`, reborrow allowed | `std::span<uint8_t>` | Nex refuses returned reborrows |

## Error types hold no views {status=checks group="Signatures"}
```sig
throws(E)   Result<T, E>      // E holds no view
```
The error side of a result never holds a view.

The rule applies wherever the type is written: a signature, a local annotation, a field, a payload or an element. So an `.err` arm never borrows.

### Errors
- `NX0208`.

### Example
```nex check
fn count(input: View<u8>) -> usize {
    return input.len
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
| `Result<T, &'a str>` is legal | `std::expected<T, std::string_view>` is legal | Nex forbids it |

## Return origin matching {status=checks group="Signatures"}
```sig
return view     // must be the declared or inferred origin, or static data (only that under `from static`)
```
Every `return` of a view must return the declared or inferred origin, or static data.

A view of another `read` or `edit` parameter is `NX0205`. A view of a local, a `take` parameter or a temporary is `NX0202`. A binding assigned from several origins on different paths is judged by all of them: any local gives `NX0202`, otherwise any other origin gives `NX0205`. With no eligible parameter and no `from`, a result that is not a `ViewMut` is accepted, and only static data may be returned.

### Errors
- `NX0205`, `NX0202`.

### Example
```nex check
enum DecodeError { missing_length, truncated }

fn name(e: DecodeError) -> str {
    return match e {
        .missing_length => "missing length",
        .truncated => "truncated",
    }
}
```

```nex fails=NX0202
fn pick_local(input: View<u8>, flag: bool) -> View<u8> {
    let local: [u8; 1] = [0]
    var v = input
    if flag {
        v = local[..]
    }
    return v
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Lifetime mismatch error | Nothing checked | |

## Views through results, options and match {status=checks group="Signatures"}
```sig
r?    match r { .ok(data) => ... }    x catch fallback
```
The origin passes through `Option`, `Result`, `?`, `match` and `catch`.

A raw `Result<View<u8>, E>` is live as long as anything derived from it is used. `r?` yields the view with the same origin. A `match` payload is a copy of the view with that origin, and the `.err` arm holds none. `x catch fallback` borrows from both sides.

### Errors
- `NX0201`, `NX0202`.

### Example
```nex check
enum DecodeError { short }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .short
    }
    return input[1..]
}

fn size_or_zero(edit packet: Buffer<u8>) -> usize {
    let r = payload(packet)
    let n = match r {
        .ok(data) => data.len,
        .err(_) => 0,
    }
    packet.clear()
    return n
}
```

```nex fails=NX0201
enum DecodeError { short }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}

fn size_or_zero(edit packet: Buffer<u8>) -> usize {
    let r = payload(packet)
    packet.clear()
    return match r {
        .ok(data) => data.len,
        .err(_) => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Lifetimes follow the type | Not tracked | |

## Views stored in structs {status=checks group="Storage"}
```sig
struct S { v: View<u8> }      // NX0208
```
No struct, enum payload, array element or `Buffer` element holds a view.

A field of type `View`, `ViewMut`, `str`, or an `Option`, `Result` or array of one, is rejected whether used or not. `Option<View<T>>` and `Result<View<T>, E>` stay legal as bindings and results. A view of views, such as `View<str>`, is accepted as a parameter, result or binding. Returnable view structs need their own design.

### Errors
- `NX0208` (`Box<View<u8>>` is `NX0602`).

### Example
```nex check
fn first(o: Option<View<u8>>) -> usize {
    return match o {
        .some(v) => v.len,
        .none => 0,
    }
}
```

```nex fails=NX0208
struct Parts {
    head: View<u8>,
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `struct P<'a> { head: &'a [u8] }` | `std::span` member | Nex forbids it |

## Edit parameters that hold views {status=checks group="Storage"}
```sig
fn f(edit dst: ViewMut<u8>)
```
A view parameter cannot be `edit` or `take`, except that a `ViewMut` must be `edit`.

`take` of a view and `edit` of a `View<T>` or `str` (or an `Option` or `Result` of one) are rejected, as is a `ViewMut` without `edit`. Inside, an `edit dst: ViewMut<T>` lets the callee write elements, but the parameter itself cannot be assigned. So an `Option` or `Result` of a `ViewMut` cannot be a parameter in any mode.

### Errors
- `NX0208`, at the parameter name.
- `NX0207`: assigning to the parameter.

### Example
```nex check
fn zero_first(edit dst: ViewMut<u8>) {
    dst[0] = 0
}
```

```nex fails=NX0208
fn set(edit slot: View<u8>, source: View<u8>) {
    slot = source[1..]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&mut &[u8]` is legal | `std::span<T>&` is legal | Nex forbids rebinding the caller's view |
