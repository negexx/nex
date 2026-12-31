# Feature evaluation: views and origins

**Date:** 29 December 2026 · **Commit:** a0de373. The working tree also held uncommitted docs, including ADRs 0035 to 0037.
**Scope:** `View<T>`, `ViewMut<T>`, `str`, origin inference, `from`, loans through calls, and what invalidates a view.
**Tool:** the existing `build/clang-cl-release/tools/nex/nex.exe` (28 December, 22:54). It has `check` but no `build`, so nothing here is at level Built or Measured for generated code. I ran 105 single-file probes and 2 small packages, plus all 39 `nex check` and `fails=` examples in `docs/site/src/views-and-origins.md`. Every one of the 39 gave the documented result.

**What would change the verdict, stated before probing**
- An unsound program that is accepted means Reject or Revise on safety.
- The first use case (the decoder) needing workarounds means Reject.
- Ordinary helper functions having no good workaround means Revise.

## 2. Verdict

**Revise.** The core holds: the first use case reads well and I found no unsound program accepted. But the signature language is one step too small (no static origin, no "either of these"), a method's inferred origin can change when a private field is added, and the rule for calls that store views serves a type that no Nex program can currently create.

## 3. Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | **Pass**, for the implemented checker | Checked. Attacks rejected: owner or whole-struct reassignment, loop-carried views, a view of one element with an edit of another, views stored through a callee, a method or an interface, nested edits inside an index or argument, double `ViewMut`, and escape through `x = f(x)`. This is testing, not proof. ADR 0023 calls its own `x = f(x)` reasoning "an argument over the checker's rules, not a machine proof". Checks on views built from C input are still undesigned (Nex.md, "C interoperability") |
| Cleanup | **Pass** | Specified and Checked. A view owns nothing, and moving or ending an owner under a live view is rejected |
| Visible cost | **Pass** | Specified. Forming a view is O(1), with no copy and no allocation. Checked: the IR of the start of my record decoder shows only `copy` of the descriptor, `len` and bounds checks |
| No mandatory runtime | **Pass** | Specified. Pointer and length only |
| Frontend independence | **Pass** | Checked. Every result came from a `nex` without the native backend |

## 4. Answers

### Core questions

**1. Need.** Strong. The first use case is a zero-copy decoder over a caller's bytes. The simplest alternatives are returning ranges or copying. A `rec(input) -> View<u8> throws(E)` with a loop that advances `rest` is accepted with no annotation (Checked).

**2. Reading.** Good.
- `from input` answers "whose memory is this?" in one word, and unannotated signatures have one candidate (Specified, `reference.md` 1766 to 1776).
- An inferred origin is not visible in the source. `--emit=interface` prints it for `pub` functions.
- A result that is always static text still reads, and is checked, as borrowed from its argument. See F1.

**3. Writing.** No ceremony in the common case. It gets awkward for a result with two views, a choice between inputs, and fields of one struct. See the table under question 8.

**4. Diagnostics.** NX0201 is very good: it names the owner and the view, and shows the conflict, where the view starts and its last use. Weak spots (Checked):
- No fix is suggested in the outputs I read. The JSON I inspected has `"help": null`, while Nex.md shows a `help` line for this error.
- `ViewMut` passed as `View` says only ``expected `View<u8>`, found `ViewMut<u8>` ``, with no workaround.
- NX0205 for an unnamed struct parameter says "the signature gives it no origin" but does not say "add `from doc`".
- A view of an owned enum payload gives a misleading NX0202 (F5).

**5. Cost.**
- *Value size:* 16 bytes for a view (Specified, ADR 0028, still proposed).
- *Runtime:* unknown for generated Nex. The timings in the views proposal are C++ stand-ins.
- *Compiler complexity:* `compiler/analysis/ownership` is 7,178 lines, moves and cleanup included. `holders`, `loans` and `roots` are about 4,275 of them.
- *Check time:* informal wall time including process start, 3 runs each, on a machine that was not isolated. It is only good for spotting blow-ups.

