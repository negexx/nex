# Second adversarial review of ADRs 0043 and 0045

**Verdicts**
- **0043: needs a change.** Four problems let through a use of freed or invalidated memory, or a double release. One is accepted by the plain wording; the others rely on rules the text leaves out. The design is fine, and the wording below closes all of them.
- **0045: needs a small change, then it can be accepted.** I found no hole in its own rules. One seam with 0043 must be closed, and a few points are unstated.
- **0036, 0038 and 0042: the earlier findings are closed.** One leftover note concerns 0023.

None of this is implemented, so "accepted" means "allowed by the text". "Probe" is what today's `nex check` does with the nearest equivalent. The ten probes are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\review-second`. I edited nothing in the repository and built nothing.

## New problems, by severity

### 1. 0043: a view of an owned or edited capture can be stored *through* a capture
**Sentence:** "A view of an `edit` or `take` capture cannot be stored in a capture." The sentence before it lists "stored in a capture, stored through one or returned", so this one omits the "through" case.

```nex
fn f(edit rows: ViewMut<View<u8>>, take b: Buffer<u8>) {
    run([edit rows, take b] () => { rows[0] = b[..] })
}   // b was freed with the closure; the caller's rows[0] dangles
```

- **Second form:** with `[edit rows, edit b]` and a callee that calls twice, the second run does `b.clear()` and then reads `rows[0][0]`.
- **Third form:** the store goes through a closure parameter, as in `[take b] out => { out[0] = b[..] }`. The ADR does not mention this case.
- **Probe:** the plain-function twins are caught. The `take` form is NX0202 (`p1`) and the repeated `edit` form is NX0201 (`p3`). The straight-line body is accepted (`p2`).

**Fix:** use the replacement "Views" paragraph under problem 4.

### 2. 0043: a `take op` can be forwarded to a callee that calls it twice
**Sentence:** "Such a parameter may only be called or passed to another function-typed parameter." Nothing relates the two modes.

```nex
fn twice(edit op: fn()) {
    op()
    op()
}
fn once(take op: fn()) { twice(edit op) }

once([take b] () => consume(b))      // b is released twice
```

- **Why accepted:** the literal is checked against `take op`, where consuming is allowed. A `take` parameter is a mutable place, so it may be lent for `edit`.
- **Probe:** lending a `take` parameter twice is accepted today (`p4`).

**Fix:** "Calling `op` is a use in its mode: a read, an exclusive edit or a move. A `take op` may only be called or passed to a `take` parameter, once in total. An `edit op` may only be passed to an `edit` parameter. A read `op` may be passed to a read parameter."

### 3. 0043: a function-typed parameter used inside another closure literal
The ADR does not say whether this is a capture, or in which mode. "May only be called" seems to allow it. Three things break.

```nex
// a. re-entry
fn nest(edit op: fn(fn())) { op(() => op(() => {})) }
nest([edit b] g => {
    let v = b[..]
    g()                              // runs this body again, which clears b
    if v.len > 0 { print(v[0]) }     // stale
    b.clear()
})

// b. the thread rule again (old A7)
fn spawn(take op: fn()) { Thread.start([take op] () => op()) }
spawn(() => print(local[0]))         // the literal's only capture is `take`

// c. cannot be compiled
fn count(n: u32, op: fn()) { if n > 0 { count(n - 1, () => op()) } }
```

- **On (c):** each level creates a new closure type, and the ADR promises specialization with no indirect call. That never ends, and I found no accepted record that limits it.

**Fix:** "A function-typed parameter cannot be used inside a closure literal, by capture or by call." This closes all three. The cost is wrappers such as `each(x => op(x + 1))`, which can be added later.

### 4. 0043: view values copied between captures, and calls that never run the closure
**Sentences:** "A view of an `edit` or `take` capture cannot be stored" and "A view of any other capture that is stored in an `edit` capture is held by that captured local after the call".

```nex
var a: View<u8> = p[..]
var b: View<u8> = input
run([edit a, edit b] () => { b = a })      // is `a` itself "a view of an edit capture"?
a = input
consume(p)
print(b[0])                                // freed
```

- **If "no":** neither sentence says that `b` now holds `p`. The straight-line version is NX0201 today (`p5`).
- **If "yes":** the safe `[edit rest] n => { rest = rest[n..] }` is rejected.
- **Calls that never run it:** in `maybe(false, [edit slot] () => { slot = b[..] })`, nothing says that `slot` also keeps its old source. Consuming the old owner and then reading `slot` is a use after free. The `if` twin is NX0201 today (`p7`).

**Fix, replacing the whole "Views" paragraph:**

