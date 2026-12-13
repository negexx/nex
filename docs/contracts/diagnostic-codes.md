# Diagnostic codes

Status: registry skeleton for slice 1. Codes are added when the conformance corpus needs them.

## Scheme

A code is `NX` followed by four digits, `NXppnn`. `pp` is the phase group from the table below. `nn` runs from 00 to 99 within the group. The number says which part of the language a diagnostic is about, not the order in which the compiler reports it.

A code is never reused. A retired code keeps its row, and its Meaning starts with `Retired:`.

## Groups

| Group | Part of the language |
|---|---|
| 00 | driver and source input |
| 01 | lexical and syntax |
| 02 | ownership and borrowing |
| 03 | names and modules |
| 04 | types |
| 05 | errors and results |
| 06 | generics and constraints |
| 07 | constants and compile-time |
| 08 | attributes and foreign layout |
| 09 | tests |

## Registry

One row per code, in code order. `corpus_lint` reads every row that starts with `| NXnnnn |` and reports a second row for the same code.

| Code | Group | Meaning | Defined in |
|---|---|---|---|
| NX0201 | 02 ownership and borrowing | Cannot mutate or invalidate an owner while a view of it is live | `docs/language/reference.md`, views and origins (section added in slice 1 step 3) |