| Generated shape | n = 1,000 | n = 8,000 |
|---|---:|---:|
| n `var` views given to each other in a loop | 96 to 107 ms | 164 to 174 ms |
| n conditional stores into a `ViewMut` of views | 94 to 105 ms | 271 to 284 ms |
| n pairs of small functions with a call loan | 158 to 169 ms | 771 to 1,000 ms |

The 23 December performance note reports 5.36 s for a loop of 8,000 views. My version of that shape did not reproduce it, so the note may be out of date.

**6. Interaction.**
- *Errors, `Option`, `match`, `catch`:* work well for shared views. Origins survive all of them (Checked).
- *Generics:* `tail<T>(v: View<T>)` works. A view as a type argument is NX0602, so `first(parts)` with `parts: View<str>` is rejected.
- *Modules:* origins cross modules through the signature (Checked).
- *Structs and collections:* no view may be stored (`reference.md` 2033 to 2035).
- *`Option<ViewMut<T>>`:* can be returned but not used. Binding its payload is NX0210 (F5). `throws` with `?` works.
- *C:* design open. `@export(C)` with `edit out: ViewMut<View<u8>>` is accepted by `check` today, though ruling 18 says types C cannot express are rejected.

**7. Change.** Body edits never affect callers. Signature edits do, as intended. The exception is F2. Adding a second view parameter to an unannotated function breaks its own declaration (NX0206), which is loud and easy to fix.

**8. Rejected programs.**

| Correct program | Code | Workaround | Planned? |
|---|---|---|---|
| Struct holding two views (`Header { name, value }`) | NX0208 | Return ranges, which loses the tie to the source (F4) | Needs a design (ruling 32) |
| `longest(a, b)`, or a lookup with a fallback view | NX0206, NX0205 | Return `Option` or a `bool` and choose in the caller. Accepted | "Likely first extension" (ADR 0006) |
| Read `p.src` while appending to `p.out` | NX0201, NX0204 | Split the struct into parameters | Ruling 19, not built |
| Pass a `ViewMut` to a reader | NX0401 | Take the owner instead, or write a second function | Ruling 20, not built |
| Name or return part of a `ViewMut` | NX0207 | Pass the part directly to a call | Proposed only |
| Two element buffers of one array, `step(p[0], p[1])` | NX0204 | Two separate bindings | No (elements still conflict) |
| Error carrying the offending text | NX0208 | Carry an offset | No |
| Table of structs with `str` fields | NX0208 | Parallel `View<str>` literals or a `match` | No |
| Match on a borrowed `Option<Buffer<u8>>` | NX0210 | None found | Ruling 12, not built |

Two results go the other way:
- `get(edit b)` that returns early with a view from `find(b)`, and otherwise clears `b` and returns it, is accepted.
- After `let a = lx.next()`, where `next` is an `edit fn` returning a `View`, reading `lx.pos` while `a` is live is accepted. The Rustonomicon documents that Rust rejects the equivalent program.

**9. Rejection test.** See section 7.

### Feature-specific questions

**A. Can a signature state every origin a body can have?** No. Three cases are missing: always static, one of several, and a different origin for each part of a result. The first has no spelling at all once a parameter visibly holds data (F1).

**B. Does the meaning of a signature depend on something the reader cannot see?** Yes, for receivers (F2).

**C. Is every rule reachable from a real program?** No (F3).

**D. Do the workarounds keep the safety the feature provides?** Not ranges (F4). Moving the choice into the caller does.

### Findings, with probe sources

**F1. A function returning only static text borrows from its argument (Checked).** `kind` can only return a literal, yet the caller gets NX0201. With `take b` and `return kind(b)` it is NX0202.
```nex
fn kind(bytes: View<u8>) -> str { return "binary" }
fn f(edit b: Buffer<u8>) -> usize {
    let m = kind(b)
    b.clear()          // NX0201: `b` is edited while `m` holds a view of it
    return m.len
}
```
There is no `from static`; ADR 0006 considered it only for functions with no eligible parameter. Workaround, accepted: return an enum, then map the enum to text in a second function.

