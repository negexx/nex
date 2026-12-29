# Structs, enums and match

**Feature:** user-defined types, construction, field access and moves, enum payloads, pattern matching and exhaustiveness, methods on types.
**Date:** 29 December 2026. **Commit:** a0de373, plus the uncommitted ADRs 0035 to 0037 in the working tree.
**Method:** I read the reference, `Nex.md`, `docs/site/types.html`, ADR 0021 and 0035 to 0037, passages of the related ADRs, and the feature review. I ran about 85 probe programs through the existing `build/clang-cl-release/tools/nex/nex.exe` (built 28 December). Nothing was built and no repository test was run. That binary has no native backend, so no claim here is "Built" or "Measured". I did not read the other evaluation reports.

## 1. Verdict

**Revise:** nominal structs, payload enums and exhaustive `match` are the right core. Four things need work:

- **Build first:** ADR 0021 rulings 4, 12, 13 and 16. Without them a mistyped arm compiles silently and non-`Copy` payloads cannot be read.
- **New ruling, methods:** how a locally declared enum gets methods. Ruling 37 as written appears to remove the only way.
- **New ruling, early exit:** whether an arm that returns or throws may appear in a value `match`.
- **Diagnostic:** NX0402 should name the missing case.

## 2. Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | Pass for what is checked today | Checked: a view bound in an arm keeps its owner borrowed (NX0201). Extracting an owned payload or field is rejected (NX0210). No unsound program was found. Payload lending (ruling 12) and per-field move state (ruling 13) do not exist yet, so their safety is **unknown** |
| Cleanup | Pass | Specified: fields in reverse declaration order, payloads of the active case last to first (ADR 0026; reference, "Cleanup order"). Nothing is ever partly moved today. The repository has native tests of enums that own a `File` (`tests/native/agree_cases.hpp`); I did not run them |
| Visible cost | Pass, with a gap | Checked with `--emit=ir`: a `read` struct or enum with payload is a reference and `take` is a move. Specified: a default cannot call a function (ruling 7), but the checker still accepts one. Gap: an enum is as large as its largest case, and nothing reports it (`nex size` was cut by ruling 47) |
| No mandatory runtime | Pass | Specified: values are inline and recursion by value is rejected (NX0401, checked) |
| Frontend independence | Pass | Checked: a binary without LLVM does all of this |

## 3. Core questions

**1. Need.** Strong. The decoder needs error enums, tags and nominal IDs. The simplest alternative, integer codes plus `if`, loses exhaustiveness and payload safety. *(Judgment. The `UserId`/`OrderId` rejection is specified at reference 2296.)*

**2. Reading.** Declarations and arms read well. Two things mislead today.

*A missing dot turns a case into a catch-all.* This is accepted with exit 0, so `unavailable` returns 1. (Checked)
```nex
enum Lookup { found, missing, unavailable }

fn code(r: Lookup) -> u8 {
    return match r {
        .found => 0,
        missing => 1,
    }
}
```
The same slip is accepted inside a payload, where the second arm can never run:
```nex
enum DecodeError { short, bad_tag }
fn code2(e: Option<DecodeError>) -> u8 {
    return match e {
        .some(short) => 1,
        .some(bad_tag) => 2,
        .none => 0,
    }
}
```
Ruling 4 rejects both forms. It is accepted, not built.

*`match s` does not show whether payloads are lent, changed or moved.* Ruling 12 fixes this with `match`, `match edit` and `match take`.

**3. Writing.** The common case is light: `.case` construction, field defaults, commas or line breaks. The awkward cases are not:

| Case | Today | Accepted design |
|---|---|---|
| Read a struct payload: `.rect(q) => q.w * q.h` | NX0210 | Lent by `match` |
| Read a fixed-array payload: `.v4(b) => b[0]` | NX0210 | Lent by `match` |
| Move out of a temporary: `match make() { .some(b) => consume(b), .none => {} }` | NX0210 | Works |
| Change a payload in place | Rebuild the case: `s = .running(n + 1)`. Impossible for an owned payload | `match edit` |
| Split an owned struct: `use_both(p.head, p.tail)` | NX0210 twice | Ruling 13 |
| Take an `Option` out of a field | NX0210 | `replace` (ADR 0036) |
| Return early from a value `match` | NX0401 | **No ruling** |
| Match two values at once | No tuples; nest the matches | **No ruling** |

