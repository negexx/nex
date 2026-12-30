# Feature evaluations

Advice from [the rubric](../../feature-evaluation.md), not decisions. Only an accepted ADR binds the project. Evaluated at commit a0de373 on 28 December 2026; nothing was built or measured.

| Feature | Verdict | Score | Need | Clarity | Ease | Interaction | Expressiveness | Cost |
|---|---|---|---|---|---|---|---|---|
| [Errors and Result](errors-and-result.md) | Revise | 3.3 | 4 | 4 | 3 | 2 | 2 | unknown |
| [Access modes](access-modes.md) | Revise | 3.0 | 4 | 3 | 3 | 2 | 2 | unknown |
| [Generics and interfaces](generics-and-interfaces.md) | Revise | 3.0 | 3 | 4 | 3 | 2 | 2 | unknown |
| [Views and origins](views-and-origins.md) | Revise | 3.8 | 5 | 4 | 3 | 3 | 2 | 4, unmeasured |
| [Structs, enums and match, accepted design](structs-enums-and-match.md) | Revise | 3.7 | 5 | 4 | 3 | 3 | 3 | 3, unmeasured |
| [Structs, enums and match, today](structs-enums-and-match.md) | Revise | 2.8 | 5 | 2 | 2 | 2 | 2 | 3, unmeasured |
| [Modules](modules.md) | Revise | 3.5 | 4 | 4 | 4 | 2 | 3 | unknown |
| [Cleanup](cleanup.md) | Revise | 3.0 | 4 | 3 | 3 | 2 | 2 | unknown |
| [Cleanup, unclosed written files rule alone](cleanup.md) | Revise | 2.4 | 3 | 2 | 2 | 2 | 3 | unknown |
| [Closures, proposal](closures.md) | Revise | 3.1 | 3 | 4 | 3 | 2 | 3 | unknown |

The views and structs rows were added on 29 December 2026 and score cost, which the other rows leave unknown. Over the same 11 weight points, without cost, they are 3.7, 3.8 and 2.8.

The reports are kept as the evaluators wrote them. The probe programs they name were in a temporary folder; only those quoted in a report are preserved.

Shorter answers without a score are in [design questions](design-questions.md).

## Comparison with other languages

[Error handling in four languages](error-handling-four-languages.md): Rust 4.31, Zig 3.77, Nex 3.73, C++ `expected` 3.08, C++ exceptions 2.46. The evaluator did not read the reports above.

Coordinator notes on it:

- Nex is totalled over 11 weight points because its cost is unknown. Over the same 11, Zig is also 3.73, so the two are level. Rust is 4.36.
- Nex errors scored 3.3 in the single-feature report and 3.73 here: clarity 4 and then 5, interaction 2 and then 3. Treat differences under about 0.5 as noise.
- Its cleanup "pass" for Nex rests on reading IR. By the earlier standard it is unknown.

[Access modes in six languages](access-modes-six-languages.md), 29 December 2026: Rust 4.08, Hylo 3.62, Nex as designed 3.58, Mojo 3.46, Swift 3.08, C++ 2.54, Nex as implemented 2.36.

[Generics and interfaces in six languages](generics-six-languages.md), 29 December 2026: Rust 3.92, Swift 3.46, Zig 3.15, Nex design 3.09, C++ 2.85, Go 2.69, Nex as implemented 2.45.

Decisions taken from them, accepted and not implemented: [ADR 0036](../../decisions/0036-replace-through-exclusive-access.md) (`replace`) and [ADR 0037](../../decisions/0037-conformance-coherence-and-dispatch.md) (coherence, visible dynamic dispatch). Their other recommendations are not decided.

Coordinator notes on both:

- Re-checked with `nex check`: `resize(b, b.len)` is accepted and a generic function gives NX1001 under `--emit=ir`. Swift, Hylo, Mojo, Go and Zig claims rest on documentation.
- The access modes report scores cost 4 for Nex as designed, which is unmeasured; the generics report leaves it unknown.
- Single-feature reports gave both features 3.0; these give "Nex as implemented" 2.36 and 2.45. Scores move about 0.5 between evaluators.

## Error design recommendation

[Research across languages](error-design-recommendation.md), 29 December 2026: let `?` wrap an error through a case marked `from`, make `IoError` and `AllocError` cases nameable, and print the nested cause from `main`. The `from` marker is now accepted in [ADR 0044](../../decisions/0044-error-conversion-from-cases.md), not implemented; the other two changes are not decided. Re-checked with `nex check`: crossing error types is NX0502 today, and `a(from u32)` is a syntax error today. The web claims about other languages were not re-checked.

## Coordinator notes

