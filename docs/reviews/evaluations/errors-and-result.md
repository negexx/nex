# Errors and Result: evaluation, 28 December 2026, commit a0de373

## Verdict: Revise
The core holds: one typed error, visible `?`, no unwinding, and an error for an ignored result. Composition across error domains, the opaque `IoError`/`AllocError`, and several wrong statements in the docs need work.

**Evidence limits**
- "Checked" means I ran `nex check` with the existing binary. Nothing here is Built or Measured, because that binary refuses `nex build` (no native backend).
- The binary may be older than the source. It was built at 22:54, and the merge commit that brought slice 10 into this branch is from 22:57. It does know the slice 10 `build` command, so it is probably equivalent.
- Probes are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\errors`. The repository was not edited.

## Most important findings

**1. The documented way to convert an error does not work when the success value is needed.** `docs/site/src/errors.md:23` and `docs/reference.md:2091` say "convert with `match` and `throw`". A block arm is always `void`, so this is rejected (Checked, `q01_match_convert.nex`):
```nex
let x = match load() {
    .ok(v) => v,               // NX0401: expected `void`, found `u32`
    .err(_) => { throw .b },
}
```
- What works is `load() catch |e| { throw .b }`, which `errors.md:290` gives.
- `Option` has no equivalent. `catch` rejects an `Option` (`q03`), and the same `match` shape fails (`q02`). "Absent becomes an error" needs a helper function or a pre-set `var`.
- Letting an arm that always leaves the function take any type would fix both.

**2. With several error domains, `?` disappears.** In the four-domain program below, all 5 fallible lines of `handle` need a hand-written wrapper.
- Within one domain (`decode`), `?` reads well.
- `Nex.md:301` requires explicit conversion, so this is deliberate. The cost falls on every application layer.

**3. `IoError` and `AllocError` are opaque.**
- User code cannot name a case (`q12`, NX0301), throw one (`p14`, NX0503) or compare two (`q13`, NX0404).
- Not-found and access-denied are therefore indistinguishable. The IR shows a single hidden case, `failed`.
- Interfaces take no type parameters (`q16`), and a conforming method must have the same `throws` type (`q14`, NX0603). The proposed `Reader`/`Writer` fix `IoError` (`docs/proposals/api/system/files.md:108-109`), so an in-memory implementation has no direct way to produce a failure. The only route I found is obtaining an `IoError` from a failing `File.open("")` (`q15`).

**4. "A `Result` cannot be dropped silently" (`result.md:10`) is too strong.** All of these lose a failed `close` and are accepted (Checked, `q07`, `r05`):
```nex
fn ignore(r: Result<void, IoError>) { }
ignore(file.close())
let s = Slot { r: file.close() }      // s is never read
Option.some(file.close())             // as a bare statement
```
The reference documents this: passing or storing counts as handling (`reference.md:2189-2191`). The page's rule section says so too, but the summary sentence does not.

**5. Ruling 6 (parentheses around `catch`) misses the dangerous side.**
- `base + load() catch 0` is already rejected, with NX0404 (`p09`), because `+` never accepts a `Result`.
- `load() catch 0 + 1` is accepted and means a fallback of 1 (`r02`, confirmed in the IR). ADR 0021 lists this side only as an open point.

**6. The final error message loses the cause.** `main` reports only the outer case (`compiler/llvm/entry.cpp:139-182`; ADR 0029:21, status proposed). By that code, `throw .decode(.bad_tag(9))` prints `nex: error: AppError.decode`. The wrapping that finding 2 forces therefore hides the useful part. I read this in the source and did not run it.

## Disagreements between documents and compiler

| Where | Problem |
|---|---|
| `errors.md:448`, `cleanup.md:10`, `contracts.md:42` | Say no native code exists or nothing runs. `reference.md:482` says `nex build` is implemented on Windows |
| `docs/proposals/api/collections/vec.md:159` | Says the caller cannot take the file back. True for `match` (`p08`, NX0210), but `catch \|back\| { ... }` hands back an owned error (`p07`, `r08`) |
| `vec.md:150` | Uses `-> Result<void, File>`, which ruling 5 bans. `throws(File)` with `throw file` works today (`p06`) |
| `docs/proposals/api/text/string.md:146-147` | Starts a line with `catch`. That is NX0102 (`s03`), and ADR 0005 forbids it |
| `errors.md:283-290`, `reference.md:2242` | Omit `catch \|e\| expr`. The grammar has it (`reference.md:3739`) and the checker accepts it (`p05`, `q05`). It is the short way to log and then default |
| `Nex.md:300-301` | States rulings 5 and 6 as current. The compiler still accepts `-> Result` (`q11`) |
| `nex check` and `main` | Accepts `main() -> i32 throws(i32)` and `main() -> Result<void, E>` (`q22`, `q23`). The slice 10 record (line 40) makes other `main` signatures a `nex build` diagnostic |

## Composition program (`r01_app.nex`, accepted)
```nex
enum DecodeError { short, bad_tag(u8), too_long(u8) }
enum RuleError { over_limit(u32) }
enum AppError { io(IoError), memory(AllocError), decode(DecodeError), rule(RuleError) }