The early-return gap is the one most likely to be met daily. (Checked)
```nex
enum E { a(u8), b }

fn f(e: E) -> u8 {
    let n = match e {
        .a(v) => v,             // NX0401: expected `void`, found `u8`
        .b => { return 9 },
    }
    return n + 1
}
```
The workaround is `var n: u8 = 0` and assignment in each arm. A `var` needs an initializer (`var n: u8` is NX0102), so a type with no cheap dummy value, such as `File`, has no such workaround. `catch` already allows it: `File.open(path) catch { return 1 }` is accepted. But `catch` takes only a `Result`, not an `Option` or a user enum.

**4. Diagnostics.** Mixed. (Checked)

- Good: duplicate members show the first declaration, use after move shows the move, and `types.html` matched the checker where I repeated its examples.
- NX0402 never says which case is missing. For a six-case enum with two uncovered, and for `Option<Result<u8, Err>>` missing `.some(.err(.bad))`, it says only "the `match` does not cover every case of ...".
- The missing-dot typo gives a message about moves when the enum has a payload: `error[NX0211]: a borrowed value cannot be moved out of its place`, pointing at `missing`. Nothing suggests `.missing`.
- NX0407 reports one missing field at a time.

**5. Cost.**

- Layout: a tag of 1, 2 or 4 bytes, then the payload of the active case; size is that of the longest case (ADR 0028, specified). `Nex.md` line 525 warns that large payloads inflate all variants.
- The IR tests cases one after another (`case_test`), so many cases mean a chain unless LLVM turns it into a switch. **Unknown**, not measured.
- Compiler: the exhaustiveness source is 415 lines. The search is exponential in the worst case and capped at 100,000 units (NX0408). A 2,000-case match and patterns with 18 and 20 payload positions were accepted at once; I did not trigger the cap.

**6. Interaction.**

- *Views.* A user enum or struct cannot hold a view (NX0208), but built-in `Option` and `Result` can. A zero-copy decoder therefore cannot return `enum Token { word(View<u8>), end }`. The accepted shape is a payload-free tag plus a separate function returning the view, which separates the tag from its data. This is deliberate (ruling 32, ADR 0022).
- *Copy.* A payload-free enum is `Copy` implicitly; a struct will need `@derive(Copy)`. See question 7.
- *Errors.* `from` cases (ADR 0035) fit enums well and need no new matching rule.
- *C.* `@repr(C)` on an enum with a payload, and on a struct holding a `Buffer`, passes `nex check`. No rule for the C layout of a payload enum exists yet.

**7. Change.**

- Adding a case breaks every match without `_`. That is the intended benefit, but a library has no way to say more cases may come.
- Adding a payload to one case silently removes `Copy`. With `enum Mode { read_only, append }`, passing `m` twice to a `take` parameter is accepted. After `append(u8)` the second pass is NX0203, in the caller's file.
- Adding a private field without a default breaks outside struct literals (NX0407), yet `--emit=interface` prints the same text before and after:
```text
module conf
  pub struct Config
    pub port: u16
```
That output is documented as unstable, but anything built on it would miss this change.

**8. Rejected programs.** Correct programs refused today include those in question 3, `==` on a payload-free enum (NX0404), `match` on an integer or `bool`, reuse of a small struct after `let q = p` (NX0203), and `self = ...` in a method. Rulings 12, 13, 16 and 35 cover several. Enum equality is only a P2 proposal.

**9. Rejection test.** See section 7.

## 4. Feature-specific questions

**A. Can an enum have behaviour?** Barely today, and perhaps not at all later.

- The body takes no methods (NX0102) and `impl E { }` is a syntax error. The only route is an interface plus `impl I for E`, even for a private helper. (Checked)
- A generic enum has no route. `enum Pick<T>: Sized { none, one(T) }` parses but is NX0603, because there is nowhere to write `size`, and an `impl` target with type arguments is NX0606. (Checked, specified)
- `enum Pick: Sized { ... }` followed by `impl Sized for Pick { ... }` is NX0303, so the `: Interface` clause on an enum is close to useless.
- Ruling 37 limits `impl I for S` to types declared elsewhere. Read literally, a local enum then has no place for any method. It would also block the written `compare` of ruling 15 for enums. ADR 0037 lists "how local enums conform after ruling 37" as undecided. (Specified; the conclusion is judgment)

**B. Can a method replace the whole value?** Not directly, and the documents disagree. Reference line 868 lists `self` in an `edit fn` as a mutable place, usable on the left of an assignment. The parser rejects it:
```nex
struct C {
    n: u32,
    edit fn reset() { self = C { n: 0 } }   // NX0102: the left side of `=` is not a place
}
```
Rule 7 at line 3885 agrees with the parser, while ADR 0017 clarification 4 expects NX0207 for `self = other` on a `ViewMut`. The ban does not prevent anything: `fn set(edit l: L, take v: L) { l = v }` called as `set(self, .g)` is accepted. For an enum state machine, whole-value assignment is the main operation.