**F2. Adding a private field changes what a method lends, and breaks callers in another module (Checked).** ADR 0023 line 62 says "A private field no longer changes what a signature means". That holds for struct parameters, not for receivers.
```nex
// kinds.nex
pub struct Kind {
    code: u8,
    // cache: [u8; 4],      <- adding this private field breaks main.nex
    pub fn name() -> str { return "kind" }
}
pub fn reset(edit k: Kind) { k.code = 0 }

// main.nex
import kinds.{Kind, reset}
fn f(edit k: Kind) -> usize {
    let n = k.name()
    reset(k)                // accepted before; NX0201 after
    return n.len
}
```
The interface output changes from `pub fn name() -> str` to `pub fn name() -> str from self`. It is safe, but it is a silent API change. In the same way, a `Buffer` field makes `fn label(s: str) -> str` need `from` (NX0206).

**F3. I found no way for a Nex program to create a `ViewMut` of views (Checked for the routes tried).** The rule on calls that can store a view, its exit-use rule and three of its four documented false rejections exist for `ViewMut<View<T>>` parameters. Every route to such storage is closed:
```nex
fn lines(edit out: ViewMut<str>) { }
fn a() { var names: View<str> = ["a", "b"]
    lines(names) }                     // NX0207: a View is shared
fn b() { lines(["a", "b"]) }           // NX0208
fn c() { var names = ["a", "b"]
    lines(names) }                     // NX0208
```
`Buffer<View<u8>>` and `Slots<View<u8>>` are rejected too (NX0208, NX0602), and so is a single `var one = input` passed as the `ViewMut` (NX0401). ADR 0019 says the storage "is the caller's", but no Nex caller can own it. Related: `join([a, b, "x"])` with `a` and `b` parameters is NX0208, so `View<str>` can only come from literals.

**F4. The range workaround drops the protection (Checked: accepted).**
```nex
struct Span { start: usize, end: usize }
struct Header { name: Span, value: Span }
fn split(line: View<u8>, at: usize) -> Header {
    return Header { name: Span { start: 0, end: at }, value: Span { start: at, end: line.len } }
}
fn use_it(line: View<u8>, other: View<u8>) -> usize {
    let h = split(line, 1)
    return other[h.name.start..h.name.end].len   // wrong buffer, no diagnostic
}
```
It stays memory safe through bounds checks, but it reads the wrong bytes or traps. This is the shape the first use case reaches as soon as a record has two fields.

**F5. A view cannot be taken from an owned payload, and the message can mislead (Checked).**
```nex
fn head(o: Option<Buffer<u8>>) -> View<u8> {
    return match o {
        .some(b) => b[..],     // first error: NX0202, "a view of `b` outlives the function"
        .none => [],
    }
}
```
The cause is NX0210 (payloads are not lent yet, ruling 12). In the variant with a user enum, NX0202 is printed first and NX0210 second. The same limit makes `Option<ViewMut<u8>>` a result that callers cannot open:
```nex
match chunk(p) { .some(w) => { w[0] = 1 } .none => { } }   // NX0210
```

## 5. Scores

| Criterion | Weight | Score | Reason |
|---|---:|---:|---|
| Need | 3 | 5 | It is the first use case, and the alternatives copy or lose safety |
| Clarity for the reader | 3 | 4 | One-word origins and no lifetime names. Inferred origins and F1 cost a point |
| Cost | 2 | 4 | Two words and no runtime. The checker is large, and generated code is unmeasured |
| Interaction with the language | 2 | 3 | Good with errors and modules, poor with structs, generics and owned payloads |
| Ease of use and diagnostics | 2 | 3 | Clear explanations, no suggested fixes, several everyday shapes refused |
| Expressiveness | 1 | 2 | One origin per result, one view per result, whole-owner conflicts |

