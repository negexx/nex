# Access modes: Nex, Rust, C++, Swift, Hylo, Mojo
Date 2026-12-29, Nex commit a0de373. The repository was not edited and no compiler was built. I did not read docs/reviews/.

## Ranking and verdict

**Rust has the best design for Nex's goals and for general systems programming.** It leads on total, and its lead is the only robust result. Hylo, Nex as designed and Mojo are close enough that their order is noise.

| Rank | Nex's goals (rubric weights) | General systems programming (my weights: need 3, clarity 2, cost 3, interaction 3, ease 2, expressiveness 3) |
|---|---|---|
| 1 | Rust 4.08 | Rust 4.06 |
| 2 | Hylo 3.62 | Mojo 3.56 |
| 3 | Nex as designed 3.58 | Hylo 3.50 |
| 4 | Mojo 3.46 | Nex as designed 3.38 |
| 5 | Swift 3.08 | Swift 3.00 |
| 6 | C++ 2.54 (fails gates) | C++ 2.94 (fails gates) |
| 7 | Nex as implemented 2.36 (cost unknown) | Nex as implemented 2.15 (cost unknown) |

- **Where the accepted Nex design beats Rust:** only in signature wording and ease of writing. If clarity and ease are all you weigh, it edges ahead (3.70 to 3.60).
- **Verdict for Nex: Revise.** Keep the three modes. Fix two holes: taking a value out of a borrowed place, and calls that hide ownership transfer.
- **It depends on:** an existing C++ codebase, where C++ conventions win on integration, not on design. Hylo's own site says it is not ready to be used, so its rank is for the design only.

## Gates
P = pass, F = fail, U = unknown.

| Gate | Nex | Rust | C++ | Swift | Hylo | Mojo |
|---|---|---|---|---|---|---|
| 1 Safety | U: unsafe probes rejected, but no proof and no running Buffer programs | P: documented, probed | **F** | U, documented only | U, documented only | U, documented only |
| 2 Cleanup, shown by running | **U** | P on 10 paths | **F** as a guarantee | U | U | U |
| 3 Visible cost | P at check level: no implicit deep copy | P | Weak P: by-value copies show only in types | **F** for ordinary copyable types; P for `~Copyable` | P, documented | P with a caveat: `ImplicitlyCopyable` types copy when `^` is omitted |
| 4 No mandatory runtime | P by design | P | P | U: class and global exclusivity checks run at run time | U | U |
| 5 Frontend independence | P | P | P, vacuous | U | U | U |

**How I handled Nex-specific gates**
- Gate 5 became "can the rules be checked without generating code". It disqualified nobody.
- Gate 4 was applied to the access modes, not the whole language. Swift's reference counting did not count against it there; it counted under cost.
- "Implicit transfer" and `throws` were not required of the others.

**Cleanup evidence**
- **Rust:** ran normal exit, conditional move, early error, partial move, half-built array, loop, Option take and assignment. All released exactly once.
- **C++:** the same style of test (no half-built array) passed with `unique_ptr`. A hand-written type with a destructor and the default copy released twice, and `-Wall -Wextra` gave no warning.
- **Nex:** `nex check` runs nothing and the native backend has no Buffer. The prebuilt `lower_cleanup_test` passes 37 of 37, but in a test interpreter with fake resources. That is encouraging, not a pass.

## Scores
Costs are judged from documented mechanisms; nothing was measured.

| Criterion (weight) | Rust | Hylo | Nex designed | Mojo | Swift | C++ | Nex today |
|---|---|---|---|---|---|---|---|
| Need (3) | 5 | 4 | 4 | 4 | 4 | 2 | 3 |
| Clarity (3) | 4 | 4 | 3.5 | 3 | 3 | 2 | 2 |
| Cost (2) | 4 | 4 | 4 | 4 | 2 | 4 | U |
| Interaction, change (2) | 4 | 3 | 3 | 3 | 3 | 2 | 2 |
| Ease, diagnostics (2) | 3 | 3 | 4 | 3 | 3 | 2 | 3 |
| Expressiveness (1) | 4 | 3 | 2 | 4 | 3 | 5 | 1 |