- **Cleanup gate:** the errors report says "pass, limited" after reading IR only. Under the standard used for the other two it is **unknown**.
- **Probes re-run and matching:**
  - Access modes: the silent `read` to `edit` change, matching out of an `Option`, replacing through `edit`.
  - Errors: converting with `match`, losing a `Result` by passing or storing it, naming an `IoError` case, `load() catch 0 + 1`.
  - Generics: the private body edit that breaks a caller, the second interface on a generic struct, moving a field out of `self`, the uncallable static-only generic.
- Everything else rests on the report alone.

## Coordinator notes on views and on structs, enums and match

- **Re-run with `nex check` and matching:**
  - Views: a static result borrowing its argument, the private field changing a method's origin across modules, the unreachable `ViewMut` of views, ranges applied to the wrong buffer, the view of an owned payload.
  - Structs, enums and match: the bare-name catch-all, the early return in a value `match`, `self = ...`, `impl E`, NX0402 naming no case, the lost `Copy`, the struct payload that cannot be read.
- **Private field and receivers:** [ADR 0021](../../decisions/0021-feature-audit-rulings.md) ruling 9 infers a borrow from the receiver and says a private field can no longer change a signature's meaning. The checker infers it only when the receiver holds storage, so it disagrees with the ruling as worded.
- **Cleanup gate:** the structs report says "pass" from the specification and ran no program. By the standard above it is **unknown**.
- Neither evaluator read the earlier reports. Their totals are not comparable to closer than about 0.5.
- Decisions taken from them, accepted and not implemented: [ADR 0038](../../decisions/0038-static-origin-and-receiver-borrows.md) (`from static`, receiver borrows) and [ADR 0039](../../decisions/0039-enum-methods-and-leaving-arms.md) (enum methods, arms that leave a `match`). Their other recommendations are not decided.

## Coordinator notes on modules, cleanup and closures

Run on 29 December 2026. Nothing was built or measured. Decisions taken from them, accepted and not implemented: [ADR 0041](../../decisions/0041-module-boundaries.md) (modules), [ADR 0042](../../decisions/0042-must-finish-types-and-the-drop-block.md) (cleanup, replacing ruling 34) and [ADR 0043](../../decisions/0043-first-version-of-closures.md) (closures). Recommendations they do not cover are not decided.

- **Re-run with `nex check` and matching:**
  - Modules: a method arriving from a module the caller never imports, with no `--emit=deps` edge to it; a `pub` function returning a private type; `lib.nex` beside `main.nex`.
  - Cleanup: a struct and an `Option` that cannot close their own file, a `Result` rejected through a generic.
  - Closures: the hand-written equivalents of the view store and the parameter mode, and a named function refused as a value.
- **Closures:** closure syntax does not parse, so its findings are about the proposal's text. The view-store hole is an argument, not a reproduced program.
- **Unclosed written files:** [ADR 0021](../../decisions/0021-feature-audit-rulings.md) ruling 34 is accepted. The cleanup report argues it cannot be decided from signatures and recommends a duty declared on the type.
- **Against ADR 0039:** the closures report notes that `return` after `=>` would leave the closure in one place and the function in a `match` arm.

## Review of the decision records

29 December 2026, three Opus reviewers. Nothing was built.

- [Borrowing decisions](adr-review-borrowing.md): 0045 should not be accepted as written; 0043 has use-after-free holes and needs an amendment before it is built; 0046 is sound as written; 0036, 0038 and 0042 need smaller changes. The holes are read from the text, since none of these is implemented.
- [Other new decisions](adr-review-new-decisions.md): 0044 (then numbered 0035), 0037, 0039, 0041 and 0021 need changes; none needs reconsidering.
- [Older records](adr-review-older-records.md): 0011, 0021, 0023 and 0025 state things that are false; several others are stale.
- Re-run and matching: the two private-field cases, the import cycle that 0041 would create, and today's equivalents of several borrowing programs.
- The fixes were applied the same day. A [second review](adr-review-borrowing-second.md) of 0043 and 0045 found further holes; its fixes are applied too and have not been reviewed again.

## Shared problems

- Owned values get stuck in `Option`, enums and fields. ADR 0021 rulings 12 and 13 cover much of this.
- A failed `close()` can be lost by storing its `Result`.
- Accepted rulings are not implemented; for access modes the roadmap assigns them no slice.
- Some documents disagree with the compiler.

## Suggested order

1. Schedule rulings 1, 12, 13, 24 and 35.
2. Decide how enums get methods and interfaces before ruling 37.
3. Decide how errors convert between types.

## Lower-friction proposals, 30 December 2026

Proposals only; no decision record has changed, and neither report has had an adversarial review.

- [Closures and view structs](friction-closures-and-view-structs.md) (ADRs 0043 and 0045)
- [Modules and receivers](friction-modules-and-receivers.md) (ADRs 0041 and 0038)
