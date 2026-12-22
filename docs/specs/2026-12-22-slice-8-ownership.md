# Slice 8: ownership and borrow checking

**Approved by the owner** · 22 December 2026 · Mode: critical. Parent: [master plan, slice 8](2026-12-12-nex-master-plan.md#8-ownership-and-borrow-checking).

## Goal

`nex check` enforces the ownership rules of the [reference](../language/reference.md): access modes, moves, loans and returned-view origins, within a package and across its modules.

## Why

The language promises that a reader can tell who owns the data and what can change. Today `nex check` accepts every program that breaks those rules. Slices 9 to 11 (cleanup, native code, the zero-copy decoder) assume they are enforced.

## Non-goals

No code generation or cleanup execution (slices 9 and 10). No field-precise borrowing, `from a, b`, escaping mutable subviews, `@drop`, `Box`, error composition or `await`.

## Constraints

- Rulings: [ADR 0009](../decisions/0009-ownership-rulings.md), [ADR 0006](../decisions/0006-origin-clause.md), [ADR 0017](../decisions/0017-slice-8-rulings.md). Regression cases: [memory safety plan](../plans/memory-safety.md#slice-8).
- The checker reads the [slice 7 graphs](../decisions/0015-control-flow-form.md) and does not walk the syntax tree again for an order.
- Whole-owner conflicts. C++23 under the [coding standard](../contracts/cpp-style.md). The frontend stays independent of LLVM.

## Approach

A new `compiler/analysis/ownership/` analyses one graph at a time and reads callees through their signatures only. It tracks which values may be moved (forward), which roots each view or loan may depend on (to a fixed point) and which holders are still used later (backward). A conflict is an access to a root while a live holder depends on it. Graphs are built, checked and dropped one at a time. Header errors (NX0206 and the NX0208 of declarations) are found with the signatures, before bodies.

Rejected: dense block-by-local bit sets (memory is quadratic), and extending the result-handling walk over the syntax (ADR 0015 rules it out). The chosen solver would be too slow for a generated function with about 100,000 long-lived moved locals; pruned SSA is the fallback.

## Delivery

The owner split part 2 into 2a and 2b on 22 December 2026 ([ADR 0019](../decisions/0019-loan-rulings.md), [plan](../plans/slice-8-loans.md)). Below, "pull request 2" means both.

| Pull request | Delivers | Corpus cases |
|---|---|---|
| 1 | Moves and use after move, partial moves, moves of what is not owned (NX0203 without loans, NX0210, NX0211), across joins, loops and payloads | 12 |
| 2a | Mutable places (NX0207), view-holding types (NX0208) and the header rule for `ViewMut` results (NX0206) | 8 |
| 2b | Loans and conflicts in one function (NX0201, NX0204, NX0209, local NX0202, NX0203 under a loan) and the counter of conservative rejections | 14 |
| 3 | Returned origins (NX0205, the rest of NX0206), loans from call results, origins in the module interface, checks across modules | 3 |

Graph and type gaps closed first, in pull request 1 unless noted: a `T` without `Copy` moves instead of printing `transfer?`; a call through a constraint takes its modes from the interface signature; every checked graph passes the verifier in resolved mode; a local records `let` or `var`; `read` and `edit` arguments are told apart; view holding looks into struct fields (pull request 2); `from` is resolved, checked and compared for conformance (pull request 3).

## Assumptions

- The corpus split (12, 22, 3) is the planner's reading of the 37 NX02xx cases, not yet run.
- Until pull request 3, a view returned by a call carries no loan. Pull request 2 misses those errors and adds no false rejection.
- Pull requests 1 and 2 keep an explicit list of pending corpus cases, each with its exact interim result. Pull request 3 removes it.

## Risks

| Risk | Mitigation |
|---|---|
| Quadratic time in moves, liveness and origin sets | Sparse worklist, shared identical sets, scaling tests for many moved bindings, many views, many owners joined into one view, many arguments and deep loops |
| A valid program rejected | Every `pass/` case stays clean; an accept case beside each new rejection; the conservative counter |
| Cascading or slow diagnostics | Report each move once; find the move site or last use only for a diagnostic that is kept |
| Rollback | One call in `tools/nex/check.cpp` turns body checks off, and the pending corpus list is restored with it. Header checks need their own revert |

## Test seams

`nex check` and `nex check --json` on source packages: code, line and related spans. The `nex_corpus_*` tests. Hand-built graphs for moves around a back edge and double payload moves. `--emit=interface` for origins.

## Acceptance criteria

- [ ] `let body = input[1..]` then `return payload(body)?` is clean.
- [ ] All 37 NX02xx corpus cases report their code at their line, and every `pass/` case is clean.
- [ ] The two probes of the memory safety plan are corpus cases and are rejected: `data[replace(data, other)]` (NX0204) and `fill(s[1..])` with `s: str` (NX0207).
- [ ] Each ruling of ADR 0017 has a rejecting test and, where one exists, an accepting one.
- [ ] Every ownership row of the "Correctness before speed" table in `Nex.md` has a conformance case that passes or fails as listed.
- [ ] Changing only the body of a callee does not change the caller's NX02xx diagnostics.
- [ ] Across two modules: an NX0201 through a returned view, the `--emit=interface` text of an inferred origin, and NX0603 for an origin that differs from the interface.
- [ ] The verification cases of [ADR 0006](../decisions/0006-origin-clause.md) and the rulings of [ADR 0009](../decisions/0009-ownership-rulings.md) that no corpus case covers each have a test.
- [ ] Each open form of [ADR 0015](../decisions/0015-control-flow-form.md#open-points) is rejected with a code or fully resolved, never an internal error.
- [ ] NX0201 names where the view starts, the conflicting access and the last use.
- [ ] A counter in the corpus test output reports, by cause, the programs rejected only by a conservative rule: a conflict that disjoint fields would remove, and a result that needs more than one origin. `exchange(pair.first, pair.second)` counts, `exchange(packet, packet)` does not.
- [ ] The scaling tests of the risks pass within the time and memory bounds they assert.
- [ ] Reference, diagnostic registry, corpus and coverage manifest change in the pull request that enforces a rule.

## Clarifications from the design recheck

Approved with this spec and recorded in [ADR 0017](../decisions/0017-slice-8-rulings.md). The independent review passed the design on 22 December 2026.

1. An implementation whose signature has no eligible parameter conforms to any interface origin. Its body never decides conformance, which replaces "returns only static data" in ADR 0017. A method with an eligible parameter and a different origin is NX0603 even if it only returns static data.
2. NX0201 comes before NX0203 as well as NX0204 when a named view binding supplies the loan.
3. In a mixed path such as `pairs[0].first`, the last projection decides the code: here NX0210.
4. `edit fn` on a `ViewMut` stays legal, and `self = other` inside it is NX0207.
5. Pull request 2 resolves `from` as far as the `ViewMut` header rule needs.
6. The second cause of the conservative counter is an NX0205 whose origins are all eligible parameters.
7. `let list = [input]` is NX0208 without an annotation. NX0208 on a written type is reported in unreachable code too.
8. A whole binding of an owned temporary in a `match` moves it.
9. `fill(whole_mut(p)[1..])` is accepted: a subview as an `edit` argument.

## Open questions

None.
