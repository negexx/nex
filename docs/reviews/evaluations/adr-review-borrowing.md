# Borrow review of ADRs 0036, 0038, 0042, 0043, 0045 and 0046

**Main result**
- **0045 should not be accepted as written.** Its text admits several use-after-free programs. The direction is fine, and replacement wording is below.
- **0043 is already accepted and has the same class of hole.** It needs an amendment before anyone builds it.
- **0046 held up** against everything I tried.
- **0036, 0038 and 0042** need smaller changes.

**Method**
- I read the six ADRs, 0006, 0009, 0017, 0019-0023, and the ownership and view parts of `reference.md`.
- I ran 36 small probes with today's `nex check`. They are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\review-borrow`.
- None of the six is implemented, so "accepted" below means "allowed by the text". It was not observed in a checker. "Probe" marks what today's checker does with an equivalent.
- I edited nothing in the repository and built nothing.

Snippets use `split` from ADR 0045 and `fn consume(take b: Buffer<u8>) { }`.

## A. Real holes (freed or invalidated memory), by severity

### A1. 0045: a view struct may also hold its own storage
**Sentences:** "may hold `View<T>`, `str` and other view structs" (nothing excludes other fields), and "A view read from a view struct borrows what the value borrows, so it may outlive the variable it was read from."

```nex
view struct Msg {
    raw: View<u8>,
    buf: [u8; 4],
    fn scratch() -> View<u8> { return buf[..] }
}
fn f(input: View<u8>) -> View<u8> {
    let m = Msg { raw: input, buf: [1, 2, 3, 4] }
    return m.scratch()        // a view of the dead local m
}
```

- **Why accepted:** `scratch` has origin `self`. By the second sentence its result borrows what `m` borrows, which is `input`.
- **Probe:** the ordinary-struct twin is NX0202 today (`a06`).
- **Consequence:** a dangling stack view. With a `Buffer` field it is freed heap.
- **Fix:** "Every field is a `View<T>`, a `str`, a view struct, or a `Copy` type that holds no view. Arrays and owners are not allowed." Arrays are not `Copy`, so this closes it.

### A2. 0043: the store rule misses owners lent to the closure
**Sentence:** "A view received as a closure parameter cannot be stored in a capture (NX0202)."

```nex
fn with_temp(edit op: fn(Buffer<u8>), take local: Buffer<u8>) { op(local) }

var slot: View<u8> = []
with_temp([edit slot] b => { slot = b[..] }, packet)
print(slot[0])                // local was freed inside with_temp
```

- **Why accepted:** `b` is not a view. It is a lent owner, and the view is formed inside the closure.
- **Same gap elsewhere:**
  - The lock case, `[edit slot] (edit n) => { slot = n[..] }`, reads after unlock.
  - Values derived from a received view: `v[1..]`, `.some(v)`, `f(v)`.
  - A received view struct (0045).
  - A store through a capture, as in `w[0] = v`.
- **Fix:** "A view that may read anything reached through a closure parameter, a lent owner included, cannot be stored in a capture, stored through one, or returned (NX0202)."

### A3. 0045 with 0042: a `drop` block on a view struct reads after the borrow has ended

```nex
view struct Trace {
    data: View<u8>,
    drop { print(data[0]) }
}
fn f(take b: Buffer<u8>) {
    let t = Trace { data: b[..] }
    consume(b)                // t is never used again, so its borrow is dead
}                             // t's drop reads freed memory
```

- **Why accepted:** a borrow ends at its last use, and the reference says the end of a scope is not a use. Neither ADR forbids the combination.
- **Probe:** the plain-view version is accepted today, and is sound there (`a08`).
- **Fix in 0045:** "A view struct has no `drop` block and cannot be `@must_finish`." The alternative, counting `drop` as a use at scope end, costs more.

### A4. 0045: the assignment rule covers only one kind of store
**Sentence:** "An `edit` method may assign a view field only a part of that same field, or static data."

```nex
view struct Outer {
    head: Header,
    edit fn set(h: Header) { head = h }          // head is a view struct, not a "view field"
}
fn set(edit h: Header, v: View<u8>) {            // not a method, and not a field
    h = Header { name: v, value: v }
}
fn f(input: View<u8>) -> u8 {
    var h = split(input, 0)
    {
        let local: [u8; 2] = [1, 2]
        set(edit h, local[..])
    }
    return h.name[0]                             // local is dead
}
```

- **Why accepted:** neither store is an `edit` method assigning a view field. The caller is not warned either: under 0023, only an `edit` argument that is a `ViewMut` of views can receive a stored view.
- **Condition:** the free function needs `edit` parameters of view struct type. 0045 does not say if they exist. ADR 0009 row 2 forbids them, but the same rule family (0022) also forbids the `edit` receivers that 0045 relies on.
- **Other routes not covered:** `head.name = v`, and names bound by `match edit` or `let edit`.
- **Probe:** whole assignment through an `edit` struct parameter is accepted today for ordinary structs (`a02`). `self = ...` is a syntax error (`a03`, `a04`).
- **Fix:** "Through an `edit` receiver or parameter that is a view struct, or an `Option` or `Result` of one, every store into the value or any part of it, the whole value included, may store only views whose sole origin is that same value, or static data."
- **Bonus:** this is the existing return-origin check with the origin set to that value. It also allows safe code the current text rejects, such as restoring a saved position or `name = value[..1]`.

