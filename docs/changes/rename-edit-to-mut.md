# rename-edit-to-mut

Mode: critical. Status: plan approved by the user on 2 January 2027. Record of the rule: [ADR 0061](../decisions/0061-edit-renamed-mut.md).

## Changed

| ID | Given / When / Then | Error case |
|---|---|---|
| mut | Given a parameter, a call argument, an `fn` receiver or a `match` head written with `mut`, when checked or built, then it behaves as `edit` did before. | A `mut` argument of a parameter that is neither `mut` nor required by `replace` gets the diagnostic that `edit` got. |
| edit | Given `edit` in any of those four places, then the program is rejected with an ordinary parse or name error. There is no special hint. | `let edit = 1` and other uses of `edit` as a name stay accepted. |
| same | Given the corpus and test suites, then only the spelling, columns and recorded digests of expected outcomes differ. | A digest that moves for another reason stops the change. |

## Unchanged

- `mut` is a contextual word, as `edit` was: `let mut = 1` still names a binding.
- `var` and `take`. Nothing else of the proposed ADR 0060 is accepted.
- Plain English "edit" that means a change, such as the Reference section "Edit exclusivity".
- `let p = mut items[i]` and `let mut` borrows stay unimplemented. `let edit p` is NX0102 today.

Consumers: Nex source, `--emit` output that prints a mode, and diagnostic messages. Rollback: revert the commit.