I used one half point because the Nex design sits between Swift (same call marks, but implicit copies) and Hylo (which also marks receivers).

**Sensitivity**
- Rust stayed first in all 100,000 random weightings (each weight 1 to 3), and when any one criterion was doubled or cost was dropped.
- No single criterion moves another design past Rust, even raising the rival by 1 and lowering Rust by 1 on it.
- With every score moving by -1, 0 or +1 at random, Rust is first 66% of the time, Hylo 15%, Nex as designed 13%, Mojo 6%.
- Hylo beats Nex as designed in only 53% of those runs.

## Feature-specific answers

| Question | Nex today | Nex designed | Rust | C++ | Swift | Hylo | Mojo |
|---|---|---|---|---|---|---|---|
| Argument mutation marked at the call | No | `edit x` | `&mut x`, except when passing on a `&mut` | No | `&x` | `&x` | No |
| Receiver mutation marked | No | No | No | No | No | **Yes**, `&x.m()` | No |
| Transfer looks different from a read | No | **No** | Yes: `x` against `&x` | Partly, `std::move` | No (`consume` optional) | No | **Yes**, `x^` |
| Use after move rejected | Yes | Yes | Yes | **No** | `~Copyable` only; others copy | Yes | Yes |
| Move a field out of an owned struct | No | Yes | Yes, unless it has `Drop` | Leaves a husk | Same module or `@frozen`, no deinit, no refill | Not found | Must refill, except in the deinitializer |
| Take from a borrowed place | **No** | **No accepted way** | `mem::replace`, `Option::take` | `std::exchange` | `Optional.take()`, or consume and refill | Documented for `inout` | `Optional.take()` |
| Patterns: borrow, edit, take | Only `Copy` payloads bind | All three | All three | By hand | Borrow and take; no mutating form found | Not documented | Not found |
| Different fields in one call | Rejected | Accepted | Accepted | Unchecked | Accepted for local stored properties | Unverified | Unverified |

## Best and worst of each
- **Rust.** Best: read, edit and transfer look different for ordinary arguments, and all three pattern modes work. Worst: receivers and passed-on `&mut` values show nothing, and binding modes change implicitly in patterns. `sz(&mut v, v.len())` is rejected (E0502).
- **C++.** Best: expressiveness and direct C access. Worst: nothing is enforced. Passing `v` as both `T&` and `const T&`, then using it after `std::move`, compiled silently in g++ 15 and clang 21.
- **Swift.** Best: `&` at calls, and `Optional.take()`. Worst: implicit copies when a consumed copyable value is used again. Defaults also differ: initializers and setters consume, other functions borrow.
- **Hylo.** Best: `&` on all mutation, including receivers, and four clean modes with no reference types. Worst: transfer is unmarked, method bundles choose the variant from context, and the compiler is being rewritten.
- **Mojo.** Best: `^` makes transfer visible. Worst: `mut` arguments are silent at the call.
- **Nex.** Best: the same plain words in signatures for parameters and receivers, a uniform read default, no implicit deep copies, and good move diagnostics. It accepts `resize(b, b.len)`, which Rust rejects in the equivalent free-function form. Worst: `inspect(packet)` and `consume(packet)` look identical, against its own first question, "who owns the data?".

## Nex: designed against implemented
- **Works in `nex check`:** the three modes, receivers, use after move across branches and loops, whole-owner exclusivity, and views through calls and Options. None of my unsafe probes was accepted.
- **Accepted in ADR 0021, not implemented:** call-site `edit` (ruling 1), `match edit` and `match take` (12), single-field moves (13), different-field access (19), element borrows (21).
- **Practical effect today:** a non-`Copy` payload in an `Option` cannot be taken or even borrowed. `match slot { .some(b) => peek(b) }` is NX0210, and the message suggests no fix. `Result` works through `?`.
- **Gap that remains after ADR 0021:** through an `edit` parameter there is no accepted way to take a field or Option value and leave another. Field moves need an owned struct, ruling 31 cut `option.take()`, and `replace(edit place, value)` exists only in unaccepted proposals.
- ADRs 0020, 0022 and 0023 (loan checking, view cuts, call loans) are still proposed.