### A5. 0043: function types that return a view have no origin
**Sentence:** "Not decided here: ... `fn` types with `from`." The type itself is not forbidden meanwhile.

```nex
fn call(op: fn() -> View<u8>) -> View<u8> { return op() }

fn f(take b: Buffer<u8>) -> usize {
    let v = call(() => b[..])
    consume(b)                // v holds nothing, so this is accepted
    return usize(v[0])
}
```

- **Why accepted:** under 0023, a call result with no origin counts as static data.
- **Probe:** the interface twin is accepted today (`b02`, `i03`). It is sound there only because no implementing type can hold a view. Closures remove that protection.
- **Fix:** "Until `from` in function types is designed, the result of a function type contains no view (NX0208)."

### A6. 0043: views stored from one capture into another, and repeated calls

```nex
fn twice(edit op: fn()) {
    op()
    op()
}
var slot: View<u8> = []
twice([edit slot, edit b] () => {
    b.clear()
    if slot.len > 0 { print(slot[0]) }           // second call: slot views cleared storage
    slot = b[..]
})
```

- **Why accepted:** `slot = b[..]` stores a capture's view, not a parameter's. Read once from top to bottom, the body has no conflict.
- **Probe:** the straight-line body is accepted (`b04`). The same body in a loop is NX0201 (`b03`).
- **Second form:** `run([edit slot] () => { slot = b[..] })`, then `consume(b)`, then a read of `slot`. Nothing says that `slot` holds `b` after the call.
- **Fix:** "A view of an `edit` or `take` capture cannot be stored in a capture. A view of any other capture that is stored in an `edit` capture is held by that captured local after the call."

### A7. 0043: a wrapper hides a borrowing closure from the thread rule
**Sentence:** "A closure given to another thread holds no loan and is a `take` parameter."

```nex
fn spawn(take op: fn()) { ... Thread.start(op) ... }
fn f(b: Buffer<u8>) { spawn(() => print(b[0])) }
```

- **Why accepted:** inside `spawn`, nothing shows whether `op` holds a loan. The caller sees an ordinary `take op: fn()`.
- **Condition:** it needs a function-typed parameter to be forwardable. The ADR does not say.
- **Fix:** "A thread start accepts only a closure literal or a named function, never a function-typed parameter or a closure that captures one", or put "holds no loan" in the function type.

### A8. 0045: the loan rules for local view structs no longer exist
0022 superseded them, and 0045 only says the checks "have to be written again".

```nex
var h = split(a[..], 3)
h.name = b[..]                // if this replaces h's loans, a is free again
consume(a)
print(h.value[0])             // reads freed a
```

- **Rules to restate in 0045:**
  - Assigning a field adds origins and removes none (0017). Only whole assignment replaces them.
  - A literal such as `Header { name: b[..], value: shrink(edit b) }` follows the codes of a call (0019).
  - A view of a temporary in a field literal is NX0202 when the value is bound.
  - A store through a `match edit` or `let edit` name adds to the root.
- "One origin" also needs correcting. A local literal can view two owners, and then the value holds both.

## B. Gaps: unsafe or broken only under one reading

| # | ADR | Problem | Fix |
|---|---|---|---|
| B1 | 0043 | It never says that captures are loans during the call. The proposal that says so is "not accepted". So `xs.each([edit xs] x => { xs.clear() })` has no stated conflict | "Each capture is a read or edit loan of the captured local or field, from where the closure is written until the call returns, and counts as an argument of that call (NX0204, NX0201)" |
| B2 | 0043 | Fields, `Option<fn()>`, locals and results of function type are not excluded, nor is assigning or `replace`-ing an `edit op` | "A function type may be written only as a parameter's type. Such a parameter may only be called or passed to another function-typed parameter" |
| B3 | 0042 | The access of `self` in `drop` is not stated. `drop { _ = self.close() }` would re-enter `drop` or release twice | "`self` has `edit` access in the block: it cannot be moved, assigned as a whole or replaced" |
| B4 | 0036 | No signature is given, so it is unclear that views are excluded. `replace(edit name, v)` in an `edit` method would bypass 0045's rule, and `replace(edit w[0], v)` would bypass the stored-view rule | Give it as `fn replace<T>(edit place: T, take fresh: T) -> T` and add "`T` holds no view (NX0602)". A hand-written equivalent is NX0602 today (`d02`) |
| B5 | 0036 | "It is evaluated first" contradicts left-to-right order (0009). With `replace(edit items[0], make(edit items))`, computing the place before `make` runs leaves a stale element address | Delete "It is evaluated first". Say "Arguments are evaluated left to right, and the place is lent while the second is evaluated". That gives NX0204, as today (`d03`) |
| B6 | 0045 | "It cannot be a type argument" does not mention `Option<Header>`. `hold(x)` with `fn hold<T>(take x: T) -> T` would lose the loan | "Neither it nor a type containing it ...". NX0602 today for a wrapped view (`a07`) |
| B7 | 0045 | Not stated: `take` parameters and `take fn`, `@derive(Copy)`, `Option<View<u8>>` fields, field defaults, constants, use as an interface implementer | Decide each. Suggested: no `take`, `Copy` allowed, `Option` of a view allowed under the A4 rule |
| B8 | 0045 / 0046 | 0045 says "comes from that origin" (one). 0046 allows several | "Comes from one of the function's origins or is static. The value holds all of them" |