fn handle(path: str, input: View<u8>, edit out: Buffer<u32>) throws(AppError) {
    let file = File.open(path) catch |e| { throw .io(e) }
    let record = decode(input) catch |e| { throw .decode(e) }
    let value = check(record) catch |e| { throw .rule(e) }
    out.try_push(value) catch |e| { throw .memory(e) }
    file.close() catch |e| { throw .io(e) }
}
```
- **Good:** causes stay typed, and nested patterns such as `.decode(.bad_tag(_))` are matched exhaustively in one flat `match`.
- **Bad:** a generic helper cannot shorten the wrappers for the main use case. A user-written `or_err<T, X, Y>` works for `usize` (`s02`) but not for a decoder returning `View<u8>` (`s01`, NX0602).

## Gates

| Gate | Result | Evidence |
|---|---|---|
| Safety | Pass | Checked: errors hold no views (`r12`, `r13`, NX0208). Clearing the buffer inside an error handler is accepted, and view origins survive `?` and `catch` (`q06`). I found no hole |
| Cleanup | Pass, limited | Specified at `reference.md:1342`. For `r04`, I read the IR of all four failure exits and each `File` is released or moved once. Not run |
| Visible cost | Pass | Specified: errors are plain values and `?` is visible. Result size is not visible at the call |
| No mandatory runtime | Pass | Specified |
| Frontend independence | Pass | Checked: this binary has no LLVM backend and checks everything here |

## Core questions
1. **Need** (Judgment): strong for the zero-copy decoder. The simplest alternative is plain `Result` with `?`; `throws` mainly saves `.ok`/`.err` wrapping.
2. **Reading** (Checked): good. Failure is in the signature and every exit is marked.
3. **Writing** (Checked): light in one domain, heavy across domains.
4. **Diagnostics** (Checked): mostly clear. The weak one is `return .err(.a)` in a `throws` function: "`.err` needs an expected enum type" (NX0405, `q21`). It should say "use `throw`", and it will matter more once ruling 5 lands. `p09` does not mention `catch` or parentheses.
5. **Cost:** unknown. ADR 0028:41 (proposed) keeps every enum in memory and returns it through a pointer, so even `Result<u32, E>` is not returned in registers. Nothing was measured.
6. **Interaction:** ownership and borrowing work well. Generics over `throws(X)` work (`p04`). Views in generics, interfaces and `Option` are the weak spots.
7. **Change** (Judgment from specified rules): changing `E` breaks every `?` on the function. A new error case breaks every exhaustive `match`. I found no way to mark an enum as open to growth.
8. **Rejected programs** (Checked): value `match` with a throwing arm; `match` binding a `File` (`r10`; ruling 12 will allow it); `catch { assert(false) }` as "trap on error" (`q04`, NX0401); error messages held as `str` (`r13`).
9. **Rejection test:** see the end.

## Feature-specific questions
- **How do domains combine?** Only by hand-wrapping in an outer enum (finding 2).
- **Can a failure be lost?** Not by a bare call or an unused binding (`q20`). Yes through a `read` parameter or a stored value (finding 4).
- **Can the caller act on the error?** Yes for user enums, no for `IoError` and `AllocError` (finding 3).
- **Is trap versus error clear?** Yes. The table at `reference.md:3069` is precise, but there is no short form for "this cannot fail, trap if it does".

## Scores

| Criterion | Weight | Score |
|---|---|---|
| Need | 3 | 4 |
| Clarity for the reader | 3 | 4 |
| Cost | 2 | unknown |
| Interaction with the language | 2 | 2 |
| Ease of use and diagnostics | 2 | 3 |
| Expressiveness | 1 | 2 |

**Total 3.3 of 5** over 11 of 13 weight points; Cost is unscored.

## Alternatives
- **Rust** (compiled with rustc 1.97.1): `?` converts through `From`, and a `match` arm may return early. An ignored `Result` is a warning, where Nex gives an error. rustc also stays silent when a `Result` is passed by reference or stored in a struct, so finding 4 is no worse than Rust.
- **Zig** (documentation read through a summary): error sets merge with `||`, and a subset coerces to a superset, so `try` keeps working across domains. It also has error return traces. That its errors carry no payload is unchecked.
- **Swift** (SE-0413, read through a summary): also allows one typed error, and recommends untyped `throws` for most code because propagation dominates. Nex has no untyped fallback.
- **C++ `std::expected`** (unchecked): has no propagation operator.
- **Do without `throws`:** loses little expressiveness, but `throws` reads better and ruling 5 leaves one spelling.

## Suggested changes, in order
1. Let a `match` arm that always leaves the function take any type.
2. Decide on a short explicit conversion, for example a declared wrapping case that `?` may use.
3. Give `IoError` and `AllocError` nameable cases.
4. Extend ruling 6 to the right operand of `catch`.
5. Print nested cases from `main`.
6. Fix the documentation rows above and the `.err` message.

## Top risks and rejection test
- **Risks:** wrapper noise pushes users to one giant error enum or to `catch { throw .failed }`, which discards the cause. `IoError` could freeze as opaque in public interfaces. Large error payloads could enlarge every result (`Nex.md:304` warns of this).
- **Would move it to Keep:** changes 1 and 3 made, plus a real multi-module program where most cross-domain calls need no block.
- **Would justify a redesign:** in such a program most fallible calls still need hand-written conversion, or a measurement shows memory-returned results slow the decoder materially.

## Open questions for the owner
1. Is "Nex never converts error types" final, or may a declared wrapping case be used by `?`?
2. Should `IoError` keep the platform code? `files.md` lists this as open.
3. Should interfaces be able to name their error type?
4. Should passing a `Result` to a `read` parameter still count as handling it?
5. Does ruling 5 also ban `-> Result<T, E> throws(F)` and `Result` parameters? "In a signature" is ambiguous.
6. Is a "trap on error" form wanted?
