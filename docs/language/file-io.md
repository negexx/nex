# Files and byte streams: quick reference

**Proposal for discussion. Nothing here is accepted or implemented.** It records the direction for file and basic I/O. Details are left to the spec and plan. The code uses syntax that does not all exist yet.

## Decided direction

- **One `File` type.** The mode is an ordinary value, so it can be chosen while the program runs.
- `File.open(path)` reads. Every other use names a mode. Emptying a file is always written as `.truncate`.
- `write` writes all of its input. `write_some` may write less and returns the count.
- `File` has no hidden buffer. `BufReader` and `BufWriter` are visible wrappers.
- `close` consumes the file even when it fails, and is never retried. It does not mean the data is on disk. `sync` does.
- Dropping a `File` closes it and ignores the error, through its `drop { }` block ([decision 17](../reviews/feature-audit.md#owner-decisions)). A `BufWriter` must be finished on every normal path, because it holds unwritten bytes. A written `File` that is dropped unclosed on a successful path is an error ([decision 34](../reviews/feature-audit.md#owner-decisions)); read-only use, early exits and a file that is returned, passed on or stored are not reported, and `_ = file.close()` ignores the failure on purpose.
- Functions that work on a name, not on an open file, live in `fs`.

```text
enum OpenMode { read, update, update_or_new, new, append, truncate }

var input = File.open(path)?
var log = File.open(path, mode: .append)?

var out = BufWriter.new(File.open(temp, mode: .truncate)?)?
out.write(data)?
var file = out.finish()?          // leaving this out is a compile error
file.sync()?
file.close()?
fs.rename(temp, path, replace: true)?

fs.replace(path, data)?           // the same atomic replacement, in one call
```

**Conflict to resolve.** The owner cut named arguments ([decision 30](../reviews/feature-audit.md#owner-decisions)), and this API uses them (`mode: .append`, `replace: true`). The spelling needs a new ruling; the code below is unchanged.

## API of the first release

```text
File         static fn open(path: str, mode: OpenMode = .read) -> File throws(IoError)
             edit fn read(edit dst: ViewMut<u8>) -> usize throws(IoError)
             fn read_at(edit dst: ViewMut<u8>, offset: u64) -> usize throws(IoError)
             edit fn write(src: View<u8>) throws(IoError)
             edit fn write_some(src: View<u8>) -> usize throws(IoError)
             fn size() -> u64 throws(IoError)
             fn position() -> u64
             edit fn seek(to: u64) throws(IoError)
             edit fn set_size(size: u64) throws(IoError)
             edit fn sync() throws(IoError)
             take fn close() throws(IoError)

fs           read(path: str, limit: usize) -> Buffer<u8> throws(IoError)
             read_text(path: str, limit: usize) -> String throws(IoError)
             replace(path: str, data: View<u8>) throws(IoError)
             rename(from: str, to: str, replace: bool = false) throws(IoError)
             remove(path: str) throws(IoError)

interface Reader { edit fn read(edit dst: ViewMut<u8>) -> usize throws(IoError) }
interface Writer { edit fn write(src: View<u8>) throws(IoError) }
```

`File`, `BufReader` and `BufWriter` implement the matching interfaces. `write_at` waits until it is needed.

## Rules

- **Reading.** For a non-empty buffer, `0` means end of file. A short read is normal. An empty buffer returns `0` and says nothing about the end.
- **Returned counts are checked.** A user-written `Reader` that reports more bytes than the buffer holds is stopped before the count is used.
- **Failed writes.** After an error, part of the input may have been written. It is never retried as a whole.
- **Position.** `File` keeps its own position and gives the system an explicit offset, so `read_at` never moves it. Append mode uses the system's append instead. Pipes and terminals are separate `Reader` and `Writer` types.
- **Whole-file reads take a limit,** enforced on the bytes actually read.
- **Atomic replacement.** `replace` writes a temporary file beside the target, syncs and renames it. A failure after the rename must be reported as "visible but perhaps not durable". Permissions, symlinks and Windows behaviour after power loss are open.
- **Wrong direction.** Writing to a file opened for reading returns an `IoError` from the operating system.
- **Errors** are copyable, hold no borrowed data, and convert with an explicit `catch`.

## Costs

`File` is one handle and a position. Raw reads and writes add no allocation and no copy. The buffered wrappers allocate one buffer, 8 KiB by default.

## Later

- **Contracts.** `@requires(mode != .read)` on `write`, with `@ensures` on `open`, would reject at compile time what the compiler can prove wrong, and accept what it cannot tell. This needs no special logic for `File`, but generic `Writer` code loses the fact. The [catalogue](features.md) lists contracts as Later and describes behaviour at run time, so the two must be reconciled.
- `Path` for names that are not valid text, directories and metadata, standard streams, line reading, locks, vectored and direct I/O, memory mapping and async.

## Needed first

Optional named arguments (cut by decision 30, see above), moving the file out so `finish` can return it (decision 13 allows that only if the wrapper has no `drop` block), the must-finish rule, `for` loops (decision 3), a private boundary to the operating system, and a copyable enum with a payload if `IoError` is to keep the platform code.

## Testing

Inject short reads, interrupted calls, partial writes, zero progress and failed flush, sync and close. Check that each file is released exactly once on every path. Use the Motorwatch recording as the first workload: split it at every point, and measure system calls, copies and allocations against direct native code on Windows and Linux.

## Open

- Whether `IoError` keeps the platform's error code.
- How a failed `finish` hands back what was not written.
- How `File` marks itself released in `close`, so that `drop` does not close it again (decision 40 gives zeroing the handle as an example).
- Whether a thread stop can interrupt a blocked pipe or terminal read.
