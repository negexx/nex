---
title: fs, buffers, Reader and Writer
module: Files and threads
status: proposed
summary: Functions on file names, the buffered wrappers around File, and the two byte stream interfaces.
order: 20
---
Functions that work on a name, not on an open file, live in `fs`. `BufReader` and `BufWriter` wrap a [`File`](file.md) with a buffer that you can see in the code. `Reader` and `Writer` are the interfaces for any byte source or sink.

None of this is built. `nex check` rejects it today.

## Choosing

| Task | Use |
|---|---|
| Read a whole file with a size cap | `fs.read` or `fs.read_text` |
| Replace a whole file so readers never see half of it | `fs.replace` |
| Many small writes | `BufWriter`, ending with `finish` |
| Full control of position and durability | `File` |

## Atomic replacement

`fs.replace` writes a temporary file beside the target, syncs it and renames it over the target. A failure after the rename must be reported as "visible but perhaps not durable". Permissions, symlinks and Windows behaviour after power loss are open. The same steps by hand need `BufWriter.finish`, `sync`, `close` and `fs.rename(temp, path, replace: true)`.

## Must finish

A `BufWriter` holds unwritten bytes, so it must be finished on every normal path. Leaving `finish` out is a compile error in the proposal. The rule, and moving the file back out of the wrapper, are not built. How a failed `finish` hands back what was not written is open.

## Testing plan

The proposal asks for injected short reads, interrupted calls, partial writes, zero progress and failed flush, sync and close, a check that each file is released exactly once, and a split at every point of a recorded workload. None of this has run.

## fs.read {status=proposed group="Whole files"}
```sig
fn read(path: str, limit: usize) -> Buffer<u8> throws(IoError)
```
Reads the whole file at `path` into a new buffer, up to `limit` bytes.

The limit is enforced on the bytes actually read, not on the size the file system reports. The proposal does not say which error a file over the limit gives.

### Parameters
- `path`: the file name.
- `limit`: the most bytes to accept. It is required.

### Returns
An owned `Buffer<u8>` with the contents.

### Errors
`IoError`. How an allocation failure is reported is not specified, since the signature names only `IoError`.

### Cost
Allocates the result buffer. The growth strategy is not specified.

