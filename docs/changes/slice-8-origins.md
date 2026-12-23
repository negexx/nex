# slice-8-origins

Mode: critical. Spec: [slice 8, part 3](../specs/2026-12-23-slice-8-part-3.md). Plan: [slice-8-origins](../plans/slice-8-origins.md), steps O1 to O5.

Consumers: users of `nex check`, its `--json` output and `--emit=interface`; change `slice-8-call-loans`. Invariants: a caller's diagnostics never depend on a callee's body; diagnostics are deterministic. Exclusions: loans through call results. Rollback: revert the pull request; it restores two pending corpus entries.

## Changed rules

| ID | Given / When / Then | Error case |
|---|---|---|
| ORIGIN-INFER | Given one parameter that visibly holds data and a struct parameter / When the result is a view and there is no `from` / Then the first is the origin | Two visibly holding parameters: NX0206 |
| ORIGIN-FROM | Given `from s` with a struct `s` that contains storage / Then accepted | `from` a `take` parameter, a scalar, an unknown name, or on a result with no view: NX0206 |
| ORIGIN-BODY | Given `from input` / When `scratch[..1]` is returned / Then NX0205 at the return | A local returned: NX0202, which wins |
| ORIGIN-IFACE | Given an interface and an implementation with different origins / Then NX0603 | An implementation with no origin conforms |
| ORIGIN-PRINT | Given an inferred origin / When `--emit=interface` / Then `from name` is printed | No origin prints nothing |
| ORIGIN-COUNT | Given an NX0205 whose origins are all eligible parameters / Then it counts as more than one origin | Another NX0205 does not |

## Results

Built on branch `claude/slice-8-part-3` over `71e5bc9`, merged in PR #27. The rules above are implemented ([ADR 0023](../decisions/0023-call-loans.md), proposed). At that merge the corpus had 151 cases in 166 files, with one still pending: `inspect_clear_while_view_live`.

This part followed no loan through the result of a call and no view that a call stores. Part 3b ([slice-8-call-loans](slice-8-call-loans.md)) adds both.

Gate on 23 December 2026 (`clang-cl-release`, uncommitted on 71e5bc9): `format-check` and `tidy` pass. Full `ctest -j 6`: 2,665 tests, one failure, `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, because this machine's PowerShell policy blocks the script; this change does not touch it. Eight symlink and non-regular-file tests are skipped. Task o5 stays open in the ledger for that failure.
