# 0054. `edit` at a call argument, the interim form

- Status: accepted by the owner on 31 December 2026 ("accept"), with the recommended answer to every open question. Implemented: every row; amended by [ADR 0060](0060-language-surface-and-ownership-simplification.md) (`edit` becomes `mut`)
- Date: 2026-12-31
- Amends: nothing in [ADR 0018](0018-move-checking.md), [0024](0024-cleanup-plan.md), [0025](0025-ir-form-and-interpreter.md) or [0028](0028-native-code.md)
- Follows: [ADR 0021](0021-feature-audit-rulings.md) (ruling 1 and its clarification), [ADR 0036](0036-replace-through-exclusive-access.md), the [slice 12 spec](../specs/2026-12-30-slice-12-resources.md)

## Context

Ruling 1 writes `edit` at the call where an argument is lent for change. The approved spec takes a first part of it: `edit` may be written, is rejected where the parameter is not `edit`, and is required only by `replace` ([ADR 0055](0055-field-moves-and-replace.md)). Today a call holds plain expressions (`compiler/frontend/detail/parser_expressions.hpp:270-297`), so `f(edit x)` is NX0102. `edit` is not a keyword (`compiler/frontend/detail/lexer_words.hpp:24-64`).

## Decision

### Syntax

```text
args = arg { "," arg } [ "," ]
arg  = [ "edit" ] expr
```

| # | Question | Ruling | Rejected |
|---|---|---|---|
| 1 | When is `edit` the marker? | At the start of an argument, when the next token is a name or `self` (ruling 1). `edit(x)`, `edit[0]`, `edit.f` and a lone `edit` keep it as a name | A keyword, which breaks programs that use the name |
| 2 | Parentheses | `f(edit (x))` calls a function named `edit`. A marked place is written without them | A longer lookahead |
| 3 | What it covers | The whole argument: `edit a.b[0]` marks `a.b[0]` | |
| 4 | Where it is stored | A flag on the argument in the call. No new expression node | A wrapper node, which every reader of expressions would have to look through |

### Checking

| # | Question | Ruling |
|---|---|---|
| 5 | Parameter is `edit` | Accepted, marked or not. This includes an argument that forms a `ViewMut` |
| 6 | Parameter is `read` or `take` | A marked argument is rejected at the argument |
| 7 | No parameter with a mode | Rejected in the same way: case constructors, conversions, `print`, `assert`, `expect.equal` and `expect.error` |
| 8 | Receivers | Never marked. `(edit x).f()` is NX0102 |
| 9 | `replace` | An unmarked first argument is rejected at that argument |
| 10 | Other rules | Unchanged. The place must be mutable (NX0207) and the access exclusive (NX0201, NX0204, NX0209) |
| 11 | Stage | Type check, once the callee is known. Nothing is said about markers when the callee is unknown or the number of arguments is wrong (NX0401) |
| 12 | Code | **NX0212**, "an `edit` marker is wrong or missing". See question 1 |

Messages: "`x` is not lent for change here: parameter `src` of `append` is `read`", and "write `edit` before the place that `replace` changes".

### Effects

- The marker changes no meaning. The flow graph, IR, interpreter and native code are the same with and without it.
- It adds no cleanup and no exit. `?`, `return`, leaving arms and traps in an argument behave as today.
- The checked interface does not change: a marker is in a body or a default, never in a signature.

## Reasons

- The reader sees what a call may change, and no existing program breaks.
- One rule covers user functions, methods and built-ins, since each already has parameter modes (`compiler/analysis/calls.cpp:543-586`).

## Consequences

- `Call.args` changes its element type, so its readers change: names, types, handling and flow lowering. The digest of a tree changes.
- `compiler/analysis/flow/lower_values.cpp` changes only where it reads the arguments. That file is in the slice 7 refactor, so this lands after it.
- Requiring the marker everywhere stays a change of its own. The corpus is not rewritten here.
- Contracts: the NX0212 row, the counts of group 02 codes, and the runner and stage lists. Reference: call sites, the argument grammar, contextual words.

## Open questions

The owner accepted every recommendation on 31 December 2026.

1. **Which code?** Recommended: a new NX0212. NX0401 is about types, and NX0207 is about places that cannot change. Neither describes a wrong word at the call. *Accept NX0212?*
2. **Is `edit` accepted before an `edit` argument that is a temporary?** Recommended: the marker is accepted and the argument stays NX0207, as today. *Accept?*

## Acceptance tests

```nex
fn fill(edit dst: Vec<u8>, src: View<u8>) { }

fn run(edit out: Vec<u8>, src: View<u8>) {
    fill(edit out, src)     // accepted
    fill(out, src)          // accepted, until all of ruling 1
}
```

| Case | Result |
|---|---|
| `fill(edit out, edit src)` | NX0212 at the second argument |
| `edit` on a `take` parameter, `Option.some`, `u32(..)`, `print`, `assert`, `expect.equal` | NX0212 |
| `edit self` to an `edit` parameter in an `edit fn` | Accepted |
| `fill(edit a, src)` with `let a` | NX0207 |
| A function, a local and a field named `edit` in argument position | Accepted, unchanged |
| `f(edit 1)` | NX0102 |
| `--emit=cfg` and `--emit=ir` of one program with and without markers | The same but for source positions |