### Example
```nex
fn config(path: str) -> Buffer<u8> throws(IoError) {
    return fs.read(path, 65_536)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `File::open(p)?.take(n).read_to_end(&mut v)` | `std::ifstream` with a manual cap | `std::fs::read` takes no limit, and `take` truncates silently |

## fs.read_text {status=proposed group="Whole files"}
```sig
fn read_text(path: str, limit: usize) -> String throws(IoError)
```
Reads the whole file as text into a new `String`, up to `limit` bytes.

The limit counts bytes. A `String` holds UTF-8, and the proposal does not say which error invalid input gives, since the signature names only `IoError`.

### Parameters
- `path`: the file name.
- `limit`: the most bytes to accept.

### Returns
An owned `String`.

### Errors
`IoError`.

### Cost
Allocates the string.

### Example
```nex
fn motd(path: str) -> String throws(IoError) {
    return fs.read_text(path, 4096)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::fs::read_to_string` | `std::ifstream` and iterators | Rust takes no limit and rejects invalid UTF-8. C++ does not check encoding |

## fs.replace {status=proposed group="Changing files"}
```sig
fn replace(path: str, data: View<u8>) throws(IoError)
```
Replaces the contents of `path` atomically with `data`.

It writes a temporary file beside the target, syncs it and renames it. Readers see the old contents or the new, not a mix. A failure after the rename must be reported as visible but perhaps not durable; how the error carries that is not specified. Permissions and symlink handling are open.

### Parameters
- `path`: the target file.
- `data`: the new contents.

### Errors
`IoError`.

### Cost
One extra file, one sync and one rename. Not measured.

### Example
```nex
fn save(path: str, data: View<u8>) throws(IoError) {
    fs.replace(path, data)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Write a temp file, `sync_all`, `std::fs::rename` | Same by hand, plus a platform sync | Neither standard library has a single call |

## fs.rename {status=proposed group="Changing files"}
```sig
fn rename(from: str, to: str, replace: bool = false) throws(IoError)
```
Renames a file, and overwrites an existing target only when you pass `replace: true`.

`replace` is a named optional argument with a constant default (ADR 0021, ruling 46, not built). With the default `false`, an existing target is not overwritten. Behaviour across file systems is not specified.

### Parameters
- `from`: the current name.
- `to`: the new name.
- `replace`: passed by name.

### Errors
`IoError`.

### Cost
A file system operation, with no allocation is specified.

### Example
```nex
fn publish(temp: str, path: str) throws(IoError) {
    fs.rename(temp, path, replace: true)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::fs::rename` | `std::filesystem::rename` | Both replace an existing file by default. Nex does not |

## fs.remove {status=proposed group="Changing files"}
```sig
fn remove(path: str) throws(IoError)
```
Removes the file at `path`.

Removing a directory, and whether a missing file is an error, are not specified.

### Parameters
- `path`: the file name.

### Errors
`IoError`.

### Cost
A file system operation.

### Example
```nex
fn discard(path: str) {
    _ = fs.remove(path)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::fs::remove_file` | `std::filesystem::remove` | Rust errors on a missing file. C++ returns `false` |

## BufReader {status=proposed group="Buffered wrappers"}
```sig
struct BufReader: Reader
```
A visible wrapper that reads from a file through its own buffer.

It implements `Reader`, so `read` works as on `File`, with fewer system calls for small reads. The buffer is 8 KiB by default. No constructor or other method is written in the proposal, and line reading is in the Later list.

### Returns
Not a function.

### Cost
One buffer allocation, 8 KiB by default. Bytes are copied from the buffer to the caller.

### Example
The construction call mirrors `BufWriter.new`; the proposal does not write it.

```nex
fn first_byte(edit input: BufReader, edit dst: ViewMut<u8>) -> usize throws(IoError) {
    return input.read(edit dst)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::io::BufReader` | `std::filebuf`, used by `std::ifstream` | C++ buffers inside the stream. In Nex the wrapper is visible |

## BufWriter.new {status=proposed group="Buffered wrappers"}
```sig
static fn new(take file: File) -> BufWriter throws
```
Wraps a file in a writer with a buffer of 8 KiB.

The proposal writes `BufWriter.new(File.open(temp, mode: .truncate)?)?`, so the call takes the file and can fail. It does not name the error type, and it does not say how to set another buffer size.

### Parameters
- `file`: the file, moved into the wrapper.

### Returns
The writer, which now owns the file.

### Errors
The call can fail; the error type is not specified.

### Cost
One buffer allocation.

### Example
```nex
fn open_out(temp: str) throws(IoError) {
    var out = BufWriter.new(File.open(temp, mode: .truncate)?)?
    let file = out.finish()?
    file.close()?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BufWriter::new(file)` | `std::ofstream` | Rust allocation cannot fail observably. Nex makes it an error to handle |

## BufWriter.write {status=proposed group="Buffered wrappers"}
```sig
edit fn write(src: View<u8>) throws(IoError)
```
Writes all of `src` through the buffer.

`BufWriter` implements `Writer`. Bytes may stay in the buffer until `finish`, so an error can appear at a later call. After an error, part of the input may have been written and is not retried as a whole.

### Parameters
- `src`: the bytes.

### Errors
`IoError`.

### Cost
Copies into the buffer. The system is called when the buffer must be emptied.

### Example
```nex
fn two(edit out: BufWriter, a: View<u8>, b: View<u8>) throws(IoError) {
    out.write(a)?
    out.write(b)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `BufWriter::write_all` | `ofstream::write` | C++ reports failure through stream state |

## BufWriter.finish {status=proposed group="Buffered wrappers"}
```sig
take fn finish() -> File throws(IoError)
```
Writes the buffered bytes and returns the file.

It consumes the writer. A `BufWriter` must be finished on every normal path, because it holds unwritten bytes, and leaving this out is a compile error in the proposal. It does not sync or close. How a failed `finish` hands back what was not written is open.

### Returns
The wrapped `File`.

### Errors
`IoError`.

### Cost
Writes what is left in the buffer and releases the buffer.

### Example
```nex
fn save(temp: str, path: str, data: View<u8>) throws(IoError) {
    var out = BufWriter.new(File.open(temp, mode: .truncate)?)?
    out.write(data)?
    var file = out.finish()?
    file.sync()?
    file.close()?
    fs.rename(temp, path, replace: true)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `into_inner()` or `flush()` | `flush` or the destructor | Forgetting it compiles in both, and errors in the destructor are lost |

## Reader.read {status=proposed group="Interfaces"}
```sig
interface Reader { edit fn read(edit dst: ViewMut<u8>) -> usize throws(IoError) }
```
The interface for a byte source.

`File` and `BufReader` implement it. The end and short-read rules of [`File.read`](file.md#read) apply. A count returned by a user-written `Reader` that is larger than the buffer is stopped before it is used. Pipes and terminals are separate `Reader` types.

### Parameters
- `dst`: where to put the bytes.

### Returns
How many bytes were placed, with `0` for the end when `dst` is not empty.

### Errors
`IoError`.

### Cost
Decided by the implementation. The count is checked.

### Example
```nex
fn drain<R: Reader>(edit source: R, edit buf: ViewMut<u8>) throws(IoError) {
    for {
        if source.read(edit buf)? == 0 {
            break
        }
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::io::Read` | `std::istream` | Rust has many provided methods. Nex has this one |

## Writer.write {status=proposed group="Interfaces"}
```sig
interface Writer { edit fn write(src: View<u8>) throws(IoError) }
```
The interface for a byte sink that takes all of its input.

`File` and `BufWriter` implement it. The method writes everything or returns an error. A generic `Writer` cannot know whether a file was opened for reading.

### Parameters
- `src`: the bytes.

### Errors
`IoError`.

### Cost
Decided by the implementation.

### Example
```nex
fn greet<W: Writer>(edit sink: W, data: View<u8>) throws(IoError) {
    sink.write(data)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::io::Write` | `std::ostream` | Rust also requires `flush` |