## C. Broken guarantees, not memory safety

**C1. 0042, overwriting.** Assignment is neither a listed discharge nor clearly a "path that leaves normally". `fn reset(edit w: BufWriter, take n: BufWriter) { w = n }` silently drops the caller's unfinished writer.
- **Probe:** `Result` has this gap today. Overwriting a local is NX0501 (`c01`), but overwriting through an `edit` parameter (`c02`) or a generic `edit slot: T` (`c03`) is accepted.
- **Fix:** "Overwriting a place that may hold such a value is an automatic release and is rejected. Use `replace`. A generic that overwrites a `T` needs `T: Discard`."

**C2. 0042 with 0043, captures.** In `maybe(false, [take w] () => { _ = w.finish() })`, if the callee never calls `op`, `w` is released unfinished with no report.
- **Fix:** "A `@must_finish` value or a `Result` cannot be a `take` capture."

**C3. 0042, `Copy`.** Payload-free enums are implicitly `Copy`, so moving one discharges only a copy.
- **Fix:** "A `@must_finish` type is never `Copy`."

**C4. 0042, `Option`.** "A value that contains such a value has the same duty" leaves `Option<BufWriter>` unclear when it is `.none`. The ADR's own `Option` plus `replace` pattern depends on the answer.

**C5. 0038 does not reach its stated goal.** 0023 has a row, "The caller's side", under which a result holds nothing when the receiver's type has no storage. 0038 does not amend it.
- With that row in place, adding a private array field still breaks callers. Today `e01` (no array) is accepted and `e02` (array added) is NX0201.
- **Fix:** "For a receiver, this replaces 0023's row 'The caller's side (3b)': the result borrows the receiver whatever its type holds."

**C6. 0038, explicit `from self`.** On a type without storage it is NX0206 today (`e03`). 0038 only covers the case "with no `from` clause", yet it makes some of those methods need `from`.
- **Fix:** "and may be named by `from self`."

## D. Consistency and taste
- **0038:** "Anything else is NX0202" differs from 0009 and 0046, where returning another parameter's view is NX0205.
- **0046:** it should name what it amends: 0006 ("exactly one parameter", "syntax error") and the NX0205 wording in 0009.
- **0046:** add "For a `ViewMut` result every named origin is `edit`". I found no hole without it, because returning a `read` parameter as a `ViewMut` is NX0207 (`g02_viewmut_read_return`).
- **0046:** requiring an implementation to name the same set rejects a safe subset. Relaxing it later breaks nothing.
- **0045:** its Consequences should also list 0009 rows 1, 2 and 25 with its amendment, 0006, and 0022's "Wrapped views and receivers".

## E. Attacks that failed
- **0046:** aliased arguments, `x = pick(x, y)` with two `ViewMut` variables (the 0023 exception still holds the reborrow of `y`), loops, stores before the return, `catch` and wrapping.
- **0045:** moving or clearing the owner under a live value, copying a view out and then clearing the owner, `Option`, `Result` and `match` on shared payloads, `catch` with two sources, and repeated `next()` calls. These hold once A1, A4 and A8 are fixed.
- **0036:** replacing under a live view, moving the place into its own replacement, elements, types with `drop`, and a failing second argument.
- **0038:** `from static` results and conformance.

## Could not check
- Any of the six in a real checker, or anything at run time.
- The deleted view-holder code in git history.
- Whether the interface-body comma rule in 0046 is unambiguous for every method form.
- Checker cost.
- The thread API, which is only a proposal. This is a review, not a proof.

## Verdicts

| ADR | Verdict |
|---|---|
| 0036 | **Needs a change**: B4, B5. Small |
| 0038 | **Needs a change**: C5, C6. I found no soundness hole |
| 0042 | **Needs a change**: B3, C1 to C4 |
| 0043 | **Needs a change** before any implementation: A2, A5, A6, A7, B1, B2 |
| 0045 | **Should not be accepted** as written. Acceptable after A1, A3, A4, A8 and B6 to B8, then a second review |
| 0046 | **Sound as written.** The D items are optional clarifications |

**Suggested order:** amend 0043 first because it is already accepted, then accept 0046, then rewrite 0045.
