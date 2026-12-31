# Evaluation: closures

Covers capture, capture modes, escaping, storage and allocation, iterator pipelines and function values.

## 1. Feature, date, commit

- **Date:** 29 December 2026. **Commit:** `a0de373`, plus the uncommitted ADRs 0035 to 0039 in the working tree.
- **Design evaluated:** `docs/proposals/language/closures.md` (status proposed). No accepted ADR defines closures. ADR 0021 ruling 38 only says they are the first delayed feature to design once borrowing works.
- **Checker used:** `build/clang-cl-release/tools/nex/nex.exe`, dated 28 December 2026 22:54, about five minutes before the evaluated commit. It has `check` only. It rejects all closure syntax and also call-site `edit` (NX0102).
- **Consequence:** nothing about closures themselves can be Checked, Built or Measured. "Checked" below means today's rules on the hand-written equivalent, or the rejection itself.
- Nothing was built and the repository was not edited. Probes are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\closures`.

## 2. Verdict

**Revise:** the idea holds (three existing words, no allocation, no new trait), but the proposal has a use-after-free hole as written, contradicts accepted rules on parameter modes, and should start with closures written directly as call arguments. No implementation is needed for the decoder goal.

## 3. Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | **Unknown**, with one concrete hole | The proposal says "the existing loan rules apply" (closures.md:94). They do not cover a closure that stores its view parameter in a captured local (finding A) |
| Cleanup | **Unknown** | Specified: `take` captures drop with the closure, or when a `take fn` call returns (closures.md:99). Not specified: order among captures, and a captured `Result` |
| Visible cost | **Unknown** | Specified: no heap and no indirect call (closures.md:90). But open question 1 (closures.md:152) still asks whether to call through a pointer. It passes if the answer is "specialize" |
| No mandatory runtime | **Pass**, as specified | Captures live in the closure value. Returned closures and `dyn fn` are left out |
| Frontend independence | **Pass**, Judgment | Needs parsing, types, loans and instance listing. The LLVM-free checker already lists generic instances (probe e05, Checked) |

Unknown gates rule out Keep.

## 4. Findings

### A. A closure can hide where a view is stored (safety)

This follows the proposal and should be rejected, but no rule says so:

```text
fn with_temp(op: edit fn(View<u8>)) {
    let local: [u8; 3] = [1, 2, 3]
    op(local[..])
}
var slot: View<u8> = []
with_temp([edit slot] v => { slot = v })
print(slot[0])                        // reads a dead local
```

Today the store must be visible in the signature, and it is caught. Checked, NX0202 at the call:

```nex
interface Store { fn put(edit w: ViewMut<View<u8>>, v: View<u8>) }
fn with_temp<S: Store>(s: S, edit w: ViewMut<View<u8>>) {
    let local: [u8; 3] = [1, 2, 3]
    s.put(w, local[..])
}
```

With no visible target, the same call is accepted (Checked, exit 0):

```nex
interface Sink { fn put(v: View<u8>) }
fn with_temp<S: Sink>(s: S) {
    let local: [u8; 3] = [1, 2, 3]
    s.put(local[..])
}
```

That is sound today because no struct can hold a view, so `S` has nowhere to keep it. `struct Slot { w: ViewMut<View<u8>> }` is NX0208 (Checked). A closure with an `edit` capture removes that protection. An `edit` parameter of view type is already rejected (`fn set(edit slot: View<u8>, ...)`, NX0208, Checked); captures need a matching rule.

**Fix:** a view received as a closure parameter may not be stored in a capture (NX0202).

### B. Function types ignore parameter modes

`with_lock<R>(body: edit fn(edit T) -> R)` (closures.md:87) calls an `edit fn` through a `read` parameter. The equivalents are rejected today (Checked):

```nex
interface Visit { edit fn visit(x: u64) }
fn each<V: Visit>(v: V) { v.visit(1) }          // NX0207: v is a read parameter

