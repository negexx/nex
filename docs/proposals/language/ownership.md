# Ownership and cleanup

**Status:** `drop { }` accepted, not built; the rest proposed · **Rating:** not rated · **Decided:** the `drop { }` block, which always runs exactly once ([ADR 0021](../../decisions/0021-feature-audit-rulings.md), rulings 17 and 40). Nothing here binds the project unless an accepted decision record says so.

## What it is

Resource management and destructors: ownership determines who must release a resource. This note describes the existing contract and recommends answers to open design questions. On 23 December 2026 the owner adopted the `drop { }` block ([decision 17](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)); [ADR 0021](../../decisions/0021-feature-audit-rulings.md) (accepted) records it, a reference change and checker work are still needed, and nothing is implemented. It has since ruled that `drop` always runs, exactly once for every value ([decision 40](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). The other recommendations remain proposals. This note was written against `origin/main` at `7b0ecf5`.

## Nex

```nex
import std.fs.{File, IoError}

fn process(source: File, edit destination: File) throws(IoError) {
    // Stand-in for a fallible operation on two borrowed files.
}

fn run() throws(IoError) {
    let source = File.open("records.bin")?
    var destination = File.open("report.bin")?
    process(source, edit destination)?
    destination.close()?
}
```

## Rust

```rust
use std::fs::File;
use std::io;

fn process(_source: &File, _destination: &mut File) -> io::Result<()> {
    Ok(())  // stand-in for a fallible operation on two borrowed files
}

fn run() -> io::Result<()> {
    let source = File::open("records.bin")?;
    let mut destination = File::open("report.bin")?;
    process(&source, &mut destination)?;
    destination.sync_all()  // there is no close that reports its error
}
```

## C++23

```cpp
#include <fstream>

void process(std::ifstream&, std::ifstream&) {}  // stand-in

bool run() {
    std::ifstream source{"records.bin"};
    std::ifstream destination{"report.bin"};
    if (!source || !destination) return false;
    process(source, destination);
    destination.close();           // a failure only sets a flag
    return !destination.fail();
}
```

## Design

### The decision in one example

**Recommendation.** Let ownership determine who must release a resource. Run cleanup automatically on ordinary exits. Expose a consuming operation such as `close()?` or `finish()?` when success matters to the caller. Keep the two paths consistent even if finishing fails.

The [Nex example](#nex) illustrates lifetimes only. It assumes an existing destination and does no actual writing. The source needs fallback release. The destination also has a completion result the caller wants to observe.

| What happens | Who still owns a resource | Expected outcome |
|---|---|---|
| Opening the source fails | Nobody | Propagate the open error. Run no file cleanup. |
| Opening the destination fails | The caller owns the source | Release the source and propagate the second open error. |
| Processing fails | The caller owns both files | Release destination, then source. Preserve the processing error. |
| Closing the destination fails | The close operation consumed the destination. The caller still owns the source. | Release the source and propagate the close error. Never retry through the old binding. |
| Everything succeeds | The caller owns only the source | Release the source and return success. |

This table describes the [existing file contract](../../language/reference.md#consuming-methods-and-close). If a program must report errors from **both** closes even after processing fails, it must explicitly collect those results before returning. A sequence of `?` expressions stops at the first propagated failure. Automatic cleanup cannot express an application's preferred policy for multiple failures.

### What is already settled

The [overview](../../../Nex.md#mutation-cleanup-and-failure), [cleanup rules](../../language/reference.md#cleanup-order) and [ownership reference](../../language/reference.md#ownership-and-access-modes) give the following baseline.

- A successfully initialized value has one current owner responsible for cleanup. A move transfers that responsibility. A shared read or exclusive edit leaves it with the original owner. Ending a borrow at its last use permits reuse of the owner. Observable destruction stays at its specified point.
- On normal scope exit, early return, `throw` or a failed `?`, clean the innermost scope first. Clean initialized bindings in reverse initialization order. Consumed parameters that still hold values follow the locals in reverse parameter order. A moved-out binding has nothing left to clean.
- Clean remaining temporary owners at the end of their statement in reverse creation order. On early exit from the statement, clean completed temporaries before the enclosing bindings. Transfer an outgoing return value or error to the caller without also cleaning it locally.
- Evaluate arguments and initializers left to right. If a later expression fails, clean completed parts only. A `take` argument has already moved at its evaluation point. If the callee never starts, the caller's argument temporary carries the cleanup duty.
- A [failing consuming call](../../language/reference.md#take-arguments-of-failing-calls) does not give ownership back. A failed `try_push(file)` consumes the file even when the buffer did not grow. If a caller needs to retry, reserve first or use an API that explicitly returns the owner on failure.
- A [fatal trap](../../language/reference.md#traps-and-runtime-failure) carries no cleanup guarantee. A destructor cannot be the only mechanism protecting a durable transaction against abrupt termination.

#### Evidence in the current compiler

[Slice 7](../../decisions/0015-control-flow-form.md) records moves, scope boundaries and error paths. In the [counter example](../../../tests/conformance/pass/counter_main.nex#L23), `nex check --emit=cfg` shows a move from `file` into a temporary before the consuming close. An `end-scope file` marker is reachable on the failed-open path as well as after close. Neither path owns a file at that marker. Calling a destructor at every scope marker would be wrong on both.

The [roadmap](../../roadmap.md#slice-sequence) places ownership validation in slice 8, executable cleanup and the reference interpreter in slice 9, and user-defined resources in slice 12. The examples below describe expected behavior. No runtime destructor was exercised.

### Proposed user-defined cleanup

**Adopted (decision 17):** automatic field cleanup plus one optional compiler-invoked hook. Most structs need no hook. A struct containing two files already owns two resources. A special hook is useful for releasing an external registration, restoring a device state or ending a transaction.

#### Example of a guard

The following is a sketch. A `drop { ... }` block inside a struct is the hook. It has no name, parameters, result or `throws`, so there is nothing to call or export. Inside it, `self` is implicit and may be edited. `drop` would be a contextual word, special only where a struct member starts, like `take` in `take fn`. The registration service supplies the operations shown. Construction must be controlled so users cannot fabricate a second owner for the same registration.

```text
struct Registration {
    id: u64,
    active: bool,

    drop {
        if active {
            active = false
            unregister_best_effort(id)
        }
    }

    take fn close() throws(RegistrationError) {
        active = false
        unregister_checked(id)?
    }
}
```

The example assumes the service consumes the registration token even on error. If a failed operation leaves a usable resource that should be retried, give that operation an `edit` receiver or explicitly return ownership. A resource-specific contract must establish which case applies. A boolean in this sketch records the external protocol. It imposes no extra field on ordinary Nex owners.

| Question | Proposed answer |
|---|---|
| How does a type opt in? | One `drop { ... }` block in the owning struct. A method named `release`, `drop` or `close` has no special effect. |
| What may the block do with `self`? | It has exclusive access to an intact owner while fields still exist, as an `edit fn` does. It cannot consume, replace or publish `self`, or move out a field that the compiler will later destroy. A consuming hook could cause recursive cleanup of its own receiver. |
| Can the caller invoke the hook? | No. It has no name, so it cannot be called or referred to. Explicit completion goes through a normal consuming method. |
| Can a resource be `Copy`? | Disallow `Copy` on a type with a hook or any field that requires cleanup. Duplication of an external resource requires an explicit operation with its own failure contract. |
| Can single fields be moved out? | No. A type with `drop` cannot have fields moved out or be `Copy`. |
| Can the hook fail or suspend? | It cannot propagate typed failure or suspend. Keep potentially fallible completion explicit. A non-throwing signature alone does not prove that the hook cannot trap, allocate or block. |
| Can a hook be inherited or attached externally? | Start with the defining type only. Keep the cleanup contract visible to other modules, including for generic instances. |

**`drop` always runs, exactly once for every value (decision 40).** A consuming `close()` that releases the resource itself marks it released, as the sketch does, and `drop` checks that. No word switches `drop` off. Calling `take fn close()` moves the owner into the method. The callee still owns `self` on return or propagation unless it transferred it again. The hook may therefore run inside the callee. The sketch marks the resource released before calling the consuming primitive. Both success and failure leave the hook with nothing to release. Suppressing all cleanup because a method happens to be named `close` would leak unrelated owned fields.

For a real file wrapper, prefer a private resource token or another representation that cannot duplicate ownership. The hook can leave ordinary fields to compiler cleanup. It should never close a child and also leave the same live child for automatic release.

### Proposed destruction order inside a value

Nex specifies the order of local cleanup. Complete aggregates need a separate rule because named field initializers can appear in different orders at different construction sites.

| State | Recommended behavior |
|---|---|
| Fully initialized struct | Run its custom hook first, then clean owned fields in reverse **declaration** order. A type has one predictable teardown order regardless of how its literal was written. |
| Partially initialized struct | Skip its hook. Clean only completed fields in reverse **actual initialization** order, including defaults that completed. |
| Enum, `Option` or `Result` | Clean only the active payload that is still owned. A payload moved out by propagation has no second cleanup. |
| Array or buffer | Destroy initialized elements from the last live index down to zero. Release the backing allocation afterwards using its original provider. Spare capacity contains no live elements. |
| Proposed `Box<T>` | Destroy the owned value before releasing its allocation. A move of the box transfers both duties. An extracting operation that moves out the value releases only the storage. |
| Borrowed view | Release no backing storage. Its owner is responsible for destruction. |

For a struct declaring fields `a, b, c` and initializing them as `b, a, c`, failure during `c` cleans `a` then `b`. A successful construction eventually runs the hook followed by `c`, `b`, `a`. This distinction keeps construction failure predictable without storing each object's initialization history.

#### Replacement and early release

For `slot = File.open(path)?`, compute the replacement while the old value is still held. If opening fails, the assignment makes no change. Propagating the error still cleans up the old value when its scope exits. On success, clean the old value before storing the new one. Reinitializing a moved slot skips old-value cleanup. Prefer preserving the binding's original position in scope cleanup order after reassignment.

Use a nested scope for a temporary resource when the surrounding syntax permits it. The draft also allows [explicit discard](../../language/reference.md#discarded-results). For a non-`Copy` local, `_ = owner` transfers it to a temporary for cleanup at statement end. `_ = file.close()` calls the consuming operation and deliberately ignores its result. `file.close()?` reports failure. Keep these choices distinct in examples and diagnostics.

### Should Nex add defer?

**Recommendation.** Leave `defer` and `errdefer` out of the first design. A file returned to its caller, moved into a collection or consumed by a method already takes its cleanup obligation along. Scheduling another close at acquisition makes each later transfer harder to reason about.

The strongest case for an explicit deferred action is a one-off rollback, such as deleting a temporary output unless publishing succeeds. Try an owning guard with a consuming `commit()?` first. Keep rollback armed until the operation has actually committed, including on failure if the contract leaves ownership with the guard. Decide separately how to report a rollback failure when it matters. Reconsider a block-scoped deferred action if ordinary code repeatedly needs a new guard type just to express a local action. Specify capture timing, cancellation on move, ordering relative to owners and the interaction with errors before choosing syntax.

### Effects and cancellation

- **Effects.** Include hooks, nested fields, failed construction and replacement in the proposed [effect checks](../../plans/safety-and-effects.md#checked-guarantees). A function promising `@no_alloc` cannot hide an allocation in cleanup. A hook that traps can prevent later cleanup and invalidate `@no_trap`. A normal return may block if a destructor blocks. Document that cost.
- **Async proposal.** Keep implicit cleanup synchronous. A cancellation request alone does not end a task's lifetime. If an outstanding operation can still touch a borrowed buffer, retain it until completion or confirmed cancellation ends access. Then clean remaining task-owned values once. A race between completion and cancellation must have one owner responsible for release.
- **Asynchronous completion.** A protocol that needs to flush, await shutdown or join workers should expose an explicit operation. A fallback can release local resources only when no pending operation still uses them. Do not promise successful delivery or durable writes on cancellation.
- **Allocator lifetime.** Keep a provider alive through final element destruction and deallocation. Reclaiming a whole arena does not by itself close files, release locks or unregister callbacks. A scoped arena needs a rule for such owners before admitting them.

## Compared

| Model | What it offers | Implication for Nex |
|---|---|---|
| [Rust destructors](https://doc.rust-lang.org/reference/destructors.html) and [Drop](https://doc.rust-lang.org/std/ops/trait.Drop.html) | The compiler invokes a mutable hook and then recursively destroys fields. Local variables drop in reverse declaration order, struct fields in declaration order. Direct calls to the hook are forbidden. | Make cleanup follow ownership. Keep the hook inaccessible to ordinary callers. Document field order separately. |
| [C++ RAII](https://eel.is/c++draft/class.dtor) and [partial construction](https://eel.is/c++draft/except.ctor) | The destructor body runs before member destruction. Completed subobjects are unwound in reverse construction order when construction fails. | Let an aggregate own its fields automatically. Only fully constructed objects receive their own hook. |
| [Zig defer](https://ziglang.org/documentation/master/#defer) and [errdefer](https://ziglang.org/documentation/master/#errdefer) | A block can schedule cleanup and distinguish an error exit from an ordinary exit. | Error-only rollback is valuable. A resource owner already handles routine release. Consider explicit rollback guards for work that spans several operations. |
| [Go defer](https://go.dev/ref/spec#Defer_statements) | A call and its arguments are saved for execution at function exit, in reverse registration order. | In a long loop, function-wide deferral can keep every file open. Make iteration-local owners expire on each iteration. |

## Open

Replacement and argument temporaries on failure are already settled in the [cleanup rules](../../language/reference.md#cleanup-order). What remains before cleanup lowering is to accept the order inside a value, now written there as a draft rule. The custom hook is spelled `drop { }` (decision 17).

## Delivery

### Review cases

Use resource identities and an ordered event log to distinguish a leak from a double release. These are review scenarios for future executable validation.

| Scenario | Decisive observation |
|---|---|
| First or second acquisition fails | No hook on a failed acquisition. Earlier owners are released once. |
| A later call argument propagates an error | The callee never starts. Earlier transferred arguments are cleaned by the caller's temporaries. |
| An owner moves on one continuing branch only | The original place gets cleanup only on the path still holding it. |
| Explicit close fails | The error reaches the caller. Neither the old binding nor the consumed receiver repeats the external close. |
| A loop opens a file each iteration | The previous iteration's file is released before the next iteration starts. |
| Element construction or buffer growth fails | No uninitialized element is read. The live prefix and incoming owner follow their individual failure contracts. |
| A hook and two owned fields log events | The hook sees live fields. The field releases follow the documented order. |
| An async operation finishes during cancellation | The last external access precedes release. No path releases twice. |
