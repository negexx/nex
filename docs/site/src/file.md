---
title: File and IoError
module: Files and threads
status: partly
summary: One owned handle for reading and writing a file, and the error its operations return.
order: 10
---
`File` is one owned handle and a position. It is not `Copy`, and it has cleanup. One type serves reading and writing, and the open mode is an ordinary value that can be chosen while the program runs. `File` has no hidden buffer: [`BufReader` and `BufWriter`](fs.md) are visible wrappers.

Import both names with `import std.fs.{File, IoError}`. They are not in the prelude.

`nex check` knows two members today: `File.open(path)` and `close`. Everything else on this page, including the `mode` argument, is proposed. `nex build` also compiles code that uses `File` for Windows x86-64. The build of this page only checks its examples and does not run them. Acceptance by `nex check` establishes the types, moves and error handling, not what the file system does.

## Ownership and closing

`close` consumes the file whether it succeeds or fails, and is never retried. A second `close`, or any use after `close`, is NX0203. A file that is not closed is cleaned up when its scope ends, and that fallback cannot report a failure. Today no diagnostic is required for a missing `close`.

ADR 0021 (ruling 34, decided and not implemented) makes one case an error: a function writes to a `File` it owns and lets it go on a successful path without `close()`. Read-only use, early exits by `?` or `throw`, and a file that is returned, passed on or stored are not reported. `_ = file.close()` ignores the failure on purpose.

