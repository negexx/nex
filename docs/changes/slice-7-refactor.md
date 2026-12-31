# Slice 7 refactor: the control-flow form

Spec: [2026-12-29-slice-7-refactor](../specs/2026-12-29-slice-7-refactor.md). Plan: [2026-12-29-slice-7-refactor](../plans/2026-12-29-slice-7-refactor.md). Approved by the owner, 29 December 2026.

No language rule is added, changed or removed.

| Criterion | Given, when, then | Error case |
|---|---|---|
| `same-output` | Any input of contract B, when the baseline and the candidate check it, then streams, exit code, the graph dump and the problems of damaged graphs are the same bytes | A difference rejects the step |
| `gate` | A Release build, when the tests and `format-check` run, then only the known PowerShell policy test fails | Any other failure rejects the step |
| `cheaper` | The shapes of the spec, when contract M compares the final tree with a0de373, then each goal is met or reported with its number | A confirmed loss over 5% on any shape rejects the step that causes it |

Consumers: `ownership/` and `compiler/lower/` read graphs; the slice 8 refactor shares the headers listed in the plan. Exclusions: the spec's Scope. Rollback: revert the step's commit; steps 5 to 7 in reverse order.
