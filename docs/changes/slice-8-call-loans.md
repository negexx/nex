# slice-8-call-loans

Mode: critical. Spec: [slice 8, part 3](../specs/2026-12-23-slice-8-part-3.md). Plan: [slice-8-origins](../plans/slice-8-origins.md), steps C1 to C5. Requires `slice-8-origins`.

Consumers: users of `nex check`; slices 9 to 11. Invariants: a caller's diagnostics come from callee signatures only; diagnostics are deterministic. Exclusions: the non-goals of the spec. Rollback: revert the pull request; it restores the pending corpus list.

## Changed rules

| ID | Given / When / Then | Error case |
|---|---|---|
| CALL-HOLD | Given `let b = payload(p)?` / When `p.clear()` precedes a use of `b` / Then NX0201 | `b` dead: clean |
| CALL-REBORROW | Given `row(w)` with a `ViewMut` origin / When `w[0].clear()` while the result is live / Then NX0201 | Result dead: clean |
| CALL-UNNAMED | Given `append_view(p, head(p))` / Then NX0204 | Independent owners: clean |
| CALL-STORE | Given `put(w, p[..])` with `w` a `ViewMut` of views / When `p.clear()` follows / Then NX0201; `put(w, local[..])` is NX0202 | Static data: clean |
| CALL-CROSS | Given a callee in another module or behind an interface / Then the same rules from its signature | A changed callee body changes nothing |
| CALL-TYPE-PARAM | Given `fn name_of<T: Named>(t: T) -> str from t` that returns `t.name()` / Then accepted | No `from`: NX0205 |
| CALL-REPLACE | Given `x = rows(x)` with `x` a `var` of type `ViewMut<Buffer<u8>>` / When `x[0].clear()` follows / Then accepted | An edit of what the old value viewed: NX0201 |

Known rejections of safe programs, and what the rule for stored views relies on, are in [ADR 0023](../decisions/0023-call-loans.md#known-rejections) (proposed).

## Results

Built on branch `claude/slice-8-part-3b` over `95673fd`, not merged. The rules above are implemented. The corpus has 158 cases in 174 files and none is pending: the list, its fixture and its handling in the runner are removed. The corpus has five conservative rejections: `type_parameter_not_named` joins the four of part 3a.

`OwnershipScaling.ManyValuesOfOneViewMut` uses a small size on purpose. Its counted steps grow by 4 when the size doubles, but larger graphs leave the cache, which made the measured ratio pass its limit of 6 on a busy machine.

Gate on 23 December 2026 (`clang-cl-release`, uncommitted on `95673fd`), after the review fixes: `format-check` and `clang-tidy` pass. Full `ctest -j 6`: 2,715 tests, one failure, `NexFrontendMeasure.WrapperPassesAPathWithSpaces`, because this machine's PowerShell policy blocks the script, and eight symlink and non-regular-file tests skipped. The last edit before this `clang-tidy` run only rewrote split test strings as raw strings; the full suite was run again after it, with the same result. `msvc-*`, `gcc-*` and Debug were not run.

The ledger (`slice-8-call-loans`) was not advanced: it waits for `slice-8-origins`, whose last step has a check that includes the failing test.

## ADR 0006 cases that had no test

The verification section of [ADR 0006](../decisions/0006-origin-clause.md) lists what to check. Part 3a and the corpus covered the rest. These four had no test, or only one that could not fail while call results held nothing, and have one since step C3:

| Case | Test |
|---|---|
| A caller uses `scratch` while the result of `select_field` is live, and may not clear `input` | `OwnershipLoans.TheScratchOfAParserIsReusedWhileItsFieldIsLive` |
| The origin is checked at a return on the error path, here in the handler of a `catch` | `OwnershipLoans.TheOriginIsCheckedAtAReturnOnTheErrorPath` |
| A function with no parameters, or only an error enum, returns string literals | `OwnershipLoans.AFunctionWithNothingToBorrowReturnsStringLiterals` |
| A caller in another module has the origin of the signature, whatever the body does | `PackageCommand.ViewsFromAnotherModuleAreLoansOfItsSignatures` |