> **Views.** A view of storage that the closure is lent or owns cannot be stored in or through a capture, or returned (NX0202). That storage is anything reached through a closure parameter, a local of the closure, or an owner or `ViewMut` captured by `edit` or `take`. Through a closure parameter, only static data or a view reached through a `read` or `edit` closure parameter may be stored. Any other view stored in or through an `edit` capture is **added** to what that captured local holds, with every source it has. This includes a view value copied from another capture. The call removes nothing that the local held before.

Also add to "Captures are loans": "A `take` capture moves or copies the value. What its views read stays lent until the call returns, as for any argument."

### 5. 0043: the repeat rule rejects the consuming closures it allows
**Sentence:** "The body is checked as though it may run any number of times", against "`take op: fn` may consume them and calls it once".

- `once([take w] () => consume(w))` consumes `w` in a body treated as repeating, which is NX0203 (loop probe `p9`). So no literal could ever use `take op`.

**Fix:** "... any number of times, zero included. For a `take` parameter it is at most once."

### 6. 0043 with 0045: view structs stored to from closures
**Sentences:** 0045, "Through an `edit` receiver or parameter that is a view struct ...", against 0043, "is held by that captured local after the call".

```nex
fn outer(edit h: Header, v: View<u8>) {
    run([edit h] () => { h.name = v })     // 0043: h now holds v. The caller of outer is told nothing
}
fn with(edit h: Header, edit op: fn(edit Header)) { op(edit h) }
with(edit h, x => { x.name = b[..] })      // is x an "edit parameter" in 0045's sense?
```

- Read strictly, 0045 forbids both. Read on its own, 0043 accepts the first, and a dead local passed as `v` is then read through `h`.
- 0043 also never says what modes a function type's parameters may have, or that the parameter rules (such as NX0208) apply to them.

**Fix in 0045**, after the `edit` rule: "This includes a store in a closure that captures the value, and a store through a closure's own `edit` parameter."

**Fix in 0043:** "The parameters of a function type have modes and follow the rules of function parameters."

### 7. 0045: unstated points (no unsafe program found)
- **`take`:** "cannot be `take`" covers parameters only. Say that a view struct has no `take fn`, and whether `[take h]` is allowed.
- **`Copy`:** it is not said whether `@derive(Copy)` is allowed. It is safe, because every field is `Copy`.
- **ADR 0038:** the rule that a method result does not borrow the receiver contradicts 0038's "The caller's result borrows the receiver whatever its type holds". List 0038 in Consequences. Otherwise two results from `p.next()` conflict.
- **ADR 0023:** its `x = f(x)` rule says to revisit it if "structs hold views". Add: "The argument of ADR 0023 still holds, since a view struct holds no `ViewMut` and a callee cannot store another view in one."

## Earlier findings

| Finding | Status |
|---|---|
| 0045: A1 own storage, A3 `drop`, A4 stores, A8 local rules | Closed. Problem 6 is a new seam of A4 |
| 0045: B6 type arguments, B8 origins | Closed |
| 0045: B7 undecided cases | Mostly closed. `Copy` and `take fn` are still open |
| 0043: A2 lent owners, A5 view results, B1 captures as loans | Closed |
| 0043: A6 repeated calls | **Partly closed** (problems 1 and 4) |
| 0043: A7 threads | **Partly closed.** Direct forwarding is closed, a wrapping literal is not (problem 3b) |
| 0043: B2 where function types go | **Partly closed.** Fields and locals are closed, forwarding and nested literals are not (problems 2 and 3) |
| 0036: B4 signature, B5 order | Closed |
| 0038: C5, C6 | Closed in 0038. The new note in 0023 should also list its row "The caller's side (3b)" as replaced |
| 0042: B3, C1 to C4 | Closed |
| 0046: section D items | Closed |

## Attacks on 0045 that failed
- **Swaps and shifts:** exchanging or advancing fields through nested `edit` parts, and passing part of a value for `edit`.
- **Views from a `Copy` field's method:** a `Copy` type has no storage to view, so the data is static.
- **`View<View<u8>>` fields:** reading elements after the outer value is dead.
- **Stores through `ViewMut<View<u8>>`:** in both directions, with the view struct as source or target.
- **Lent payloads:** `Option` of a view struct under `match edit`.
- **Other:** `catch` with two sources, field assignment in loops, and copies that outlive the value.

This was reasoning from the text, not a proof. The thread API is only a proposal, so problem 3b rests on 0043's own thread sentence.

**Suggested order:** amend 0043 with fixes 1 to 6 first, because it is already accepted. Then add problems 6 and 7 to 0045 and accept it.
