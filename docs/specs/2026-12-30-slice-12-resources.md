# Slice 12: resources and collections

**Status** · Approved by the owner on 30 December 2026, with the recommended answers to the open questions ("Approve as recommended", after the coordinating session relayed "ok u can update slice 12 and tell it to start"). No push or pull request. Mode: critical. Baseline: `origin/main` at fe8f3a3 (PR #41). Revised after an independent design review, and again for [ADR 0048](../decisions/0048-vec-operation-names.md).

## Goal

A Nex program can create a growable `Vec`, grow it through a stored allocator, give its own struct a cleanup block, and take owned values out of fields, payloads and borrowed places, with `nex check` and `nex build`, without leaks or double cleanup.

## Why

[Slice 12](2026-12-12-nex-master-plan.md#12-core-and-alloc-libraries-resources-and-buffers-stage-3) is the next roadmap slice. Today no source program can construct a `Buffer`, `nex build` refuses it, and a resource type cannot run its own cleanup.

## Where the code is today

- `Buffer<T>` has `len`, `get`, `clear`, `try_reserve`, `push_reserved` and `try_push`. It has no constructor. Checking and lowering accept it, and the native backend refuses it (NX1002).
- There is no `Allocator`, `try_clone` or generic prelude function, and the built-in member table cannot express a generic static function.
- `match edit`, `match take`, `drop { }` and call-site `edit` are not parsed. A binding of a payload that is not `Copy` always moves it (NX0210). A field move is always NX0210. Move and cleanup state hold one value for each local.

## API

**Decided** means an accepted ADR fixes it. **Exists** means the compiler and the [stubs](../reference.md#appendix-stub-declarations-the-corpus-assumes) have it, and the stubs are provisional. **Proposed** binds nothing until the owner approves this spec.

### Slice 12 would add

| Signature or form | Status |
|---|---|
| `Vec<T>`, the new name of `Buffer<T>`, with no alias | Decided (ADR 0034) |
| `Allocator`: `Copy`, opaque, stored in the value | Decided (ADR 0034) |
| `static fn Allocator.heap() -> Allocator` | Proposed. Read as returning the runtime's provider, so Nex makes none |
| `static fn Vec.new() -> Vec<T>`, the same as `new_in(Allocator.heap())` | Proposed |
| `static fn Vec.new_in(mem: Allocator) -> Vec<T>` | Proposed |
| `fn allocator() -> Allocator` | Decided (ADR 0034) |
| `fn clone(mem: Allocator) -> Vec<T> throws(AllocError)`, for `Copy` `T` only | Name decided (ADR 0048, was `try_clone`). Signature proposed. The `Copy` limit narrows ruling 37: no `Vec<Vec<u8>>`, array or struct elements yet |
| `edit fn insert(i: usize, take value: T) throws(AllocError)` | Decided (ADR 0048) |
| `edit fn remove(i: usize) -> T` | Decided (ADR 0048) |
| `edit fn extend(values: View<T>) throws(AllocError)`, `T` is `Copy` | Name decided (ADR 0048). Signature proposed, from the [design](../proposals/api/collections/vec.md). Asked for by the owner |
| `edit fn pop() -> Option<T>` | Proposed, from the design. Asked for by the owner |
| `fn replace<T>(edit place: T, take fresh: T) -> T`, `T` holds no view | Decided (ADR 0036) |
| Three rules on signatures for allocators, [below](#allocators-in-signatures) | Decided (ADR 0049) |
| `edit` written at a call argument | Decided (ruling 1). The interim form below is proposed |
| `drop { }` in a struct | Decided (rulings 17 and 40, ADR 0042) |
| `match x`, `match edit x`, `match take x` | Decided (ruling 12) |

### Already there, renamed only

| Signature | Status |
|---|---|
| `len: usize` | Exists |
| `fn get(i: usize) -> Option<T>`, `Copy` `T` | Exists |
| `edit fn clear()` | Exists |
| `edit fn reserve(additional: usize) throws(AllocError)` | Exists as `try_reserve`. New name decided (ADR 0048) |
| `edit fn push_reserved(take value: T)` | Exists. Named by the master plan |
| `edit fn push(take value: T) throws(AllocError)` | Exists as `try_push`. New name decided (ADR 0048) |
| Indexing, ranges and conversion to `View<T>` and `ViewMut<T>` | Exists |
| `static fn File.open(path: str) -> File throws(IoError)` | Exists |
| `take fn File.close() throws(IoError)` | Exists |

### Not added unless the owner asks

Section 12 also asks for swap, fixed-capacity overflow, `str` conversion and numeric formatting into bounded storage. None has a decided signature.

| Proposed signature | Recommendation |
|---|---|
| `static fn str.from_utf8(bytes: View<u8>) -> str throws(Utf8Error)`, from `bytes` | Later. It adds `Utf8Error` and a static method on `str` |
| `format_into(edit dst: ViewMut<u8>, f"...") -> Option<str> from dst` | Later. It needs `f"..."` literals and `Show`, which [formatting](../proposals/api/text/formatting.md) says are not approved until measured |
| `swap` | Later. ADR 0036 leaves it a proposal |
| `Vec`: `capacity`, `copy_of`, `extend_reserved`, `reserve_exact`, `truncate` | Later. ADR 0048 fixes the names of `copy_of` and `reserve_exact` only |
| Fixed-capacity containers | Later. Only the trap of a full `push_reserved` is tested |
| `File` read, write and seek; `String` members | Later. No new file or text signature |

If these wait, the `core` formatting item and the swap, conversion and formatting item of section 12 stay open. They need a spec of their own.

## Behaviour

### Rename

Its own commit, with no behaviour change except the new spelling in messages and printed IR. `Buffer` becomes `Vec`, `try_reserve` becomes `reserve` and `try_push` becomes `push`, with no alias, `Nex.md` included. The old names stay only in `docs/decisions/`, `docs/specs/`, `docs/plans/`, `docs/changes/` and `docs/reviews/`.

### `Vec` and the allocator

- The element type of `new` comes from the expected type or through `?`. A bare `var v = Vec.new()` is NX0405.
- `reserve` leaves the vector unchanged on failure, and returns `AllocError` before any size arithmetic wraps. `push` consumes its value also when it fails. `push_reserved` traps when full.
- `insert` and `remove` behave as ADR 0048 says: they keep the order, `insert` traps when `i > len` before it allocates and consumes `value` also on `AllocError`, and `remove` traps when `i >= len` and never allocates. Both need exclusive access. For loans, `insert` can store a view as `push` can, and the result of `remove` has the origin of the elements.
- `extend` reserves `values.len` once, then copies in order. On `AllocError` the vector is unchanged, with no partial append. The source is not consumed, and `b.extend(b[..])` is rejected because the source still borrows `b`. For loans it can store a view as `push` can.
- `pop` moves the last element into `.some` in constant time, keeps the capacity and never allocates. It is `.none` on an empty vector. A popped element that is not `Copy` can be taken out of the `Option` only with the payload modes of step 5. Until then it can be discarded, which releases it once.
- The vector stores a private pointer to a provider descriptor. Growth and release use the vector's own provider.
- The growth schedule is private, and the same in the interpreter and the native code, so the same allocation points exist in both. An element of size zero needs no provider call.
- The native runtime uses Win32 directly ([ADR 0029](../decisions/0029-native-runtime.md)).

### Allocators in signatures

Three rules of ADR 0049 (accepted; `docs/decisions/0049-scoped-allocators-tied-owners.md`, not yet on this branch). They read signatures only, with no flow analysis. They let a later rule, that ties owners to scoped providers, break less code.

A result *holds an owner* if it is a `Vec`, or a struct, enum, array, `Option` or `Result` with an allocator inside.

1. `from` is accepted on a result that holds an owner.
2. With such a result, two `Allocator` parameters with none named in `from` is NX0206. With exactly one, the result is from it without saying so.
3. `Allocator` is not a type argument, except of `Option` and `Result`, and this holds inside a `Copy` type too (NX0602). So there is no `Vec<Allocator>`.

The body is not checked against the clause. The tie rule, `Arena` and a `TestAllocator` written in Nex are not in this slice.

### `replace`

A built-in, lowered for each concrete `T`, so it works in `nex build` although user generics do not. A program that declares its own `replace` keeps its meaning.

### Call-site `edit` (interim)

`edit` may be written on any argument. It is rejected where the parameter is not `edit`, and required only by `replace` until ruling 1 is implemented as its own change.

### Field moves (ruling 13)

| Form | Result |
|---|---|
| `let a = x.f`, `x` an owned local or `take` parameter with no `drop` | Accepted. `f` is moved. The rest of `x` is cleaned as usual |
| `x.f = fresh` or `x = fresh` after that, `x` a `var` | Accepted. Only what `x` still holds is cleaned first |
| `f` moved on one continuing branch | Moved after the merge. Cleanup is decided by a flag for the field |
| `self.f` in a `take fn`, the type with no `drop` | Accepted |
| `match take x.f` | A move of the field |
| `x.a.b`, a field of a temporary such as `make().f`, a borrowed struct, an element, a type with `drop` | Rejected |

### Payload modes (ruling 12)

- `match x` lends `x` for reading while a payload binding or a view from it is live. `match edit x` lends it exclusively. Moving, assigning or replacing `x` in that time is rejected as any conflict with a loan is. Moving out of a lent binding is rejected.
- `match take x` consumes `x`. A payload that no binding takes, under `_` or an unnamed part of a nested pattern, is cleaned on entry to the arm, from the last to the first.
- `Copy` payloads are copied. A temporary scrutinee gives the values themselves.

### `drop`

- As ADR 0042 says. In addition, proposed here: inside `drop`, `self` as a whole is not lent for `edit`, and no `edit fn` or `take fn` is called on it. Without this, the block could assign to `self` through a call, and the hook would run again on the same value.
- A constant of a type with cleanup stays unsupported by `nex build`, as today.

### Failure tests

Counting and failing providers are test code, not Nex API. The interpreter supplies its own. The native harness builds two provider descriptors in C++ and passes them to internal functions of the test program through the private calling convention, not through `@export(C)`. Each release is checked by provider, size and alignment.

## Non-goals

`@must_finish` and the rest of ADR 0042, closures, `Unique<T>` (ADR 0047), ADRs 0038, 0039, 0041 and 0044, all of ruling 1, user-defined providers and arenas, the rest of ADR 0049 (the tie rule, `Arena`, `TestAllocator`, `from` on an `edit` parameter), `@derive(Copy)`, `for x in items`, `break`, `continue`, generic user code in `nex build`, and any benchmark claim.

## Constraints

- The frontend stays independent of LLVM.
- The slice 7 refactor has uncommitted changes in `compiler/analysis/flow/` (`lower_control.cpp`, `lower_values.cpp`, `lowering.hpp`, `verify.cpp` among them) on a branch that is not merged. Call-site `edit`, payload modes, field moves and `drop` edit the same files.
- Three other sessions change the checker and the corpus at the same time.
- Builds and tests use at most 3 jobs. No push or pull request without a yes.

## Order

Each step is a change of its own with its own plan, review and tests. Steps 2 to 6 each start with the ADR that amends the records they change ([0018](../decisions/0018-move-checking.md), [0024](../decisions/0024-cleanup-plan.md), [0025](../decisions/0025-ir-form-and-interpreter.md), [0028](../decisions/0028-native-code.md)) and assigns the diagnostic codes, for the owner to accept.

1. Rename `Buffer` to `Vec`, `try_reserve` to `reserve` and `try_push` to `push`, in the checked interface too.
2. Generic built-in statics, then `Allocator`, the three signature rules, `Vec`, `insert`, `remove`, `extend` and `pop` through the checker, IR, interpreter, native backend and runtime, with allocation-failure tests and the `payload` and `inspect` programs of `Nex.md`.
3. Call-site `edit`.
4. Field moves, then `replace`.
5. Payload modes.
6. The `drop` block.

Steps 1 and 2 do not wait. Steps 3 to 6 start after slice 7 is merged.

The items under "Not added" are scheduled in the library slices of the roadmap (17 text and formatting; 20 `swap`, fixed capacity and the other `Vec` calls; 21 arenas and the tie rule). That roadmap text is not yet committed.

## Assumptions

None of these is the owner's decision.

- Steps 3 to 6 wait for slice 7, to avoid editing the same files twice.
- The rename goes first and is mechanical, so other sessions can apply it again after a conflict.

## Risks

| Risk | Handling |
|---|---|
| Double release or leak in growth, `insert`, `remove`, `extend`, `pop`, partial construction, `replace`, `match take` or `drop` | Interpreter and native tests that fail each allocation point in turn and count every release |
| A move that the checker accepts and lowering cleans twice | The same event drives moves and cleanup. A test for every accepted form in both |
| A hook in a value that owns nothing is missed without being seen | Hook tests observe an effect of the block itself |
| Per-field move state costs checker time and memory | Measure against the slice 8 bounds. No claim without the measurement |
| Merge conflicts with slice 7 and the other sessions | The order above |
| A provider call in a loop stops vectorization | Kept to growth and release. Not measured in this slice |

## Test seams

`nex check` through the conformance corpus, `nex check --emit=cfg` and `--emit=ir`, the test interpreter, and `nex build` with the native tests.

## Acceptance criteria

- [ ] `Buffer`, `try_reserve` and `try_push` appear only in the five historical directories and ADR 0048, and no test outcome changes but its expected spelling.
- [ ] `Vec.new`, `new_in`, `allocator` and `clone` work in `nex check` and `nex build` as written, and a bare `Vec.new()` is NX0405.
- [ ] Failing each allocation point in turn leaves no leak and no double release, in the interpreter and in a native test.
- [ ] With two providers, a vector assigned over one of the other, a clone and a nested vector each release through their own provider.
- [ ] Corpus cases show each signature rule: an accepted `from` on an owner result, NX0206 for two unnamed `Allocator` parameters, an accepted single one, and NX0602 for `Vec<Allocator>`, with `Option<Allocator>` accepted.
- [ ] `reserve` beyond addressable capacity returns `AllocError` before any wrap.
- [ ] `insert` and `remove` work at the first, a middle and the last index, keep the order, trap out of range, and release each owned element exactly once, also when `insert` fails to grow. A live view of the vector rejects both.
- [ ] `extend` appends a view in order, allocates at most once, leaves the vector unchanged when that fails, and rejects a source that borrows the vector. A non-`Copy` element type is rejected.
- [ ] `pop` returns the elements last first and `.none` when empty, makes no provider call, and each popped owner is released exactly once. A live view of the vector rejects it.
- [ ] Every row of the field-move table has a corpus case, and each accepted row a test that counts cleanup.
- [ ] `match edit` changes a payload, `match take` cleans each payload once, bound or not, and a change of a lent scrutinee is rejected.
- [ ] `replace` works in check and build on a local, an `edit` parameter, a field, an element and an `Option` slot, and drops nothing itself.
- [ ] A `drop` block runs exactly once for each fully built value on every normal path, never for a partly built one, and before the fields. Lending `self` for `edit` in it is rejected.
- [ ] `payload` and `inspect` pass `nex check` and `nex build` against `Vec`.
- [ ] The full suite and `format-check` pass, `tidy` runs once, and the reference, contracts and architecture match.

## Questions settled at approval

Each was approved as recommended.

1. **API.** Approve the two tables of signatures, and leave the items under "Not added" for a later spec? Recommended: yes.
2. **New rules.** Approve what this spec adds where the records are silent: the field-move table, the payload-mode rules, the limit on `self` inside `drop`, and `clone` for `Copy` elements only? Recommended: yes.
3. **Call-site `edit`.** Approve the interim form? Recommended: yes. The alternative is all of ruling 1 now, which edits every corpus case that passes a mutable argument and collides with the other sessions.

Correction of 30 December 2026: under "allocators in signatures", two or more `Allocator` parameters are NX0206 only when the signature writes no `from` at all ([ADR 0050](../decisions/0050-vec-and-allocator-lowering.md)).
