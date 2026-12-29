# Access modes: evaluation (28 December 2026, commit a0de373 plus the uncommitted rubric)

**Verdict: Revise.** The three modes and the move checking hold up. Today's version hides mutation at the call site, and it traps owned values inside `Option`, enum payloads and struct fields. ADR 0021 already decides most of the fixes, but the roadmap assigns them to no slice (`docs/roadmap.md:13`).

**Score:** 3.0 of 5, with Cost (2 of 13 points) unscored.

**Changes to make, in order**
1. Build call-site `edit` (ruling 1), `match edit` / `match take` (ruling 12) and owned field moves (ruling 13), and give them a slice.
2. Decide how to take a value out of an `edit` place. No ruling covers it.
3. Fix the doc errors listed under "Disagreements".

**Evidence base**
- **Binary:** `build/clang-cl-release/tools/nex/nex.exe`, built 22:54, five minutes before HEAD. It knows the `build` command, so it includes slice 10. `compiler/analysis` is identical between the slice 10 parent and HEAD, so I expect it to match the source, but I did not rebuild to confirm.
- **Not Built:** the native backend is off in this binary, so nothing below reaches the Built level.
- **Runs:** all 32 examples on the page behaved as tagged. I also ran 100 probes, in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad` (folders `probes`, `p2`, `p3`).

## Main findings

**1. Changing a parameter from `read` to `edit` can silently change callers (Checked).** This caller compiled before and after `scan` gained `edit`, and its result changes:
```
fn scan(edit packet: Buffer<u8>) -> usize { let n = packet.len
    packet.clear()
    return n }
