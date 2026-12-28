---
title: Threads and synchronization
module: Files and threads
status: later
summary: Plain OS threads in scoped and owned shapes, with mutexes, atomics, channels and shared ownership.
order: 30
---
The direction is plain OS threads in two shapes. Scoped calls run work and finish before they return, so closures may borrow. Owned threads are started with `Thread.start`, own what they capture and are joined by handle.

Nothing here exists. `Nex.md` puts concurrency under Later, and the reference says to begin with single-threaded safe code. The code uses syntax that does not exist, closures included. Signatures other than `Thread.start` are not written. Entries below say when a signature is unknown.

## Shapes

| Shape | Calls | Borrowing | Join |
|---|---|---|---|
| Scoped | `thread.both`, `thread.for_parts`, `thread.for_each` | Closures may borrow | Before the call returns |
| Owned | `Thread.start` | The closure owns what it captures | `worker.join()` |

## Guarantees

- A borrow never outlives the call that made it.
- A handle must be joined on every normal path. On `?` or `throw`, cleanup requests a stop and then joins. There is no detach and no kill.
- A trap inside a thread ends the process.
- Safe code has no data races. Deadlocks remain possible.
- Cancellation is cooperative, and a stop must wake every wait in the library.
- Plain OS threads: no scheduler, pool or background work.

## A contradiction to settle

The threads proposal says cleanup joins a thread on `?` or `throw`. ADR 0021 (accepted), ruling 47, cuts "waiting for a thread in its destructor". The ADR binds, so how an unjoined handle behaves on an early exit is not settled.

## Send and thread bound

`Send` is derived from a type's fields: a type can cross to another thread when its parts can. `@thread_bound` opts a type out. There is no `Sync`. A unique owner can still contain a handle tied to its thread.

## Captures

A closure that runs once drops its captures when it returns, not at `join`. Otherwise a failed consumer keeps a channel open and its producer hangs. A capture by `edit` or `take` must be listed, so a move is never invisible.

## Left out and open

Later: once initialization, read/write lock, semaphore, barrier, thread-local storage, lock-free collections, waiting on several channels, a pool and weaker memory orderings. Never: condition variables, which `with_lock_when` covers, lock guards and hidden global pools. Hazard pointers stay out of the standard library. Open: the exact signatures and callable type syntax, typed errors from scoped closures (proposed: `throws(E)`, reporting the lowest index), how `recv` tells a stop from a closed channel, whether a `Thread` can be stored in a field or container, and the memory model text.

## Thread.start {status=later group="Owned threads"}
```sig
static fn start<F: Send + fn() -> T>(take work: F, name: str = "", stack_bytes: usize = 0) -> Thread<T> throws(StartError)
```
Starts an OS thread that runs `work` and returns a handle to it.

The closure owns what it captures. The optional settings are named arguments with constant defaults, so leaving one out does no hidden work. There is no builder and no options struct. Starting can fail, and it never traps.

### Parameters
- `work`: a `Send` closure taking no arguments and returning `T`. It is moved in.
- `name`: the thread name, by name. Default empty.
- `stack_bytes`: stack size in bytes, by name. `0` means the platform default.

### Returns
A `Thread<T>` handle that must be joined on every normal path.

### Errors
`StartError`.

### Cost
Creates an OS thread. Captures move into it. No pool is used.