## The same program
Rust and C++ equivalents were compiled and run. Swift, Hylo and Mojo are unrun sketches.

**Nex designed** (not accepted today)
```
fn append(edit log: Log) throws(AllocError) { log.data.try_push(1)? }
fn archive(take log: Log) -> usize { return log.data.len }
fn run(take input: Log) -> usize throws(AllocError) {
    var log = input
    append(edit log)?
    let spare = log.spare          // ruling 13
    match take spare { .some(b) => keep(b), .none => {}, }
    log.spare = .none
    return archive(log)            // transfer, unmarked
}
```
**Nex today:** mutation and transfer pass `nex check` as `append(mine)?` and `archive(mine)`. The Option step is impossible.

**Rust**
```
append(&mut log);
if let Some(b) = log.spare.take() { keep(b) }
archive(log)
```
**C++**
```
append(log);
if (auto b = std::exchange(log.spare, std::nullopt)) keep(std::move(*b));
archive(std::move(log));
```
**Swift** (`Log` and its parts `~Copyable`)
```
append(&log)
if let b = log.spare.take() { keep(b) }
archive(log)                       // or archive(consume log)
```
**Hylo**
```
fun append(_ l: inout Log) { &l.data.append(1) }
fun archive(_ l: sink Log) -> Int { l.data.count() }
append(&log)
archive(log)                       // no documented Option extraction found
```
**Mojo**
```
append(log)                        # mut, unmarked
var b = log.spare.take()           # aborts if empty
archive(log^)
```

## What Nex should do
**Copy**
1. A way to take from a borrowed place. Either accept `replace(edit place, value)` and restore `option.take()`, or allow move-then-refill on `edit` places as Swift and Hylo document. This is the most important change.
2. Rust's and Mojo's visible transfer. Trial `consume(take x)` on the corpus. ADR 0003 dropped move markers as duplication, so this reopens an accepted decision.
3. Hylo's receiver marking as a question. At minimum, document that `x.clear()` is not marked, so call-site `edit` does not show all mutation.
4. Implement rulings 12 and 13 early, and make NX0210 suggest a fix.

**Avoid:** Swift's copy-if-used-later and context-dependent defaults, C++'s usable moved-from objects, Mojo's silent `mut`, Hylo's context-selected variants, Rust's implicit pattern modes, and run-time exclusivity checks.

**Keep:** the words, the read default, no implicit deep copy, consumption on failure, and `f(x, x.len)`.

**What would change this verdict**
- Nex as designed could reach first if the borrowed-take gap closes, transfer is visible, and real Buffer programs run with exactly-once cleanup.
- Redesign the modes if ordinary programs keep needing workarounds once rulings 12, 13 and 19 are built.

## Evidence limits
- **Compiled or run:** Nex (29 probes, check only), Rust 1.97.1, g++ 15.2, clang 21.1. No Swift, Hylo or Mojo compiler is installed, so everything about those three comes from documentation.
- **Documentation was read through a fetch tool that summarizes pages,** not word for word. Mojo's field-move rule came from a search summary of its manual.
- **Unverified:** Mojo and Hylo different-field calls, Mojo pattern matching, Hylo Option extraction, and whether Swift 6.4 added a mutating `switch`.
- **Scores are one evaluator's judgment.** There are no performance or compile-time measurements for any language, and no user study behind "ease".

Main sources: Swift SE-0176, 0377, 0390, 0429, 0432, 0437, 0519 and the Swift book; mojolang.org manual (1.3.0); docs.hylo-lang.org and the Hylo specification; the Rust Reference and Nomicon; cppreference. Nex: docs/reference.md 814-1427 and 2483-2499, docs/site/src/access-modes.md, ADRs 0003 and 0021.
Probes and the sensitivity script (`sens.py`): C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\cmp-access
