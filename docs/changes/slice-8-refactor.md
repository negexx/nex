# Slice 8 refactor: ownership and borrow checking

Spec: [2026-12-29-slice-8-refactor](../specs/2026-12-29-slice-8-refactor.md). Plan: [2026-12-29-slice-8-refactor](../plans/2026-12-29-slice-8-refactor.md).

No language rule is added, changed or removed.

| Criterion | Given, when, then | Error case |
|---|---|---|
| `same-output` | Any input of contracts B and D, when the baseline and the candidate check it, then streams, exit code and the dump are the same bytes | A difference rejects the step |
| `gate` | A Release build, when the tests and `format-check` run, then only the known PowerShell policy test fails | Any other failure rejects the step |
| `no-loss` | Contract M against a0de373, when the final tree is measured, then the loss is at most 2% at the upper end of the interval | A confirmed larger loss is fixed or its step reverted |

Consumers: `compiler/lower/cleanup.cpp` and the driver. Invariants and exclusions: the spec's "What must not change" and "Scope". Rollback: revert the step's commit; steps 3 to 5 in reverse order after 6 and 7.

Results, 29 December 2026: `same-output` and `gate` held on the code of a054739; `no-loss` is not recorded here. The figures are in [the plan](../plans/2026-12-29-slice-8-refactor.md#results), and the structure in [ADR 0040](../decisions/0040-ownership-checker-structure.md) (proposed).
