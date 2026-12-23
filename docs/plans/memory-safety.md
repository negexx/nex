# Memory safety across ownership, allocation and concurrency

**Written 21 December 2026.** Only the [slice 8](#slice-8) section is adopted ([ADR 0017](../decisions/0017-slice-8-rulings.md)). The slice 9, slice 12 and concurrency sections are proposals. [Roadmap](../roadmap.md) · [Master plan](../specs/2026-12-12-nex-master-plan.md) · [Backlog](../backlog.md#slice-tracker)

The [Bun review](https://bun.com/blog/bun-in-rust) raises a question for every Nex operation. **When can the caller safely reuse the resource?** For ordinary code the checker can find the last use of a borrow. For a callback or native operation, the library must also establish when external access ends.

## Seven rules

1. Each independently owned resource has one owner.
2. Moving the resource transfers responsibility for cleanup.
3. A borrow stays within its owner's lifetime and can only preserve or reduce access.
4. A conflicting borrow blocks invalidation of the owner, including through aliases.
5. On ordinary exits, each initialized resource is cleaned up exactly once unless ownership passes on.
6. An asynchronous operation retains access until its underlying work finishes.
7. Transfer between workers requires every reachable dependency to allow it.

Use the existing `read`, `edit`, `take` and `from` vocabulary. Keep whole-owner checks initially. Record safe programs rejected by this approximation and the workaround each needs. Use that evidence before introducing finer-grained borrowing or lifetime syntax.

## Slice 8

**Baseline.** In the 21 December review, `nex check --json` at `7b0ecf5` returned success with no diagnostics for all 37 files expecting NX02xx. A type-error control reported NX0401. The two additional examples below produced control-flow graphs. Neither ran as native code. These results measure missing checks at that revision.

### Start with two regressions

Both are now rejected and are [conformance cases](../../tests/conformance/): [the first](../../tests/conformance/fail/index_replaces_base.nex) with NX0204, and [a form of the second](../../tests/conformance/fail/fill_part_of_str.nex) with NX0207. The first graph borrowed `data`, called `replace` with edit access, then read the length and element through the first borrow.

```nex
fn replace(edit data: Buffer<u8>, take other: Buffer<u8>) -> usize {
    data = other
    return 0
}

fn example(edit data: Buffer<u8>, take other: Buffer<u8>) -> u8 {
    return data[replace(data, other)]
}
```

The second graph borrowed a `str` for editing and constructed a `ViewMut<u8>`. The [existing rule](../language/reference.md#forming-a-viewmut) requires NX0207 at `s[1..]`.

```nex
fn fill(edit dst: ViewMut<u8>) {
    dst[0] = 1
}

fn example(s: str) {
    fill(s[1..])
}
```

**Decided.** The indexed-write conflict rules extend to reads and ranges, with NX0204 for an edit and NX0203 for a nested move, and a spread lends its source until the elements are copied ([ADR 0017](../decisions/0017-slice-8-rulings.md), [ADR 0019](../decisions/0019-loan-rulings.md), [evaluation order](../language/reference.md#evaluation-order)). The checks take one function at a time and follow a loan through the result of a call, and a view that a call may store, from the signature of the callee ([ADR 0023](../decisions/0023-call-loans.md), proposed).

### Check the full expression

1. Follow each borrow back to its owner through temporaries, fields, nested views, wrappers and returned origins. Preserve all possible roots at joins. Check loops to a fixed point, including moves on a prior iteration. Use the actual source access even when the expected parameter type requests stronger access.
2. Evaluate the base once. Hold read access through the index or both range bounds, checks and element copy. If the result is a view, carry the borrow into the result without a gap. Keep a spread borrowed until its elements have been copied. Preserve left-to-right evaluation and early failure.
3. End a borrow after its last reachable use. Keep the owner alive until transfer, replacement or scope exit. Apply the same checks to imported `from` summaries and through `Option`, `Result`, `?` and `match`.

| Reject | Accept |
|---|---|
| An edit or move of the base inside an index, either bound or a nested call, including through an alias | `data[index(data)]` when `index` only reads. Also compute a replacing index in a separate statement before reading the new buffer |
| A mutable view derived from `str`, a shared view or a read-only field, even through further slicing | Read a shared subview. Reborrow an exclusive view for successive calls, suspending conflicting parent access during each call |
| Growth, clear or replacement while a resulting view is still used | Save the length, finish using the view, then clear. Allow `p[0] = p[1]` with valid indices |
| Returning a local view hidden inside a result, or using a resource moved on a loop path | Return a view of the declared input and reuse independent scratch. Reinitialize a moved variable before reuse |

Run the full current NX02xx set plus both probes and the positive controls. Require the expected code and source location for each rejection, with borrow, conflict and last-use spans where relevant. Require every control to pass. Run independently of [bounds proof optimization](safety-and-effects.md#ownership-before-bounds-proofs).

## Slice 9

Use interpreter test resources with unique IDs. Write expected event sequences independently of lowering. Trace initialization, move, replacement, explicit close and cleanup. Compare traces for each path, then replay them in native debug and release builds as support lands.

For example, acquire A, then B, move B into the first argument of a call and fail while evaluating the second argument with `?`. The call never starts. Release B from the argument temporary, then A on function exit. A second release from B's old binding fails the test.

| Path | Expected events |
|---|---|
| Fallthrough, return, loop exit, `throw`, propagated `?` and handled failure | Release live owners leaving each scope once in reverse initialization order. Preserve owners in scopes that continue |
| Fail each field initializer and each argument in turn | Release only completed values, including earlier arguments already moved into temporaries. Skip later expressions and never release moved-from storage |
| Direct return, named return, discarded result, consuming close on either outcome | Transfer or discharge each obligation once. A failed acquisition produces no owner. A failed consuming close leaves no second close for the caller |
| Replace a local, field or indexed element | Evaluate the replacement before releasing the old value. On failure preserve the old value unless explicitly moved. Test self-replacement and reinitialization of an empty slot for duplicate release |

Check exact IDs and order even when totals match. Automatic cleanup is synchronous and cannot propagate an error. Give fallible or suspending shutdown an explicit operation. Exercise fatal traps separately without requiring cleanup.

## Slice 12

Keep the hosted proposal from `codex/heap-allocation-api`. Use `box(value)?` and `buffer()` for the default heap, `mem.box(value)?` and `mem.buffer()` for a selected provider. `unbox(owner)` transfers the payload and releases the box storage. Keep the one-word x64 box as a measurement target with private layout.

### Payloads and providers

- Check the entire payload type, including built-ins, fields, arrays, variants and generic arguments. Track visited types so recursive owners terminate. Accept owned `Box<String>`, `Box<Buffer<u8>>` and `Box<Option<Box<Node>>>` when the node holds only owned data. Reject `Box<View<u8>>`, `Box<ViewMut<u8>>`, `Box<Option<str>>` and `Buffer<Option<View<u8>>>`, even for a literal `str`. Use owned bytes or offsets for persistent data.
- A view into a boxed buffer borrows the box's root. Block growth, replacement, move, `unbox` and destruction until last use. Preserve access through the dereference. Exclude types with custom cleanup from `Copy`.
- Start with stable system, counting, debugging and failing providers. The provider must outlive every usable handle and outstanding allocation. Exclude stack contexts and reset of live storage. Require concurrent allocation, growth and release through handle copies on eligible workers. Exercise this with host threads before Nex worker support.

| Test | Required observation |
|---|---|
| Move a mixed-provider tree, grow a buffer, clone to another provider and release on a different worker | Each allocation stays with its original provider. The clone uses the requested provider. No silent fallback, wrong-provider release or duplicate release |
| Inject failure at every allocation in turn | Both box constructors and `try_push` consume and clean the failed input once. Failed growth preserves the old storage, capacity, length and elements. A failed `try_reserve` before `push_reserved` leaves the prospective input with the caller |
| Request excessive capacity, zero-sized values and over-aligned payloads | Reject overflow before wrap. Specify supported layouts and verify alignment, release and failure for each |
| Destroy a million-node standard linked chain on a small stack | Iterative teardown completes with each node released once. Record stack size and release order. Bounded destruction of arbitrary recursive user types remains open |

### Reentry and retention

Use a library harness with one move-only wrapper per foreign handle or registration. Keep raw construction private. Finish callback-capable conversions before borrowing storage and validating length and state. Before calling user code, publish consistent state and release any iterator it can invalidate. Afterwards look up the object again by ID and generation.

Force a callback to grow a table, remove an entry, reuse its slot and reenter close. Require no stale access, duplicate deregistration or callback after teardown. Drain active callbacks before releasing storage. Repeat success and failure cycles after warm-up. Check live allocations, registrations and handles against a declared baseline. Account for retained buffer capacity and bounded caches separately.

## Concurrency prototype

Keep `async fn`, single-operation `await` and the structured join `await {}` in `codex/concurrency`. The lane experiment checks names. The next tests must distinguish two names for one resource from two independent resources. Keep language adoption and explicit parallel execution for slice 16 evaluation.

1. **Check a join as one call.** Resolve actual arguments at the caller. For the same root, allow only `read` with `read` locally. Test both orders of every pair involving `edit` or `take`, including aliases and sibling fields. Accept independent roots. Guard foreign aliases that the checker cannot see.
2. **Suspend locally.** Keep the parent alive, the borrowed storage stable and the native operation record at a stable address. Block conflicting reuse, reset, close and relocation. Reject escaping borrows. Test reuse immediately after the final access ends.
3. **Join on every exit.** For the first trial, wait for all started branches and report the first failure in source order. Dispose of unreturned results and prepared inputs exactly once. Fail the second submission with the first still pending, then reverse completion order for two failing branches. A stuck sibling can delay the join indefinitely.
4. **Drain cancellation.** Stop new submissions and request cancellation. A timeout, close or cancellation acknowledgment alone cannot release a borrow. Wait for confirmation that native access has ended, then release once. Keep each slot reserved through drain. Check generations for late events. A generation check cannot stop an outstanding write.
5. **Transfer explicitly.** Require owned state and check all reachable payloads, handles and providers before worker submission. Reject a live borrow, a nested thread-affine handle and reuse after transfer. A successful transfer publishes a complete message through a synchronized queue. Shared reads across workers need separate thread-safety evidence.

Race completion against cancellation in both orders, including disconnect and late duplicate events. Run at least 1,000 seeded schedules. Assert no premature reuse, lost or duplicate results, double release or callbacks after teardown. Repeat the retention checks with pending operations and pinned bytes. Saturate the admission limit and verify backpressure. If drain cannot be proven, keep runtime-owned storage within a fixed budget or stop safely. Never return borrowed caller storage for reuse while native access is possible. Run the same cancellation tests on two executors before claiming runtime independence.

Defer scoped and resettable arenas, thread-local pools, shared ownership and disjoint edits until a measured workload justifies each extension.
