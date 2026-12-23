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
