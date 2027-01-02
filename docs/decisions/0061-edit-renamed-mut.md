# 0061. The `edit` word is renamed `mut`

- Status: accepted (the owner, 2 January 2027). Numbered 0061 because 0059 and 0060 are taken by work not yet on `main`.
- Date: 2027-01-02
- Amends: [ADR 0003](0003-language-surface.md), [ADR 0021](0021-feature-audit-rulings.md), [ADR 0054](0054-call-site-edit.md), [ADR 0056](0056-match-payload-modes.md)

## Decision

`mut` replaces `edit` wherever `edit` marked exclusive access: the parameter mode `mut x: T`, the call marker `f(mut x)`, the receiver `mut fn`, and `match mut x`. `edit` is an ordinary name and is not accepted in those places. `mut` is a contextual word, as `edit` was, so it is still a name elsewhere.

The element borrow that ADR 0021 decided and no compiler implements yet is written `let p = mut items[i]`, not `let edit p = items[i]`. That moves the word from the binding to the initializer.

`var` and `take` are unchanged. This is the rename that the proposed ADR 0060 lists; nothing else in that record is accepted by this one.

## Reasons

`mut` matches `ViewMut<T>` and `PtrMut<T>`, and the change is cheapest before slice 13 adds more Nex source.

## Consequences

- Source that wrote `edit` as a mode no longer parses. There is no compatibility form and no special diagnostic.
- `--emit` output and diagnostic messages print `mut`.
- Earlier records, plans and specs keep the word `edit`, as history.