Closing does not mean the data is on disk. [`sync`](#sync) does.

## Cleanup order

Bindings are cleaned up in the reverse of their initialization order, also on `return`, `throw` and a failing `?`. A moved file is not cleaned up at its old place. If a second `open` fails, the first file is cleaned up before the error is returned. A fatal trap carries no promise of cleanup.

## IoError

`IoError` is the single error type of these operations. In the reference's stub declarations it is a payload-free enum, so it is `Copy` and holds no borrowed data. The reference names no case, and code matches it with `_`. Whether it will keep the platform's error code is open. To convert it into your own error, give your enum a `from` case that holds it, or use `catch` with a block that throws.

`?` needs identical error types or a `from` case. A function that declares `throws(DecodeError)` cannot use `?` on an `IoError` (NX0502) unless `DecodeError` has a case such as `io(from IoError)`.

## Rules for reading and writing

These are proposed.

- For a non-empty buffer, a read of `0` means end of file. A short read is normal. An empty buffer returns `0` and says nothing about the end.
- After a failed write, part of the input may have been written. It is never retried as a whole.
- Writing to a file opened for reading returns an `IoError` from the operating system, not a compile error.
- `File` keeps its own position and gives the system an explicit offset. Append mode uses the system's append instead.
- Pipes and terminals are separate `Reader` and `Writer` types, not `File`.

## Costs

A `File` is one handle and a position. Raw reads and writes add no allocation and no copy. The buffered wrappers allocate one buffer, 8 KiB by default, and none of this has been measured.

## Not planned yet

Later: contracts such as `@requires(mode != .read)` on `write`, `Path` for names that are not valid text, directories and metadata, standard streams, line reading, locks, vectored and direct I/O, memory mapping and async. `write_at` waits until it is needed. How `File` marks itself released inside `close` so that `drop` does not close it again, and whether a thread stop can interrupt a blocked terminal or pipe read, are open.

## File.open {status=checks group="Opening"}
```sig
static fn open(path: str, mode: OpenMode = .read) -> File throws(IoError)
```
Opens the file at `path` and returns an owned `File`.

Today `nex check` accepts only `File.open(path)`, which reads. The `mode` argument is proposed (ADR 0021, ruling 46 decides named optional arguments, not yet built). `open` is a `static fn`, so `file.open(path)` is rejected. It can be called from any function, with no passed-in capability (ruling 47). If it fails, no file exists and nothing needs closing.

### Parameters
- `path`: the file name as text. Names that are not valid text are not covered yet.
- `mode`: passed by name, as `mode: .append`. Defaults to `.read`.

### Returns
An owned `File`. It is not `Copy`.

### Errors
`IoError` when the system cannot open the file.

### Cost
One handle and a position. The path is borrowed for the call, and opening allocates no buffer.

### Example
```nex check
import std.fs.{File, IoError}

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
}
```

A `static fn` cannot be called through a value.

```nex fails=NX0301
import std.fs.{File, IoError}

fn reopen(file: File) throws(IoError) {
    let other = file.open("x.bin")?
}
```

The proposed mode form:

```nex
fn log_line(path: str) throws(IoError) {
    var log = File.open(path, mode: .append)?
    log.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `File::open(path)`, `OpenOptions` for other modes | `std::fopen`, `std::ifstream`, `std::fstream` | Nex has one function and a mode value |

## OpenMode.read {status=proposed group="OpenMode"}
```sig
OpenMode.read
```
Opens an existing file for reading, and is the default of `File.open`.

A write on a file opened this way returns an `IoError` from the operating system. What happens when the file is missing is not specified beyond that `open` can fail.

### Example
```nex
fn peek(path: str) throws(IoError) {
    let file = File.open(path, mode: .read)?    // same as File.open(path)
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `OpenOptions::new().read(true)` | `std::ios::in`, `"rb"` | Same intent |

## OpenMode.update {status=proposed group="OpenMode"}
```sig
OpenMode.update
```
One of the six open modes; the proposal lists its name and defines nothing further.

The name pairs with `update_or_new`. Whether it allows reading as well as writing, and what happens when the file is missing, are not specified.

### Example
```nex
fn patch(path: str) throws(IoError) {
    var file = File.open(path, mode: .update)?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `OpenOptions::new().read(true).write(true)` | `"r+b"` | These are the nearest, not a stated equivalence |

## OpenMode.update_or_new {status=proposed group="OpenMode"}
```sig
OpenMode.update_or_new
```
One of the six open modes; its name says it updates a file or creates one, and no rule beyond the name is written.

Whether it keeps existing contents and whether it allows reading are not specified. Only `.truncate` is stated to empty a file.

### Example
```nex
fn open_state(path: str) throws(IoError) {
    var file = File.open(path, mode: .update_or_new)?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `.read(true).write(true).create(true).truncate(false)` | `"r+b"`, falling back to `"w+b"` | C++ has no single fopen mode for this |

## OpenMode.new {status=proposed group="OpenMode"}
```sig
OpenMode.new
```
One of the six open modes, named for creating a new file; the proposal states no rule for an existing file.

### Example
```nex
fn create(path: str) throws(IoError) {
    var file = File.open(path, mode: .new)?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `OpenOptions::new().write(true).create_new(true)` | `std::ios::noreplace`, `"wbx"` | Rust and C++ fail if the file exists. Nex has not said |

## OpenMode.append {status=proposed group="OpenMode"}
```sig
OpenMode.append
```
Opens a file so that writes go to its end, using the operating system's append.

It does not use the position that `File` keeps. Creation of a missing file is not specified.

### Example
```nex
fn add(path: str, data: View<u8>) throws(IoError) {
    var log = File.open(path, mode: .append)?
    log.write(data)?
    log.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `OpenOptions::new().append(true)` | `"ab"`, `std::ios::app` | `fopen` with `a` also creates the file |

## OpenMode.truncate {status=proposed group="OpenMode"}
```sig
OpenMode.truncate
```
The only mode stated to empty an existing file.

Emptying a file is always written as `.truncate`, so it never happens by default. Whether it creates a missing file is not specified, although the proposal's save example opens a temporary file with it.

### Example
```nex
fn overwrite(path: str, data: View<u8>) throws(IoError) {
    var file = File.open(path, mode: .truncate)?
    file.write(data)?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `File::create(path)` | `"wb"`, `std::ios::trunc` | Both create and empty in one step, under names that do not say so |

## read {status=proposed group="Reading"}
```sig
edit fn read(edit dst: ViewMut<u8>) -> usize throws(IoError)
```
Reads from the current position into `dst` and returns the number of bytes read.

For a non-empty buffer, `0` means end of file. A short read is normal, so loop until `0` or until you have what you need. An empty `dst` returns `0` and says nothing about the end. It takes `self` for editing because it moves the position. This is the method of the `Reader` interface.

### Parameters
- `dst`: the bytes to fill.

### Returns
The count of bytes written into `dst`, at most `dst.len`.

### Errors
`IoError`.

### Cost
No allocation and no copy beyond the system read.

### Example
```nex
fn count_bytes(edit file: File, edit buf: ViewMut<u8>) -> u64 throws(IoError) {
    var total = u64(0)
    for {
        let n = file.read(edit buf)?
        if n == 0 {
            break
        }
        total += u64(n)
    }
    return total
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Read::read(&mut buf)` | `std::fread`, `istream::read` | C++ reports end of file through stream state or `feof` |

## read_at {status=proposed group="Reading"}
```sig
fn read_at(edit dst: ViewMut<u8>, offset: u64) -> usize throws(IoError)
```
Reads into `dst` starting at `offset`, without moving the file's position.

It only needs read access to the file. The end and short-read rules of `read` apply. An offset past the end is not specified beyond them.

### Parameters
- `dst`: the bytes to fill.
- `offset`: byte position from the start of the file.

### Returns
The count of bytes read.

### Errors
`IoError`.

### Cost
No allocation.

### Example
```nex
fn header(file: File, edit buf: ViewMut<u8>) -> usize throws(IoError) {
    return file.read_at(edit buf, 0)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `FileExt::read_at` on Unix, `seek_read` on Windows | No standard positional read | `seek_read` moves the cursor on Windows. Nex `read_at` never does |

## write {status=proposed group="Writing"}
```sig
edit fn write(src: View<u8>) throws(IoError)
```
Writes all of `src`.

It returns only when every byte is written or an error occurs. After an error, part of the input may already be written, and it is never retried as a whole. Writing to a file opened for reading returns an `IoError`. This is the method of the `Writer` interface.

### Parameters
- `src`: the bytes to write.

### Errors
`IoError`.

### Cost
No allocation and no buffering. Each call reaches the system.

### Example
```nex
fn put(edit file: File, data: View<u8>) throws(IoError) {
    file.write(data)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Write::write_all` | `std::fwrite` with a count check | In Rust the short name `write` may write only part |

## write_some {status=proposed group="Writing"}
```sig
edit fn write_some(src: View<u8>) -> usize throws(IoError)
```
Writes at least part of `src` and returns how many bytes were written.

It may write less than the whole input. The caller handles the rest. Whether a successful call can return `0` is not specified.

### Parameters
- `src`: the bytes to write.

### Returns
The number of bytes written.

### Errors
`IoError`.

### Cost
Not specified beyond no added allocation or copy.

### Example
```nex
fn push(edit file: File, data: View<u8>) -> usize throws(IoError) {
    return file.write_some(data)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Write::write` | `std::fwrite` return value | Rust names this `write` |

## size {status=proposed group="Position and size"}
```sig
fn size() -> u64 throws(IoError)
```
Returns the current size of the file in bytes.

### Returns
The size.

### Errors
`IoError`.

### Cost
Not specified.

### Example
```nex
fn length(path: str) -> u64 throws(IoError) {
    let file = File.open(path)?
    let n = file.size()?
    file.close()?
    return n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `file.metadata()?.len()` | `std::filesystem::file_size(path)` | C++ asks by name, not by open handle |

## position {status=proposed group="Position and size"}
```sig
fn position() -> u64
```
Returns the position that the next `read` or `write` uses.

It cannot fail, because `File` keeps the position itself. In append mode writes go to the end through the system, so what `position` reports there is not specified.

### Returns
The offset from the start of the file.

### Cost
Reads a stored value without a system call.

### Example
```nex
fn at(file: File) -> u64 {
    return file.position()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Seek::stream_position` | `std::ftell`, `tellg` | Those can fail and ask the system or the stream |

## seek {status=proposed group="Position and size"}
```sig
edit fn seek(to: u64) throws(IoError)
```
Sets the position to `to` bytes from the start.

Only absolute offsets are offered. For a relative move, add to `position()` yourself. Seeking past the end is not specified.

### Parameters
- `to`: the new position.

### Errors
`IoError`.

### Cost
Not specified.

### Example
```nex
fn skip_header(edit file: File) throws(IoError) {
    file.seek(16)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `seek(SeekFrom::Start(16))` | `std::fseek(f, 16, SEEK_SET)`, `seekg` | Both also offer relative and from-end seeks |

## set_size {status=proposed group="Position and size"}
```sig
edit fn set_size(size: u64) throws(IoError)
```
Changes the size of the file to `size`.

What the new bytes hold when the file grows, and what happens to the position, are not specified.

### Parameters
- `size`: the new length in bytes.

### Errors
`IoError`.

### Cost
Not specified.

### Example
```nex
fn clear_file(edit file: File) throws(IoError) {
    file.set_size(0)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `File::set_len` | `std::filesystem::resize_file` | C++ works on a path |

## sync {status=proposed group="Durability and closing"}
```sig
edit fn sync() throws(IoError)
```
Asks the system to put the file's data on disk.

`close` does not do this. Call `sync` before `close` when the data must survive a crash. Whether metadata is included, and the guarantees after power loss on Windows, are not specified.

### Errors
`IoError`.

### Cost
Waits for storage, for a time that has not been measured.

### Example
```nex
fn durable(edit file: File, data: View<u8>) throws(IoError) {
    file.write(data)?
    file.sync()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `File::sync_all` | No standard way: use `fsync` or `FlushFileBuffers` | The C++ standard library cannot sync to disk |

## close {status=checks group="Durability and closing"}
```sig
take fn close() throws(IoError)
```
Closes the file and consumes it, on success and on failure.

After `close` the binding is moved, whether it returned `.ok()` or `.err(...)`. A second `close` or any later use is NX0203. A failed close is not retried. It does not flush data to disk; see `sync`. Its result must be handled: use `?`, `match`, or `_ =` to drop it on purpose.

### Errors
`IoError`.

### Cost
Releases the handle, with no allocation.

### Example
```nex check
import std.fs.{File, IoError}

fn finish(take file: File) {
    _ = file.close()
}

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
}
```

Using the file after `close` is rejected.

```nex fails=NX0203
import std.fs.{File, IoError}

fn touch(file: File) { }

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
    touch(file)
}
```

So is ignoring the result.

```nex fails=NX0501
import std.fs.{File, IoError}

fn main() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `drop(file)` | `std::fclose(f)`, `fstream::close` | Rust discards close errors. C++ lets the handle be used afterwards |

## scope end cleanup {status=partly group="Durability and closing"}
```sig
drop(File)
```
A `File` that is still held when its scope ends is closed, and any failure is ignored.

This is what happens when you leave a function early with `?`. The proposed `drop { }` block of `File` does the closing (ADR 0021, ruling 17, not built). Cleanup cannot report a flush failure, so call `close` when you care. `nex check` accepts a missing `close` today.

### Cost
One close per held file, in reverse initialization order.

### Example
```nex check
import std.fs.{File, IoError}

fn touch(file: File) { }

fn main() throws(IoError) {
    let first = File.open("a.bin")?
    let second = File.open("b.bin")?
    second.close()?
    touch(first)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Drop` for `File` | `std::fstream` destructor, `unique_ptr` with `fclose` | All ignore close errors in the destructor. A raw `FILE*` is not closed at all |

## IoError {status=checks group="Errors"}
```sig
enum IoError
```
The error that `File.open`, `close` and the proposed file operations return.

It is payload-free in the reference's stubs, so it is `Copy`. No case is named, so match it with `_`, and turn it into your own error with `catch`. `?` propagates it only from a function that declares `throws(IoError)`.

### Returns
This is not a function but the error side of `Result<T, IoError>`.

### Cost
A small copyable value with no borrowed data. Its size is not specified.

### Example
```nex check
import std.fs.{File, IoError}

enum LoadError {
    open_failed,
    close_failed,
}

fn load(path: str) throws(LoadError) {
    let file = File.open(path) catch |err| {
        throw .open_failed
    }
    file.close() catch |err| {
        throw .close_failed
    }
}
```

Propagating it from a function with another error type is rejected.

```nex fails=NX0502
import std.fs.{File, IoError}

enum LoadError {
    failed,
}

fn load() throws(LoadError) {
    let file = File.open("a.bin")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::io::Error`, with `ErrorKind` and the OS code | `errno`, `std::error_code` | Both keep the platform code. Whether Nex will is open |