**C. Is exhaustiveness trustworthy?** The algorithm, yes: nested generic payloads are checked correctly. The guarantee, not yet, because of the bare-name catch-all. After ruling 4 the only opt-out is a written `_`. Open: how literal patterns count (ruling 35 leaves it open).

**D. Can an owned state machine be written with an enum?** Not today. `.live(session) => { session.buf.try_push(b)? }` gives NX0210 and NX0207. The accepted workaround is a payload-free `phase` field beside the data, which gives up the main benefit of payload enums. With `match edit`, `match take` and `replace` it becomes expressible. (Checked today; judgment for the design)

## 5. Scores

"Accepted design" assumes ADR 0021 and 0035 to 0037 are built as written.

| Criterion | Weight | Accepted design | Today | Reason |
|---|---|---|---|---|
| Need | 3 | 5 | 5 | Central to the first use case |
| Clarity for the reader | 3 | 4 | 2 | Silent catch-all today; explicit match modes later |
| Cost | 2 | 3 | 3 | Layout is specified and simple; runtime not measured; no size report |
| Interaction with the language | 2 | 3 | 2 | Enum methods, implicit `Copy`, no views in payloads |
| Ease of use and diagnostics | 2 | 3 | 2 | No early exit from a value match; NX0402 names no case |
| Expressiveness | 1 | 3 | 2 | No views in enums, tuples or guards |
| **Total** | 13 | **3.7** | **2.8** | 48/13 and 37/13 |

No criterion was left unscored. Runtime cost inside "Cost" is unknown, so that 3 rests on the specified layout only.

## 6. Alternatives compared

No claim about another language below was checked against its documentation.

| Alternative | Better | Worse |
|---|---|---|
| Do without: integer tags and `if` | No compiler work | No exhaustiveness; payload and tag can disagree |
| Library tagged union (C++ `std::variant`, `std::visit`) | No language feature | Heavy syntax; poor errors |
| Rust enums and `match` | Methods on enums, borrowed payloads, diverging arms, or-patterns, guards, names the missing case | Binding modes are partly implicit; a bare-name arm also catches everything, with a warning. Nex's explicit `match edit` and `match take`, and ruling 4, are clearer |
| Swift enums and `switch` | Methods and mutating `self = ...` on enums | Different ownership defaults |
| Zig tagged unions and `switch` | Methods in the body; diverging prongs | No ownership checking of payloads |

The Nex design is competitive once built. Its real deficits against these are enum methods, diverging arms and diagnostics.

## 7. Top risks and the rejection test

1. **Ruling 37 lands before enum methods are settled**, leaving local enums with no methods.
2. **Ruling 12 is harder than it looks.** Nested patterns under `match take`, payloads ignored by `_`, and editing the scrutinee while a payload is lent have no written rules.
3. **Users flatten enums into struct plus tag** because views and early exits do not fit, losing the safety the feature exists for.
4. **Silent `Copy` loss** when a payload is added to a public enum.

**What would change the verdict**

- *To Keep:* rulings 4, 12 and 13 built with corpus cases, the two new rulings made, and a decoder plus an owned state machine written without a parallel tag field.
- *To redesign:* in a real decoder of several modules, more than about a quarter of value matches need the `var` workaround or a parallel tag, or payload lending cannot be checked without rejecting common programs. The threshold is my judgment.

## 8. Open questions for the owner

1. Where do methods of a local enum go? I recommend allowing them in the enum body, as for structs. That also makes `enum E: I` meaningful and covers generic enums.
2. May an arm that always returns or throws appear in a value `match`? I recommend yes, with the rule `catch` blocks already use.
3. Is `self = value` allowed in an `edit fn`? Reference lines 868 and 3885 need to agree either way. ADR 0036 also leaves `self` as a place for `replace` undecided.
4. Should `Copy` be explicit for payload-free enums too, as ruling 16 makes it for structs?
5. Should NX0402 list the missing patterns, and should an unknown bare name that matches a case suggest the dot?
6. Under `match take`, what happens to payloads matched by `_`, and may the scrutinee be reassigned inside the arm?
7. Should the interface output record that a public struct has private fields without defaults?
8. Can a library mark an enum as open to new cases, or is every added case a breaking change by design?
9. Should plain enum equality move up from P2? `match m { .append => true, _ => false }` is the only test today.