interface Run { take fn run() -> u64 }
fn once<R: Run>(r: R) -> u64 { return r.run() } // NX0211: r is lent
```

- ADR 0021 ruling 36 already rejects a `ViewMut` parameter without `edit` for the same reason.
- If a closure is bound first, `run(add)` changes `total` with no mark at the call, which goes against ruling 1.
- Two `take`s sit side by side with different meanings: `take work:` and `take fn()`.

### C. The thread example does not fit its own types

- `Thread.start` takes `F: Send + fn() -> T` (threads.md:92). Its main example runs `serve(jobs)` on a captured `jobs`, and `serve` is declared `take jobs` (site/src/thread.md:480). That body consumes a capture, so by closures.md:79-81 it is a `take fn`, not a `fn`.
- "Must take everything it uses" (closures.md:97) is not enough. `[take v]` of a `View` copies the view, which still borrows. The rule should be "holds no loan".

### D. "Except through a generic type parameter" is unsafe or nearly empty

closures.md:98 allows storing or returning a closure through a type parameter.

- `pub fn hold<T>(take x: T) -> T` has no origin in `--emit=interface` (Checked). A borrowing closure passed through it would lose its loan.
- The safe reading treats a borrowing closure like a view, which a type parameter refuses today (NX0602, Checked with `hold(v)`). The exception then covers only closures that own everything.

### E. `return` means two things after `=>`

- `x => { return 9 }` leaves the closure (closures.md:63).
- `.b => { return 9 }` leaves the function (ADR 0039, accepted).

The same text differs only by what is left of the arrow.

### F. Documentation errors

- site/src/thread.md:346 writes `(edit value) => value += 1`. Assignment is a statement, so this needs braces. The analogous match arm `.some(v) => total += v` is NX0102 (Checked).
- site/src/closures.md:65 binds `[edit total] x => ...` with `let` and no parameter type, against its own rule at line 27.
- closures.md:83 cites ruling 45. ADR 0021 has no row 45. It exists only in the old audit: "`fn(..)` stays free for Nex function values".

## 5. Core questions

1. **Need.**
   - `with_lock`, `Thread.start`, scoped threads, `retain` and `sort_by` want closures (Specified). Nex.md puts concurrency under Later, and roadmap.md:82 puts closures at slice 16 or beyond.
   - The first use case, a decoder callable from C, needs none. Closures cannot cross to C (ruling 43).
   - The one sample program, Motorwatch (173 lines, at commit `765a180`), has one higher-order call, `scan(packet, report)`. It uses an interface, and its `Report` struct also carries `display` and tests, so a closure would not clearly improve it (Judgment).
2. **Reading.** Changed and consumed captures are listed, which is better than full inference (Judgment). Read captures are unmarked but still block later changes to that local, so a conflict can point at a name the reader did not see being borrowed.
3. **Writing.** Very short in the common case: `x => x > limit`, against 10 lines of interface and struct (d01). Inside a method it is unspecified how to list a bare field: `[edit count]`, `[edit self.count]` or `[edit self]`.
4. **Diagnostics.** None exist. Today's messages do not mention closures: "expected `,` or `)`, found `=>`" (Checked). New messages must name the capture that holds a loan.
5. **Cost.** Unknown for Nex.
   - Each closure passed makes one copy of the callee, as with two predicate structs today (e05 lists two `count_if` instances, Checked).
   - One related measurement, of C++ stand-ins and not Nex (allocator.md:101): reserved writes with the loop bound read through a closure took 0.060 ns per push with the provider in the type and 0.569 ns with a stored handle. The cause given is the opaque provider call, not the closure. It shows that captured loop bounds need care in lowering.
6. **Interaction.**
   - Ownership and borrowing: findings A to D.
   - Local closures that hold borrows bring back values like the view-holding local structs that ruling 32 cut.
   - Origins: `fn(T) -> U` names no parameter, so `from` cannot be written. A key function such as `o => o.name` has no way to state its borrow.
   - C: cleanly separated by `CFn`.
7. **Change.** Adding a function-typed parameter turns a function into a generic one, so editing its body regenerates its callers' instances (Specified, Nex.md "Incremental builds").
8. **Rejected programs.** Returning closures, struct fields and recursion are left out by design. Also likely rejected: a recursive function that wraps its own closure at each level. The generic equivalent hits the instance limit (NX0605, Checked):

```nex
struct Wrap<T> { inner: T }
fn walk<T>(n: u32, take op: T) {
    if n == 0 {
        _ = op
        return
    }
    walk(n - 1, Wrap { inner: op })
}
fn demo() {
    let one: u8 = 1
    walk(3, one)
}
```

9. **Rejection test.** See section 9.

### Feature-specific questions

- **Can a closure escape with a borrow?** By intent no; as specified, yes in A and possibly in D.
- **Do iterator pipelines work?** Not with this design.
  - A lazy `filter` must store its source view, and struct fields cannot hold views (NX0208, Checked).
  - A borrowing closure could not be its type argument under the safe reading of D.
  - The adapter's type could not be written in a return type.
  - `for x in items` (decided, not built) covers the need. Pipelines should stay Later.
- **Can a named function be used as a value?** closures.md does not say. Today `let f = double` and `apply(double)` are NX0401, "`double` is a function, which can only be called" (Checked). Passing top-level functions to `fn(..)` parameters should be part of the first version.
- **How do errors cross a closure?** Only partly specified.
  - `fn(T) -> U throws(E)` exists, but nothing says whether an infallible closure fits it. For interface methods it does not (NX0603, Checked).
  - Without an answer, `retain`, `sort_by` and similar need a second fallible version.
  - A `?` inside a `retain` predicate cannot leave the outer function. A loop can do that.

## 6. Scores

| Criterion | Weight | Score | Reason |
|---|---|---|---|
| Need | 3 | 3 | Real for locks and threads, absent from the first goal |
| Clarity for the reader | 3 | 4 | Changes and moves are listed; findings B and E count against it |
| Cost | 2 | unknown | No measurement |
| Interaction with the language | 2 | 2 | Findings A to D |
| Ease of use and diagnostics | 2 | 3 | Very short to write; diagnostics unwritten |
| Expressiveness | 1 | 3 | Adds borrowed context, which no alternative offers; no storing or returning |

**Total: 3.1 of 5** over 11 of 13 weight points (34 / 11). Unknown: Cost (2 points). The scores are Judgment.

## 7. Alternatives compared

| Alternative | Works today | Weakness |
|---|---|---|
| Plain loop | Yes (d06, Checked) | Repeats the algorithm. Best for `count_if` and folds; does not help locks or threads |
| Interface plus struct | Yes, for reading, changing and consuming owned state (d01, d02, d04, e07, Checked) | About 10 lines per predicate. The struct cannot borrow a view (NX0208). Interfaces cannot be generic, so one is needed per signature |
| Interface with context passed as a parameter | Yes, including borrowed input and errors (g04, Checked) | The library must fix the context type in advance |
| Top-level functions as values only | No (NX0401) | Small to add and has no lifetime questions. Covers `sort_by`, not `with_lock` with outside data |
| Lock guard with a `drop` block | No | A guard would hold a borrow in a struct, which is cut. The threads proposal also rules guards out |

**Doing without** is workable for the current goal. This lock-style call borrows its input with no closure (Checked, exit 0):

```nex
interface Body { static fn run(edit value: Buffer<u8>, input: View<u8>) throws(AllocError) }
struct Append { }
impl Body for Append {
    static fn run(edit value: Buffer<u8>, input: View<u8>) throws(AllocError) {
        for i in 0..input.len { value.try_push(input[i])? }
    }
}
struct Queue {
    bytes: Buffer<u8>,
    edit fn with<B: Body>(body: B, input: View<u8>) throws(AllocError) { B.run(bytes, input)? }
}
fn demo(edit q: Queue, packet: View<u8>) throws(AllocError) { q.with(Append { }, packet)? }
```

It stops scaling once each caller needs different context. That is the real case for closures.

**Other languages (from memory, not checked against their documentation):**
- Rust infers captures or moves all of them, and its type system rejects finding A.
- C++ requires a capture list and does not check lifetimes.
- Swift marks escaping closures and may allocate.
- Zig has no closures.

## 8. Recommended revision

1. In the first version, allow a closure only as a call argument for a function-typed parameter. No `let` binding, storing or returning. Allow named top-level functions in the same place.
2. Forbid storing a closure's view parameter in a capture.
3. Settle modes once: either the parameter's own mode decides (`op: fn`, `edit op: fn`, `take op: fn`), or `edit fn` and `take fn` require the matching mode.
4. Treat a closure that holds any loan as view-bearing, so NX0602 applies. `Thread.start` then needs "holds no loan" and a `take fn` type.
5. Decide that `fn(..)` always specializes, and keep `dyn fn` for later.
6. Specify capture cleanup order, fields in methods, captured `Result`s and infallible-for-fallible.

Build it after call-site `edit`, field-precise loans and specialization (slice 13), which it depends on.

## 9. Top risks and the rejection test

**Risks:** the hole in A shipping unnoticed; closures bringing back view-holding values and the checker code that ADR 0022 removed; doubled APIs for fallible closures; code growth per closure.

**What would change the verdict, stated before any test:**
- **To Keep:** all five gates pass; the corpus rejects A and D; a specialized call is within 5% of the hand-written loop (Nex.md's investigation threshold); code size and build time are reported against a shared indirect call.
- **To Defer:** no accepted design that needs closures (locks, threads, `sort_by`) is scheduled.
- **To Reject:** in real programs using locks, sorting and filtering, most uses are as clear with a loop, a named function or an interface; or A cannot be prevented without lifetime syntax.

## 10. Open questions for the owner

1. Is a first version limited to closures written in the call acceptable, giving up `let add = ...`?
2. Should the parameter's mode replace `edit fn` and `take fn`?
3. Must a closure literal be marked `edit` at the call when it changes captures, or does its capture list count as the mark?
4. Does `return` leaving the closure stay, given ADR 0039's arms use the same braces to leave the function?
5. May an infallible closure be passed where `throws(E)` is expected?
6. Should ruling 45 be added to ADR 0021, since closures.md relies on it?
7. Ruling 38 says "design first" and the roadmap says slice 16 or beyond. Is the intent to design now and build later?

## Files

- `C:\Users\dagda\Downloads\Nex\nex\docs\proposals\language\closures.md`
- `C:\Users\dagda\Downloads\Nex\nex\docs\proposals\api\system\threads.md`
- `C:\Users\dagda\Downloads\Nex\nex\docs\site\src\closures.md`
- `C:\Users\dagda\Downloads\Nex\nex\docs\site\src\thread.md`
- `C:\Users\dagda\Downloads\Nex\nex\docs\decisions\0021-feature-audit-rulings.md`
- `C:\Users\dagda\Downloads\Nex\nex\docs\decisions\0022-view-cuts.md` (its own status line says Proposed, though its cuts are implemented)
- `C:\Users\dagda\Downloads\Nex\nex\docs\reference.md` (read in the sections on ownership, views, generics, grammar and results, not in full)
