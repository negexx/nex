# Error handling for Nex: recommendation (commit a0de373, 29 Dec 2026)

## Recommendation
**Let `?` wrap an error through an enum case that its author marks with `from`. Keep everything else about `throws(E)`.**

```nex
enum LoadError {
    io(from IoError),
    parse(from ParseError),
    memory(from AllocError),
    over_limit(u32),
}

fn load(path: str, header: View<u8>, edit out: Buffer<u8>) -> u8 throws(LoadError) {
    let file = File.open(path)?      // .io
    let n = parse(header)?           // .parse
    out.try_push(n)?                 // .memory
    file.close()?                    // .io
    if n > 100 { throw .over_limit(100) }
    return n
}
```

**On the owner's question: yes, `from` can be inferred, but I advise against it at first.** `from` does not repeat the type. It says "any `IoError`, from any call, belongs in this case". The compiler cannot know that:

```nex
enum SaveError { open_failed(IoError), over_limit }
f.close()?        // inference would report a failed close as open_failed
```

- Today this is NX0502 (checked). With inference it compiles and is wrong.
- Starting with `from` and dropping it later breaks no program that relies on `?`. Going the other way does.
- The two designs differ by one rule, so choosing inference later is cheap.

Two companion changes matter as much:
1. **Nameable cases for `IoError` and `AllocError`.**
2. **`main` prints the nested cause.**

**Verdict on the current feature: Revise.**

## Comparison
Scores are my judgment, 1 to 5. Weights are need 3, clarity 3, interaction 2, ease 2, expressiveness 1. Cost (weight 2) is unscored because nothing was measured.

| Design | Need | Clarity | Interaction | Ease | Expr. | Total | Main problem |
|---|---|---|---|---|---|---|---|
| **A. Marked case, `io(from IoError)`** | 5 | 4 | 4 | 4 | 3 | **4.18** | One word per case; the wrap is not visible at the call |
| B. Inferred when one case holds the type | 5 | 3 | 3 | 5 | 3 | 3.91 | Silent misfiling, as above |
| C. Unions, `throws(A \| B)` | 5 | 4 | 2 | 4 | 4 | 3.91 | New structural type kind in a nominal language |
| E. Shorter `catch`, naming the case per call | 3 | 5 | 4 | 3 | 3 | 3.73 | Still noise on every call |
| F. Conversion interface, like `From` | 5 | 3 | 2 | 3 | 5 | 3.55 | `?` can run user code that allocates: fails the visible-cost gate |
| Today | 2 | 5 | 3 | 2 | 3 | 3.09 | One block per crossing call |
| D. Inferred error sets | 4 | 2 | 1 | 3 | 4 | 2.73 | A body edit changes the public signature |

- **A, B and C are within the 0.5 noise the project already noted.** The tie-breakers are the misfiling example, the one-way compatibility and compiler size, not the totals.
- **Gates for A:** by design it should pass safety, visible cost, no runtime and frontend independence. Cleanup is unknown until built.
- **Why not unions now:** they need tag remapping when widened, a rule for `throws(E | IoError)` when `E` is `IoError`, matching by type, and an order for layout. They could be added later.

## What other languages do