fn caller(take input: Buffer<u8>) -> usize {
    let n = scan(input)
    return n + input.len      // was 2*len, now len
}
```
- If `input` is a `let`, the change is caught (NX0207). Changing to `take` is caught when the value is used later (NX0203).
- Ruling 1 fixes this for arguments only. Method receivers stay unmarked by decision, so `c.peek() + c.peek()` with `edit fn peek` is accepted and will still look like two reads.

**2. An owner put into an `Option` cannot be taken out, or even read (Checked).**
- `match o { .some(b) => ... }` is NX0210, including for a temporary scrutinee and for only reading `b.len`.
- `o catch d` is NX0401 and `o?` is NX0502.
- User enums have the same problem. A state machine arm `.open(b) => .open(b)` is NX0210, and so is `.found(id)` where `id` is `struct UserId { value: u64 }`.
- Ruling 12 fixes this.

**3. A struct that owns a `File` cannot close it explicitly (Checked).** `take fn close() throws(IoError) { file.close()? }` is NX0210, so the wrapper can only use silent cleanup.
- Ruling 13 fixes plain structs.
- Rulings 13 and 17 still forbid field moves for a type with `drop`, so that kind of wrapper can never forward `close`.

**4. Replace and swap cannot be written (Checked).** All of these are rejected:

| Code | Result |
|---|---|
| `let old = slot; slot = fresh; return old` on an `edit` parameter | NX0211 |
| `b = pass(b)` with `edit b` | NX0211 |
| `h.b = pass(h.b)` with `edit h` | NX0210 |

Ruling 13 excludes borrowed structs, so this remains after every accepted ruling. `replace` appears only in proposals (for example `docs/proposals/api/collections/vec.md:189`).

## Disagreements between page, reference, ADRs and compiler

| Where | Problem |
|---|---|
| `access-modes.md:227-232`, `reference.md:868` | Both list `self` in an `edit fn` as a mutable place that can be assigned. `self = o` is a syntax error (NX0102, `parser_statements.hpp:440`). ADR 0017 clarification 4 expects NX0207 for the `ViewMut` case. The same assignment to an `edit s: S` parameter is accepted. |
| `access-modes.md:534`, `reference.md:1218` | "A call that only reads the root conflicts with nothing" is false when that call returns a view. `app(p, head(p))` is NX0204, as `reference.md:1699` says, so the reference contradicts itself. |
| `access-modes.md:527` | "`take`, then any mention" is NX0203 omits "non-`Copy`". `pair(n, n)` is accepted; `reference.md:1208` is correct. |
| `access-modes.md:36` | The precedence list omits NX0205, which ADR 0023 (proposed) places after NX0202. |
| `access-modes.md:677` | "Decided" covers only call-site `edit`. Rulings 12 (match modes) and 21 (`let edit`) are missing; `option.md:79` mentions the match forms. |
| `reference.md:816` | Says no compiler has checked any example, then says `nex check` enforces the rules. Line 1432 says "Checked". |
| `proposals/language/ownership.md:21` | The example uses `process(source, edit destination)`, which today is NX0102, with no note beside it. |
| `Nex.md:193` | Describes call-site `edit` in the present tense, with no "not implemented" note. |
| ADR 0022 and 0023 | Still "Proposed", although the compiler enforces them. |

## Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | Pass (Checked, not a proof) | No probe that should fail was accepted. Tried: aliasing, nested edits, a view across a move, branches, loops, failing calls |
| Cleanup | **Unknown** | The IR for one conditional move guards the drop with a flag. I ran no program and no test suite |
| Visible cost | Pass, with a caveat | Costs follow from the signature and the type. A 64 KiB struct moves with no marker or diagnostic, although `Nex.md:195` says the compiler should report expensive moves it can identify |
| No mandatory runtime | Pass (Specified) | `Nex.md:310`; the modes are static |
| Frontend independence | Pass (Checked) | This binary has LLVM off and does all the checks |

## Core questions

1. **Need:** aliasing and ownership without a GC or lifetime syntax, for the zero-copy decoder. The simplest alternative is `read` and `take` only, returning changed values, which is clumsy for buffers. (Judgment)
2. **Reading:** the signature is clear. The call site shows neither mutation nor moves. `bump(n)` changes a caller's integer with no sign of it. (Checked)
3. **Writing:** the common case needs almost no ceremony. The awkward cases are findings 2 to 4. A one-field struct also moves on use, because `@derive(Copy)` is unknown today (NX0301). (Checked)
4. **Diagnostics:** NX0201, NX0203 and NX0204 are good and point to the other location. NX0210 and NX0211 give no fix, NX0207 on a `let` does not suggest `var`, and `reset(edit p)` gives only a generic syntax error. (Checked)
5. **Cost:** unknown; there is no measurement. Unoptimised IR shows three moves for `let c = b; return eat(c)`, and a `read` one-word struct is passed by reference. Neither is a performance result.
6. **Interaction:** interfaces compare modes (NX0603), and generics require `take` or `Copy` to return a `T`. Matching, wrappers and cleanup hooks fit poorly. (Checked)
7. **Change:** see finding 1. `Nex.md:193` calls a mode change an API change, but the compiler does not always surface it.
8. **Rejected programs:** findings 2 to 4, plus:
   - two fields of one struct (`ex(p.first, p.second)`, or `copy(out, scratch)` in a method). Ruling 19 allows different named fields within a function.
   - two elements of one buffer. Rulings keep this rejected; `swap` and `split_at_mut` are only proposed.
   - `ViewMut` passed as `View`. Ruling 20 allows it.
9. **Rejection test:** see "Risks and rejection test".

**Feature-specific questions**
- **Can a caller spot a mutation or move without opening the signature?** No today. After ruling 1, only for `edit` arguments. The backlog plans a reader test for this (`docs/backlog.md:91`).
- **Can every owned value be taken out of where it was put?** No (findings 2 to 4).
- **Is a `Copy` argument safe beside an `edit` of the same variable?** Yes at IR level for scalars: `add(n, n)` copies `b` first. The generic version passes the check but is not lowered yet, so it is unknown there.

## Scores

| Criterion | Weight | Score | Reason |
|---|---|---|---|
| Need | 3 | 4 | Central to the language's goal |
| Clarity | 3 | 3 | Clear signatures, silent calls |
| Cost | 2 | unknown | Nothing measured |
| Interaction | 2 | 2 | Findings 1 to 3 |
| Ease and diagnostics | 2 | 3 | Good move errors, weak extraction errors |
| Expressiveness | 1 | 2 | Ordinary owner patterns are rejected |

**Total:** 33 / 11 = **3.0**.

## Alternatives (all unchecked against their documentation)

- **Rust:** marks `&mut` at the call, tracks field moves, and has `mem::replace` and `Option::take`. More ceremony, far fewer dead ends.
- **C++:** references are unmarked and exclusivity is not checked; moves are explicit.
- **Swift:** `inout` is marked with `&`, with `borrowing` and `consuming` parameters.
- **Hylo:** the closest design (`let`, `inout`, `sink`), and it marks mutation at the call.
- **Mojo:** similar modes, with an explicit transfer marker `^`.
- **Do without `edit`:** simpler, but every change becomes a move out and back.

## Risks and rejection test

- **Risks:** the corpus and docs keep growing in the unmarked form, which raises the cost of ruling 1. Users may avoid `Option` for owners. Per-field tracking has an unmeasured checker cost (ADR 0021, Consequences).
- **Redesign implicit `take`** if readers in the backlog test often miss moves even with `edit` marked.
- **Redesign whole-owner rules** if the decoder or slice 11 code needs repeated workarounds after rulings 12, 13 and 19 land.
- **Move to Keep** when those rulings pass the corpus, a replace operation exists, and cleanup is shown with built programs.

## Open questions for the owner

1. Which slice takes rulings 1, 12, 13 and 19? Should ruling 1 land before more examples are written?
2. Should `replace` (and `swap`) on an `edit` place be a core built-in?
3. How should a type with `drop` forward `close()` to a `File` it owns?
4. Is it acceptable that `edit fn` receivers stay unmarked, given finding 1?
5. Should `self = value` be allowed in an `edit fn`? If not, the page and reference need correcting.
6. Should large implicit moves get a diagnostic, and above what size?

I edited nothing in the repository.
