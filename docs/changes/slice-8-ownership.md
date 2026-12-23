# slice-8-ownership

Mode: critical. Spec: [slice 8](../specs/2026-12-22-slice-8-ownership.md). Rulings: [ADR 0017](../decisions/0017-slice-8-rulings.md), [ADR 0009](../decisions/0009-ownership-rulings.md), [ADR 0019](../decisions/0019-loan-rulings.md). Part 2 is two pull requests, 2a and 2b ([plan](../plans/slice-8-loans.md)).

Consumers: users of `nex check` and its `--json` output; slices 9 to 11, which assume these rules hold; `--emit=interface` readers. Exclusions and rollback: as in the spec.

Invariants: a package that breaks no ownership rule stays clean; a caller's NX02xx diagnostics depend on a callee's signature and inferred origin, never otherwise on its body; diagnostics are deterministic.

## Added

| ID | Rule | Given / When / Then | Error case |
|---|---|---|---|
| S8-MOVE | A value is used only while it is available on every incoming path | Given `p` moved on one branch / When it is read after the join / Then NX0203 at the read | Reinitialized on that branch: clean |
| S8-OWN | No move of what the function does not own, and no partial move | Given a `read` `Buffer` parameter / When returned / Then NX0211 | A non-`Copy` field moved out, or a payload bound: NX0210 |
| S8-LOAN | An owner is not invalidated while a holder of its view is live | Given `let b = payload(p)?` / When `p.clear()` precedes a use of `b` / Then NX0201 with view start, access and last use | Length saved and `b` unused after: clean |
| S8-CALL | Arguments, indices, bounds and spreads protect their base | Given `data[replace(data, other)]` with `edit data` / Then NX0204 | `p[p.len - 1]` and `p[0] = p[1]`: clean |
| S8-MUT | Edit access needs a mutable place and is never regained through a shared view | Given `s: str` / When `fill(s[1..])` / Then NX0207 | `fill(w[1..])` on a `ViewMut`: clean; `let t = w[1..]`: NX0207 |
| S8-LIFE | A view does not outlive its owner and is stored only where allowed | Given a view of a local / When returned / Then NX0202 | A view field in a `pub` struct: NX0208 |
| S8-ORIGIN | A returned view has one declared or inferred origin, checked on every return path and exported | Given two eligible inputs and no `from` / Then NX0206 | A return of the other input than `from` names: NX0205 |
| S8-CROSS | Origins hold across modules and interfaces | Given a two-module package / When the caller clears the owner of a returned view / Then NX0201 | An implementation whose origin differs from its interface: NX0603 |
| S8-COUNT | Conservative rejections are counted by cause | Given the corpus / When checked / Then the programs rejected only by a conservative rule are counted by cause | A genuine conflict is not counted |

## Changed

- `nex check` can now report group NX02xx. A package that was clean may be rejected.
- A `T` without `Copy` is moved, not left open, in the graphs.
- A spread is allowed only of `Copy` elements (owner, 22 December 2026).
- The scaling test of nested loops uses `kMaxDepth - 3`, the deepest nest that parses, not the plan's `kMaxDepth - 2`.

- Pull request 2b reports NX0201, NX0202, NX0203 under a loan, NX0204 and NX0209 inside one function, and counts the rejections that only the whole-owner rule causes. In that pull request a call result carried no loan, so three corpus cases stayed pending. Part 3 ([slice-8-origins](slice-8-origins.md), [slice-8-call-loans](slice-8-call-loans.md)) added them. The design is in [ADR 0020](../decisions/0020-loan-checking.md) (proposed).

## Removed

None.

## Results, pull request 1

22 December 2026, `clang-cl-release` only, on the branch `slice-8-ownership` over `f6a8cab`.

- Build and `format-check`: passed.
- `clang-tidy` over the whole tree (`--target tidy -- -k 0`): the first run had about 48 findings in the new and changed files. They were fixed in code and tests, with no new `NOLINT`, and the last run had none.
- A review by probe programs then found that a move between two uses in a loop was reported on the wrong line. It was fixed with a test before the last run.
- `ctest -j 6`, slow tests included: 2504 tests, none failed, with `NexFrontendMeasure.WrapperPassesAPathWithSpaces` left out (agreed by the owner). It failed before this change: the PowerShell execution policy blocks `measure_frontend.ps1`. 8 tests that need symbolic links or non-regular files were skipped.
- Not run: `msvc-*`, `gcc-*` and the Debug presets.

## Results, pull request 2a

Branch `claude/slice-8-loans-31e29f`, `clang-cl-release` only, over `24a18c4`.

Last run, on the final tree:

- `cmake --build --target all format-check`: passed.
- `ctest -j 6`, slow tests included: 2557 tests, none failed, with `NexFrontendMeasure.WrapperPassesAPathWithSpaces` left out as in pull request 1. 8 tests that need symbolic links or non-regular files were skipped.
- `clang-tidy` over the whole tree (`--target tidy -- -k 0`): passed. The first run had findings in the new and changed files; they were fixed with no new `NOLINT`.
- While those findings were being fixed, part of `ownership/mutability.cpp` (not yet tracked) was deleted by mistake and rebuilt from the earlier edits. The final review read the file whole.
- The final review found that a `ViewMut` could be formed from a shared view held as an element of a `ViewMut`. It was fixed with a test before the last run.
- Not run: `msvc-*`, `gcc-*` and the Debug presets.

## Results, pull request 2b

Branch `claude/slice-8-part-2b`, `clang-cl-release` only, over `be4adf8`.

Last run, on the final tree:

- `cmake --build --target all format-check`: passed.
- `ctest -j 6`, slow tests included: 2626 tests, none failed, with `NexFrontendMeasure.WrapperPassesAPathWithSpaces` left out as in pull requests 1 and 2a. 8 tests that need symbolic links or non-regular files were skipped.
- `clang-tidy` over the whole tree (`--target tidy -- -k 0`): passed. The findings in the new and changed files were fixed with no new `NOLINT`.
- The final review found programs that were wrongly accepted: an element borrowed through a named view, a view stored through a `ViewMut`, and a read through a range of a `ViewMut`. All were fixed with tests, under the owner's rulings in ADR 0019, and rechecked.
- Known limits are listed in ADR 0020.
- Not run: `msvc-*`, `gcc-*` and the Debug presets.