| Language | Crossing error types | Lesson |
|---|---|---|
| [Swift](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0413-typed-throws.md) | One typed error. Different types need `do`/`catch`. Recommends untyped `throws` for most code. Rejected `throws(A, B)` as too complex; `A \| B` is a possible future direction | Its escape hatch, `any Error`, can cost heap allocation, so it does not suit Nex |
| [Rust](https://doc.rust-lang.org/reference/expressions/operator-expr.html) | `?` calls `From::from` | Short, but runs arbitrary code |
| [thiserror](https://docs.rs/thiserror/latest/thiserror/) | `#[from]` marks a case, which may hold no other field except a backtrace | The closest precedent for A |
| [anyhow](https://docs.rs/anyhow/latest/anyhow/) | Erased error plus context | Needs a global allocator |
| [Zig](https://ziglang.org/documentation/master/) | Sets merge with `\|\|` and widen automatically. Payloads are not described | Its docs list drawbacks of inferred sets: recursion, function pointers, targets that differ |
| [Go](https://go.dev/blog/go1.13-errors) | `%w` wrapping | Wrapping makes the inner error part of your API. The team [stopped pursuing error syntax](https://go.dev/blog/error-syntax) in June 2025 |
| C++ | [`error_code`](https://en.cppreference.com/w/cpp/error/error_code) is an integer plus a category. [P0709](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2019/p0709r4.pdf) proposes one `std::error`; an SG14 poll on typed `throws{E}` was 4-2-5. [P2561](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/p2561r3.html) (propagation operator) is still a proposal | One universal code loses exhaustive matching |
| [Kotlin](https://github.com/Kotlin/KEEP/blob/main/proposals/KEEP-0441-rich-errors-motivation.md) | Error unions, in design review | It bans generic errors and error superclasses to keep them workable |
| [Roc](https://www.roc-lang.org/tutorial) | Structural tags; `x ? f` maps the error at the call | Best model if Nex later wants call-site mapping. Automatic union growth across `?` is unverified in its official docs |
| [OCaml](https://ocaml.org/manual/5.3/polyvariant.html) | Open variant sets | The manual warns of weaker checking and missed typos |
| [Odin](https://odin-lang.org/docs/overview/) | A variant converts to its union implicitly | Closest to B. Whether `or_return` applies that conversion is not stated |
| [Mojo](https://mojolang.org/docs/manual/errors/) | One error type; implicit conversion if one exists | Same shape as F |
| [Gleam](https://hexdocs.pm/gleam_stdlib/gleam/result.html) | `map_error`, then `try` | Explicit, one call per crossing |
| [Koka](https://github.com/koka-lang/koka/blob/master/doc/spec/tour.kk.md) | Errors are inferred effects | A much larger type system |
| Hylo | No error design found; the [spec](https://github.com/hylo-lang/specification/blob/main/spec.md) reserves `try`/`catch` and has union subtyping | Nothing to copy yet |

**Small local check:** in 5 published Rust crates on this machine (11 `thiserror` enums), 27 single-error cases use `#[from]` and about 4 do not. Three of those four are one enum with `Open`, `CreateDir` and `Lock`, all holding `io::Error`. That is the situation inference cannot sort out. The sample is far too small to generalise.

## The design

**Syntax.** `enum_case = IDENT [ "(" ( "from" type | type { "," type } ) [ "," ] ")" ]`. `from` is already a keyword, and `io(from IoError)` is a syntax error today (checked), so this is purely additive.

**Type checking of `expr?` in a `throws(E)` function, operand error `F`:**
1. If `F` is `E`, propagate unchanged, as now.
2. Else, if `E` is an enum with a `from` case holding exactly `F`, wrap it.
3. Else NX0502.

- One step only: never a chain through two enums.
- Only `?` converts. `throw e`, `return` and `catch` do not.
- A `test` block still takes any error unchanged.

**Declaration rules.**
- A `from` case has exactly one payload.
- Two `from` cases of one enum cannot hold the same type, also through an alias.
- Unmarked cases of that type are allowed beside it and are chosen by hand: `catch |e| { throw .close_failed(e) }`.

**Generics.**
- Inside a generic body, an error of type parameter `E` only matches `E` itself, as today.
- A `from` payload may not mention a type parameter in the first version. `enum Wrap<T> { inner(T), io(IoError) }` used as `Wrap<IoError>` is legal today (checked), so two `from` cases could collide after instantiation.
- If only `?` would fix a call's error type, it is still the function's own `E` (that hint exists today, checked).

**Modules.** `from` is part of the enum's public contract.
- `--emit=interface` prints it and interface hashes include it.
- Removing it breaks functions that rely on it.
- The wrap uses only the enum's declaration, never another body.

**C boundary.**
- `throws` does not cross it. An exported function matches and returns a status it chose, as the `Nex.md` wrapper does.
- An exhaustive `fn status(e: LoadError) -> i32` works today (checked). A new error case then stops the build instead of silently renumbering C codes.
- Never export the case index: reordering cases would change it.

**Lowering and layout.**
- No new IR instruction. Today's hand-written `catch` already lowers to `aggregate LoadError.parse(...)`, then `set_case .err` (read in the emitted IR).
- The wrap runs only on the error path: move the payload, write a tag. No allocation and no user code.
- By the rules of proposed ADR 0028, the example `LoadError` is 8 bytes and `Result<u8, LoadError>` is 12 (calculated, not measured). Nested tags are not flattened.

**`IoError` and `AllocError`.**
- Suggested start: `IoError { not_found, access_denied, already_exists, invalid_path, other(u32) }`, with the platform code in `other`.
- `AllocError { out_of_memory }`.
- Both stay `Copy`.

**Context and traces.**
- Context is small typed data, added by hand where it matters. Errors cannot hold a `str` (NX0208).
- `main` should print the chain, for example `LoadError.io: IoError.not_found`. Today's code names only the outer case (read in `compiler/llvm/entry.cpp`).
- Defer return traces. Zig's cost one write on the success path plus a recording call per failing return, and need storage that would touch the calling convention.

**Diagnostics.**
- NX0502: "the error is `ParseError`, and no `from` case of `LoadError` takes it". The help shows the edit `parse(from ParseError)` when such a case exists, or the `catch` form.
- One new code, NX0505 (no use found in docs, compiler or tests), for a bad `from`: several payloads, a duplicate type or a type parameter.

**Migration.** Nothing breaks. Existing `catch` blocks keep working and can be deleted one at a time. Naming `IoError` cases is separate, and changes the name `main` prints today (`IoError.failed`).

## Implementation steps
1. **ADR**, then reference, grammar and failing corpus cases.
2. **Parser:** `parse_enum_case` in `compiler/frontend/detail/parser_members.hpp`, and `EnumCase` in `syntax_declarations.hpp`.
3. **Declarations:** `declare_enum` in `compiler/analysis/declarations.cpp` checks the rules and records payload type to case. Interface output prints `from`.
4. **Checker:** `Walker::propagated_type` in `compiler/analysis/results.cpp` looks up the case and records it for that `?`.
   - *Main risk:* inside generic calls the type may still be unsolved, and `take_back` retypes expressions. The lookup must wait for a solved type, and the record must be reset with the others.
5. **Control flow:** `finish_propagate` in `compiler/analysis/flow/lower_control.cpp` emits the case aggregate before the `.err` write.
6. **Lowering, verifier and LLVM:** I expect no change. Test with an error that owns a `File`.
7. **Separately:** `IoError` cases (`names/builtins.cpp`, `lower/types.cpp`, `llvm/builtins.cpp`, `runtime/`) and nested names in `llvm/entry.cpp`.

## ADRs and conflicts
- **Needs an ADR:** the `from` case and `?` conversion. Separate ones for `IoError`/`AllocError` cases and, later, traces. The C mapping belongs in the C boundary ADR that ruling 18 already asks for.
- **Accepted ADRs:** I found no direct conflict. It extends 0007 (grammar), 0012 (`?` checking), 0014 (inference) and 0015 (how `?` lowers), and gives `from` a second meaning beside 0006. ADR 0021 does not rule on error conversion.
- **Text that must change:**
  - `Nex.md:301`, "Conversion between error domains must be explicit": say "declared".
  - `Nex.md:282` and `:617`, which limit implicit conversions: name this exception.
  - `reference.md:747` and `:2091`.
  - `errors.md:23` and `:237`, "Nex never converts error types".
- **Proposed, not binding:** 0029 fixes the name `IoError.failed`.

## What would make me reject it
Fix these before testing, on one real multi-module program:
- **Over a third of cross-type calls still need a `catch` block:** prefer call-site naming (E).
- **Reviews find errors filed under the wrong `from` case:** same conclusion.
- **Nearly every single-error case is marked and inference would never have misfiled one:** drop the marker (B).
- **Wrapper enums mostly repeat the same list of types:** reopen unions (C).
- **Nested results measurably slow the decoder:** revisit layout first.

## Open questions for the owner
1. Is a declared conversion acceptable, given "must be explicit" in `Nex.md`?
2. Marker (A) or inference (B)? I advise A.
3. May `IoError` gain cases later? If so, matches need a required `_`, like Rust's [`#[non_exhaustive]`](https://doc.rust-lang.org/reference/attributes/type_system.html).
4. Should `IoError` always keep the platform code, or only in `other`?
5. Should interfaces such as `Reader` be able to name their own error type?

A related fix outside this design: let a `match` arm that always leaves the function take any type. The documented "convert with `match` and `throw`" fails without it, according to the earlier evaluation; I did not re-run that.

## Evidence limits
- The proposed syntax is not implemented. "Checked" means `nex check` on today's language with the existing binary. Nothing was built, run or measured.
- Web pages were read through a summarising tool. For P0709 I read only the typed-`throws` section myself.
- Unverified: Kotlin's release version, Roc's automatic union growth, Odin's `or_return` conversion, and anything in Hylo beyond its spec and tour index.
- The earlier evaluations were treated as opinion. I re-checked the exact-match rule, the hidden `failed` case and the outer-name-only printing.
- The repository was not edited. Probes and the crate survey are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\errdesign`.