**Total: 3.8 of 5** (49 / 13). No criterion is left unknown. Runtime cost inside "Cost" is unknown. The scores judge what is checked today; building rulings 12, 19 and 20 would raise the last three rows (Judgment).

## 6. Alternatives compared

| Alternative | Better than Nex | Worse than Nex | Checked? |
|---|---|---|---|
| Ranges or copies, no view type | No borrow rules | F4, or an allocation | Range case checked in Nex |
| Passing the view to a consumer function | No returned borrow at all | Turns control flow inside out; Nex has no closures yet | Judgment |
| **Rust** lifetimes | Structs hold borrows, results can choose between inputs, static results have a type | Lifetime names. The `&mut self` returning `&Self` case is rejected | Elision and that rejection checked in the Rust Reference and Rustonomicon. The rest **not checked** |
| **Mojo** origins | `ref[a, b]` unions, a static origin, structs with origin parameters | More to write: a `ref` result must have an origin specifier | Checked in the Mojo manual |
| **C#** `ref struct` | A stack-only struct may hold several spans | Restrictions on arrays, boxing, capture and async | Checked on Microsoft Learn. Comparison with Nex invalidation rules **not checked** |
| **Swift** `~Escapable` | A nonescapable struct may hold nonescapable values | SE-0446 alone cannot return them; that is left to a later proposal | Checked in SE-0446 only. Later proposals **not checked** |
| **C++** `std::span` | No restrictions | Nothing ties a span to its owner | **Not checked** here |

Mojo is the closest comparison: named origins like Nex, with exactly the two extensions Nex lacks.

## 7. Recommended changes, risks and rejection test

**Changes, in order (Judgment)**
1. **Allow a declared static result**, such as `-> str from static`. It is additive, and fixes F1 and gives F2 an opt-out.
2. **Fix F2 or correct ADR 0023.** Either infer a receiver's origin whether or not it has storage, or require `from self` on `pub` methods. The first restricts callers of static-text methods unless they write `from static`.
3. **Allow `from a, b`.** Inside a function the checker already tracks a view with several owners (`if q { v = c[..] }` and `x catch fallback` both do). The remaining work is in signatures, interfaces and conformance; I did not estimate it.
4. **Freeze the `ViewMut`-of-views rules.** Reject the type in signatures until something can own such storage, or state which caller is meant.
5. **Build rulings 12, 19 and 20 before any new view design.** They remove most of the common rejections found here.
6. **Add help text** for NX0201, NX0205 and NX0401.

**Top risks**
1. Real decoders return several fields. With no view structs, authors fall back to ranges and lose the main benefit.
2. Whole-owner conflicts push users to split structs in ways the later field rule makes unnecessary.
3. Soundness rests on tests and informal arguments. Endless loops (`for { }`) break the assumption that every function has an exit, as ADR 0023 itself notes.

**Rejection test.** Port three real parsers, for example a multi-field record decoder, a tokenizer and an HTTP header parser. Redesign the feature if any of these holds:
- More than a quarter of the functions that would return borrowed data return ranges, indexes or copies instead.
- More than a tenth of view-returning signatures need two origins or a static one.
- Any accepted safe program reads freed or invalidated memory. That fails the gate at once.

The thresholds are my proposal. The checker already has a conservative-rejection counter (`count_rejections`), but only tests use it, and I found no published count.

## 8. Open questions for the owner

1. Should a signature be able to say "static", and should that be required when a parameter could be inferred instead?
2. Is F2 acceptable for receivers, or should `pub` methods always state their origin?
3. Who is meant to own the storage behind a `ViewMut<View<T>>`? If nobody soon, can the rule and its false rejections wait?
4. Is a record with two borrowed fields the "second real workload" that reopens view structs (ruling 32), given that it appears in ordinary decoders?
5. Should `from a, b` come before or after view structs? A struct with one shared origin may cover more cases.
6. Should `Option<ViewMut<T>>` be refused as a result until ruling 12 lets callers open it?
