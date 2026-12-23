# Threads: quick reference

**Proposal for discussion. Nothing here is accepted or implemented.** It records the direction for [concurrency](../../Nex.md#concurrency-and-foreign-code), which Nex.md puts under Later. Details are left to the spec and plan. The code uses syntax that does not exist yet.

## Decided direction

| Shape | Calls | Borrowing | Join |
|---|---|---|---|
| Scoped | `thread.both`, `thread.for_parts`, `thread.for_each` | Closures may borrow | Before the call returns |
| Owned | `Thread.start` | The closure owns what it captures | `worker.join()` |

- A borrow never outlives the call that made it.
- A handle must be joined on every normal path. On `?` or `throw`, cleanup requests a stop, then joins. There is no detach and no kill.
- `Send` is derived from a type's fields. `@thread_bound` opts a type out. There is no `Sync`.
- Starting a thread can fail with `StartError`. It never traps. A trap inside a thread ends the process.
- If the work can fail, its result is a `Result`, so `worker.join()?` reads like the plain call.
- Cancellation is cooperative. A stop must wake every wait in the library.
- Plain OS threads: no scheduler, pool or background work.
- Safe code has no data races. Deadlocks remain possible.

```text
let worker = Thread.start([take jobs]() => {
    serve(jobs)
}, name: "decoder")?
worker.stop()
worker.join()?
```

## First release

`Thread<T>` with `start`, `join`, `stop`, `is_finished`; the module functions `stopping`, `sleep`, `parallelism` and the three scoped calls; `Mutex`, `Atomic`, `Channel` with separate sender and receiver, and `Shared`.

Later: once initialization, read/write lock, semaphore, barrier, thread-local storage, lock-free collections, waiting on several channels, a pool and weaker memory orderings. Never: condition variables (`with_lock_when` covers them), lock guards and hidden global pools. Hazard pointers stay out of the standard library.

## Configuration

Settings are optional named arguments of the one start function.

```text
static fn start<F: Send + fn() -> T>(
    take work: F,
    name: str = "",
    stack_bytes: usize = 0,            // 0 means the platform default
) -> Thread<T> throws(StartError)

Thread.start(work)?
Thread.start(work, name: "decoder")?
Thread.start(work, stack_bytes: 65536)?
```

**The owner cut named arguments** ([decision 30](../reviews/feature-audit.md#owner-decisions)), so the rules below and the calls above need a new ruling. They are left as proposed. The rules were:

1. A default is a constant, so leaving an argument out does no hidden work.
2. An optional argument is passed by name.
3. Required arguments stay positional.

Renaming a parameter breaks its callers. There is no builder and no options struct: both would hold a `str`, which a struct passed between functions may not do.

## Constraints on other features

- Closures, a way to write their types and a replacement for optional named arguments are prerequisites. Closures are the first thing to design once borrowing works (decision 38).
- A closure that runs once drops its captures when it returns, not at `join`. Otherwise a failed consumer keeps a channel open and its producer hangs.
- A capture by `edit` or `take` must be listed, so a move is never invisible.

## Open for the spec

- Exact signatures and callable type syntax.
- Typed errors from scoped closures (the proposal: `throws(E)`, reporting the lowest index).
- How `recv` tells a stop from a closed channel.
- Whether a `Thread` can be stored in a field or container. Storing it must not hide the join.
- Struct destructuring, `never` and `unsafe` blocks ([decision 18](../reviews/feature-audit.md#owner-decisions)), which the library needs and which are not designed or implemented. Its conditional loop is `for condition { }` (decision 3).
- The memory model text and the platform layer.