### Example
```nex
fn run(take jobs: Receiver<Job>) throws(StartError) {
    let worker = Thread.start([take jobs]() => {
        serve(jobs)
    }, name: "decoder")?
    worker.stop()
    worker.join()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `thread::Builder::new().name(n).stack_size(s).spawn(f)` | `std::jthread t{f}` | C++ has no standard name or stack size setting, and throws if it cannot start |

## Thread.join {status=later group="Owned threads"}
```sig
join() -> T
```
Waits for the thread to finish and gives its result.

A handle must be joined on every normal path. If the work can fail, `T` is a `Result`, so `worker.join()?` reads like a plain call. The receiver mode and any error of `join` itself are not written; joining is expected to consume the handle, but the proposal does not say.

### Returns
The value the closure returned.

### Cost
Blocks the caller until the thread ends.

### Example
```nex
fn total() -> u64 throws(StartError) {
    let worker = Thread.start(() => sum())?
    return worker.join()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `handle.join()` returns `Err` on a panic | `std::jthread::join` returns nothing | In Nex a trap ends the process, so join reports no panic |

## Thread.stop {status=later group="Owned threads"}
```sig
stop()
```
Asks the thread to stop, without forcing it.

Cancellation is cooperative. The thread checks [`thread.stopping`](#thread-stopping), and a stop must wake every wait in the library. There is no kill. Call `join` afterwards.

### Returns
Nothing.

### Cost
Sets a request and wakes waits.

### Example
```nex
fn shutdown(worker: Thread<void>) {
    worker.stop()
    worker.join()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| No standard stop request | `jthread::request_stop` | C++ wakes only waits that take the stop token |

## Thread.is_finished {status=later group="Owned threads"}
```sig
is_finished() -> bool
```
Reports whether the thread has finished, without waiting.

It does not replace `join`, which is still required. The receiver mode is not written.

### Returns
`true` once the thread is done.

### Cost
A check with no blocking.

### Example
```nex
fn poll(worker: Thread<void>) -> bool {
    return worker.is_finished()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `JoinHandle::is_finished` | No direct equivalent | C++ users keep their own flag |

## thread.stopping {status=later group="Module functions"}
```sig
thread.stopping() -> bool
```
Tells the current thread whether a stop has been requested.

The signature is not written; the name and purpose are what the proposal gives.

### Returns
Expected to be `true` after `stop`.

### Cost
Not specified.

### Example
```nex
fn serve_loop() {
    for !thread.stopping() {
        step()
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| An `AtomicBool` you pass yourself | `std::stop_token::stop_requested` | C++ passes the token to the function. Nex asks the current thread |

## thread.sleep {status=later group="Module functions"}
```sig
thread.sleep(duration)
```
Pauses the current thread for a time span.

The parameter type is not written; [`Duration`](duration.md) is the obvious candidate. Since a stop must wake every wait in the library, a stop should end a sleep early, but the proposal does not say how that is reported.

### Parameters
- The time to sleep.

### Returns
Nothing is specified.

### Cost
Blocks the thread.

### Example
```nex
fn back_off() {
    thread.sleep(Duration.milliseconds(50))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::thread::sleep` | `std::this_thread::sleep_for` | Neither wakes early on a stop request |

## thread.parallelism {status=later group="Module functions"}
```sig
thread.parallelism() -> usize
```
Reports how much parallel work the machine can run.

The result type, what it counts and how it fails are not specified.

### Returns
A thread count.

### Cost
Not specified.

### Example
```nex
fn workers() -> usize {
    return thread.parallelism()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `thread::available_parallelism` | `std::thread::hardware_concurrency` | Rust can fail. C++ may return 0 |

## thread.both {status=later group="Scoped calls"}
```sig
thread.both(first, second)
```
Runs two closures in parallel and returns after both have finished.

The closures may borrow local data, because neither can outlive the call. The signature, the result and how errors come back are not written.

### Parameters
- Two closures.

### Returns
Not specified.

### Cost
At least one extra thread; the proposal has no pool.

### Example
```nex
fn halves(left: View<u8>, right: View<u8>) {
    thread.both(() => scan(left), () => scan(right))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::thread::scope` with two spawns | Two `std::jthread`s in a block | C++ does not check the borrows |

## thread.for_parts {status=later group="Scoped calls"}
```sig
thread.for_parts(data, work)
```
Splits data into parts and runs a closure on each in parallel before returning.

The split rule, the number of parts, the signature and the error form are not written. The proposal suggests that typed errors report the lowest index.

### Parameters
- The data and the closure. Exact types are not specified.

### Returns
Not specified.

### Cost
Threads are used and joined inside the call.

### Example
```nex
fn zero_all(edit data: ViewMut<u8>) {
    thread.for_parts(edit data, (edit part) => fill(edit part, 0))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `chunks_mut` inside `thread::scope` | `std::for_each` with `std::execution::par` over ranges | Rust checks the disjoint borrows. C++ does not |

## thread.for_each {status=later group="Scoped calls"}
```sig
thread.for_each(items, work)
```
Runs a closure for each item in parallel and returns when all are done.

The signature, the degree of parallelism and error reporting are not written. It has no hidden global pool.

### Parameters
- The items and the closure.

### Returns
Not specified.

### Cost
Work runs on threads that finish inside the call.

### Example
```nex
fn process(edit items: ViewMut<u32>) {
    thread.for_each(edit items, (edit item) => bump(edit item))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| No standard parallel iterator; the `rayon` crate adds one | `std::for_each(std::execution::par, ...)` | The C++ library picks the threads. Nex keeps no hidden pool |

## Mutex {status=later group="Synchronization"}
```sig
struct Mutex<T>
```
A lock around a value, part of the first release.

Access is through `with_lock`, not a guard object, since lock guards are ruled out. The constructor and exact signatures are not written. The type parameter shown is an assumption of the usual design; the proposal names only `Mutex`.

### Cost
Locking blocks. Cost is not specified.

### Example
```nex
fn add(counter: Mutex<u32>) {
    counter.with_lock((edit value) => value += 1)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::sync::Mutex<T>` with a guard | `std::mutex` with `std::lock_guard` | Nex has no guard object. C++ does not tie the mutex to its data |

## Mutex.with_lock {status=later group="Synchronization"}
```sig
with_lock(work)
```
Runs a closure while holding the lock and releases it afterwards.

ADR 0021 keeps `with_lock` in the design. It needs closures, which are delayed until borrowing works (ruling 38).

### Parameters
- A closure that gets access to the protected value.

### Returns
Not specified.

### Cost
One lock and unlock.

### Example
```nex
fn push_job(queue: Mutex<Buffer<u32>>, id: u32) {
    queue.with_lock((edit jobs) => {
        _ = jobs.try_push(id)
    })
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `let g = m.lock().unwrap();` | `std::scoped_lock lock(m);` | Both release at scope end; Nex releases when the closure returns |

## Mutex.with_lock_when {status=later group="Synchronization"}
```sig
with_lock_when(condition, work)
```
Waits until a condition holds and then runs a closure under the lock.

It replaces condition variables, which are ruled out. The signature, the wake rule and the effect of a stop are not written; a stop must wake every library wait.

### Parameters
- The condition and the work closure.

### Returns
Not specified.

### Cost
May block.

### Example
```nex
fn take_one(queue: Mutex<Buffer<u32>>) {
    queue.with_lock_when((q) => q.len > 0, (edit q) => drain(edit q))
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Condvar::wait_while` | `std::condition_variable::wait(lock, pred)` | Both need a separate condition variable object |

## Atomic {status=later group="Synchronization"}
```sig
struct Atomic<T>
```
A value that threads can change without a lock, part of the first release.

Operations, the types allowed and the memory orderings are not written. Weaker orderings are delayed. The type parameter is an assumption.

### Cost
Not specified.

### Example
```nex
struct Stats {
    hits: Atomic<u64>
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `AtomicU64` and friends | `std::atomic<T>` | Both let you choose an ordering |

## Channel {status=later group="Channels"}
```sig
Channel
```
A queue for moving values between threads, with separate sender and receiver ends.

The constructor, capacity, whether sends block and the send operation are not written. Values move from one thread to the other.

### Cost
Not specified.

### Example
The receiver is what a thread usually takes.

```nex
fn worker_start(take jobs: Receiver<Job>) throws(StartError) {
    let w = Thread.start([take jobs]() => serve(jobs))?
    w.join()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::sync::mpsc::channel` | No standard channel | Rust allows many senders and one receiver |

## Receiver.recv {status=later group="Channels"}
```sig
recv()
```
Receives the next value from a channel.

How it tells a stop from a closed channel is open. A stop must wake it. Its signature is not written.

### Returns
Not specified.

### Cost
May block.

### Example
```nex
fn serve(take jobs: Receiver<Job>) {
    for {
        let job = jobs.recv() catch {
            break
        }
        run_job(job)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Receiver::recv` returns `Err` when all senders are gone | No standard channel | Nex has not chosen how to report the end |

## Shared {status=later group="Synchronization"}
```sig
struct Shared<T>
```
Shared ownership of a value between threads, part of the first release.

The API is not written. `Nex.md` puts explicit shared ownership under Later: it costs reference traffic, can form cycles and needs synchronization. The type parameter is an assumption.

### Cost
Reference counting traffic is the stated cost of shared ownership.

### Example
```nex
struct Server {
    config: Shared<Config>
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Arc<T>` | `std::shared_ptr<T>` | `shared_ptr` does not protect the pointee from races |

## StartError {status=later group="Errors"}
```sig
StartError
```
The error returned when a thread cannot be started.

Its cases are not written. Starting a thread never traps.

### Returns
Not a function.

### Example
```nex
fn launch() {
    match Thread.start(() => work(), stack_bytes: 65536) {
        .ok(worker) => worker.join(),
        .err(_)     => print("no thread"),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `io::Error` from `Builder::spawn` | `std::system_error` | `thread::spawn` panics instead of returning it |
