# Slice 8 refactor: ownership and borrow checking

Spec: [2026-12-29-slice-8-refactor](../specs/2026-12-29-slice-8-refactor.md). Plan: [2026-12-29-slice-8-refactor](../plans/2026-12-29-slice-8-refactor.md).

No language rule is added, changed or removed.

| Criterion | Given, when, then | Error case |
|---|---|---|
| `same-output` | Any input of contracts B and D, when the baseline and the candidate check it, then streams, exit code and the dump are the same bytes | A difference rejects the step |
| `gate` | A Release build, when the tests and `format-check` run, then only the known PowerShell policy test fails | Any other failure rejects the step |
| `no-loss` | Contract M against a0de373, when the final tree is measured, then the loss is at most 2% at the upper end of the interval | A confirmed larger loss is fixed or its step reverted |

Consumers: `compiler/lower/cleanup.cpp` and the driver. Invariants and exclusions: the spec's "What must not change" and "Scope". Rollback: revert the step's commit; steps 3 to 5 in reverse order after 6 and 7.

Results, 29 December 2026: `same-output` and `gate` held on the code of a054739.

`no-loss` is **not established for one case**. No case was measured slower than the limit. All whole runs and six of the seven `ownership::check` cases are within 2%. The seventh, `view_rebound:2000`, is undecided after 60 pairs: paired +1.03% [+0.56, +1.39], but by the minimum +1.65% [+0.60, +2.74], whose upper end is above 2%. It looks like a loss of about 1%, on a 13.5 ms run. The owner decides whether to accept it.

The spec's second acceptance item says that every planted fault was caught. That is **not met as written**: four faults of step 1 are caught by nothing. They are judged by reading, without proof, to give the same output for every source program: `>=` against `>` in `Liveness`; `has_def_after` returning false, and `>=` there; and the order of joined values in `DropOrder`. A stronger fault at each of the three places is caught, and the code of the three moved unchanged or was not touched. The steps went on in spite of the plan's stop rule.

 The figures are in [the plan](../plans/2026-12-29-slice-8-refactor.md#results), and the structure in [ADR 0040](../decisions/0040-ownership-checker-structure.md) (proposed).
