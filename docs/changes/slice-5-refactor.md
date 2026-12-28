# Slice 5 refactor: type checking

Spec: [2026-12-26-slice-5-refactor](../specs/2026-12-26-slice-5-refactor.md). Plan: [2026-12-26-slice-5-refactor](../plans/2026-12-26-slice-5-refactor.md).

No language rule is added, changed or removed.

| Criterion | Given, when, then | Error case |
|---|---|---|
| `same-output` | Any input of contract B, when the baseline and the candidate check it, then streams, exit code and the numeric dump are the same bytes | A difference rejects the step |
| `gate` | A Release build, when the tests and `format-check` run, then only the known PowerShell policy test fails | Any other failure rejects the step |
| `faster` | The programs of the spec, when contract M compares the final tree with 765a180, then each goal is met or reported with its number | A confirmed loss over 5% on any shape rejects the step that causes it |

Consumers: `flow/`, `ownership/`, `compiler/lower/` and the slice 10 session read the tables; slice 6 builds on `walker.hpp` and `work.hpp`. Exclusions: the spec's Scope. Rollback: revert the step's commit; steps 10 to 12 in reverse order.
