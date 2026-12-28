# Nex library design priorities

**Proposal · Release undecided.** These priorities describe what to design first. Names are provisional. The [reference appendix](reference.md#described-signatures) lists the signatures assumed by existing examples. The [Motorwatch proposal](motorwatch-proposal.md) shows how the additions fit together.

## 1. Make one frame safe and easy to read

Start with the operations needed to read a frame, report a peak and optionally retain a copy. The decoder must work with only `core`. Archiving adds `alloc`. Printing and accessing files add `std`.

| Area | API to design | Decision that matters |
|---|---|---|
| Borrowed storage | `View<T>`, `ViewMut<T>`, `len`, `get(i)`, `prefix(n)`, slicing | A checked prefix returns an optional view into the same storage. A zero-length prefix succeeds. An oversized request returns absence. Indexing and slicing keep their existing bounds checks |
| Absence | `Option<T>`, `is_some()`, `is_none()`, `unwrap_or(value)`, `ok_or(error)` | Preserve a real zero. Define whether a call reads or consumes the payload. Ordinary arguments are eager, including an unused fallback |
| Failure | `Result<T, E>`, `is_ok()`, `is_err()`, typed propagation and error conversion | A caller must handle, propagate or explicitly discard a result. Decide how to translate one error type into another while transferring a successful owner exactly once |
| Comparison | `Copy`, `Ordered`, `min`, `max`, `clamp` | Start with totally ordered values. Decide on invalid clamp bounds, ties and ordering of missing values. Require an explicit policy for floats with NaNs |
| Growth | `Allocator`, `AllocError`, `Buffer<T>`, `len`, `capacity`, `try_reserve`, `push_reserved`, `try_push`, `try_extend`, `clear`, `try_clone` | Specify allocator lifetime, capacity overflow, ownership on failure and which calls invalidate views. A failed bulk append must preserve existing contents |
| Testing | `expect.equal`, `expect.error`, `expect.approx`, byte comparisons, compile-fail cases, a failing allocator | Verify values, pointer identity, failed growth, exactly-once cleanup and invalidation diagnostics independently |

### The first three new operations

The following are API sketches. They use the reference's method notation. The initial limits on payloads deliberately avoid copying owners.

```text
View<T>
    fn prefix(n: usize) -> Option<View<T>> from self

Option<T> where T is Copy
    fn ok_or<E>(take error: E) -> T throws(E)

Buffer<T> where T is Copy
    edit fn try_extend(values: View<T>) throws(AllocError)
```

**Borrow preservation.** When `T` is a view, the successful result of `ok_or` must retain the origin of the wrapped view. In `input[1..].prefix(n).ok_or(error)?`, the result borrows `input`, even though the intermediate option is temporary. Test returning it across modules and rejecting an edit to the underlying buffer before its last use. If the checker cannot express this, resolve the origin rule before committing to the API.

**Ownership.** The first form of `ok_or` can read a copyable payload. It takes the supplied error and drops it on success. A later consuming form for owned payloads needs a separate transfer rule. Error types still cannot contain views. A lazy error factory can wait for callable support.

**Bulk append.** Check the additional capacity before any write. Reject aliasing the destination through a live source view. A successful append stores exactly the requested elements and never takes ownership of the source. Initial support for `Copy` elements excludes implicit cloning of files or nested buffers.

### Separate language decisions

- **Local type inference.** Let a later `View<u8>` parameter constrain the earlier array literal. Reject conflicting uses and values outside the inferred type.
- **Direct iteration.** `for x in items` is decided ([decision 3](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)). Evaluate the collection expression once. Start with shared reads of copyable elements from arrays, views and buffers. Preserve indexed ranges for paired output.
- **Early exit from catch.** Permit a handler to throw a mapped error. A successful call must bypass that handler, including when it returns an owner.
- **Ordering options.** The short peak update requires `.none < .some(0)`. This affects every ordered option. If that convention is rejected, retain an explicit match or provide a dedicated maximum over present readings.
- **Destructuring.** A future `split_first()` must return the head and borrowed tail together. Decide tuple patterns and returned origins first. The checked-prefix decoder works without either.

## 2. Read and write real data

Move from the embedded packet to a recording that can arrive a few bytes at a time. This exercises APIs that a single in-memory example can hide.

| Area | Proposed surface | First test |
|---|---|---|
| Binary data and numbers | Checked and wrapping arithmetic, narrowing conversions, little-endian and big-endian reads and writes, integer parsing | A two-byte field split between reads, a value beyond the destination width and a short output |
| Text | Borrowed `str`, `bytes()`, checked UTF-8 conversion, owned `String`, `try_append`, `trim`, `find`, `split` | Invalid UTF-8 and a slice ending inside a multibyte character. Distinguish borrowed results from owned copies |
| Formatting | `format_into`, numeric formatting, writer output, owned formatting with an allocator | Exact fit, one byte short, invalid format arguments and a failing writer. Define partial output on failure |
| Bounded storage | Fixed arrays, a fixed-capacity buffer, `try_push`, `pop`, `clear`, `copy_from`, `fill` | Zero capacity, the last slot and overflow without allocation. Destroy only initialized elements |
| Streams | `Reader`, `Writer`, `read`, `read_exact`, `write`, `write_all`, `flush` | Short reads, partial writes, end of stream, zero progress and a failing flush |
| Files and paths | Borrowed and owned platform paths, `File.open`, `create`, `seek`, `close`, `IoError` | Open failure, nonportable path data and a failed consuming close. Never close a handle twice |
| Hosted programs | Arguments, standard input, output and error, process status, environment, `Duration` and monotonic `Instant` | Replay a file selected by the user, report a typed failure and measure elapsed time with an injected clock |
| C boundary | Pointer plus length, validated view construction, scalar status mapping and generated headers | Null with zero length, invalid arguments, no retained pointers and output untouched on failure |

For Motorwatch, a short read is different from a malformed frame. Preserve the incomplete tail until more bytes arrive. At end of stream, report a truncated final frame. A complete frame has at most 256 bytes including the header. A decoder can process a stream one frame at a time with bounded storage.

## 3. Expand when a second workload needs it

| Need | Candidates | Design dependency |
|---|---|---|
| Reports for many motors | Equality, hashing, maps, sets, queues, sorting and binary search | Key ownership, fallible insertion, removal, iteration order and invalidated views |
| Reusable transformations | `map`, `filter`, `fold`, `zip`, `enumerate`, `find`, `collect(alloc)`, `map_error` | Callable capture modes, borrowed results, side-effect order and explicit allocation |
| Structured recordings | Encoders, decoders, CSV and JSON packages | Build on byte views, UTF-8, numeric conversion, streams and useful errors |
| Networked devices | Sockets, timeouts, cancellation and scoped workers | Blocking contracts, transfer safety, cancellation cleanup and synchronization |
| High-volume processing | Vectorized operations and parallel batches | Establish equivalent scalar behavior and measure actual bottlenecks first |

Keep the [three library layers](../../Nex.md#library-layers) independently usable. For each public operation record who owns the result, what storage it borrows, whether it can allocate or block, what changes on failure and what invalidates outstanding views.
