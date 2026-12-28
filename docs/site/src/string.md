---
title: String
module: Text
status: partly
summary: Owned, growable UTF-8 text.
order: 10
---
`String` owns text stored as valid UTF-8 and cleans it up when its scope ends. It is not `Copy`. Use it to build or keep text. Take [`str`](str.html) in a parameter that only reads.

Today `nex check` knows the type name, moves and cleanup. `String` has no members, and it does not lend as `str`. Every method on this page is proposed or decided and not built. The string design is not rated and not approved. An accepted ADR binds it only where it says so.

## Ownership and cleanup

A `String` value moves. `let t = s` moves it, and a use of `s` afterwards is rejected (NX0203). A `take` parameter consumes it, even when the call fails. A `read` or `edit` parameter lends it, and moving out of one is rejected (NX0211). Bindings are cleaned up in reverse order at the end of the scope. No struct field can be moved out, because `String` has cleanup (NX0210 today).

```nex check
fn keep(take s: String) -> String {
    let t = s
    return t
}
```

```nex fails=NX0203
fn consume(take s: String) { }

fn f(take s: String) {
    consume(s)
    consume(s)
}
```

## Lending as str

The design says a `String` lends as `str`, as a `Buffer` lends as a `View`, so `String` repeats no read method: `bytes`, the range forms, `find`, `trim`, `split`, `==` and the rest come from `str`. It never lends as writable bytes. This is not built.

```nex fails=NX0401
fn f(s: String) {
    let v: str = s
}
```

## Borrowing rules

A view taken from a `String` borrows it like any other view. An edit method while such a view is live is rejected.

```nex
var s = format(f"key={n}")?
let key = s[..3]
s.append("!")?                // rejected: key is used below
print(key)

let at = s.find("=")
s.append("!")?                // accepted: a position borrows nothing
s.append(s[..3])?             // rejected: source and destination are one String

for line in text.lines() {
    text.clear()              // rejected: the loop borrows text
}
```

## Allocators

A `String` stores its allocator in the value, not in the type. ADR 0034 sets this for growable containers in `alloc` and names the text draft among them. `new()` uses the hosted default and never allocates. `new_in(mem)` takes a provider. In slice 12, Nex code can copy and pass an `Allocator` but cannot create one.

## Formatting

The formatting design writes `f"..."` straight into a destination. `out.append(f"{path}: {count}\n")?` adds a formatted line. `format(f"...")` returns a new `String` and may fail with `AllocError`; it is also the way to copy a `str`. An `f` literal alone is not a value. Holes take integers, `bool`, `str`, `String`, payload-free enums and types that declare `Show`. The spelling and the `TextOut` surface are still open. See [`str`](str.html).

## Choosing

| Need | Use |
|---|---|
| Read text someone else owns | `str` |
| Build or store text | `String` |
| Raw bytes, or input not yet validated | `View<u8>` or a byte buffer |

Out of memory is an error value you must handle. It is not a crash and it is not an exception. The design leaves out `+`, `replace`, `join` and regular expressions.

## new {status=proposed group="Creating"}
```sig
static fn new() -> String
```
Creates an empty string without allocating.

It is for hosted programs only, where there is a default allocator.

### Returns
An empty `String` with `len` 0.

### Cost
No allocation.

### Example
```nex
fn greeting() -> String throws(AllocError) {
    var s = String.new()
    s.append("hello")?
    return s
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `String::new()` | `std::string{}` | Rust does not allocate; C++ implementations do not for an empty string |

## new_in {status=proposed group="Creating"}
```sig
static fn new_in(mem: Allocator) -> String
```
Creates an empty string that uses the given allocator.

Later growth uses that provider. Whether `new_in` itself allocates is not written; the design says only that `new` never does.

### Parameters
- `mem`: the allocator to store. `Allocator` can be copied and passed.

### Returns
An empty `String`.

### Cost
Stores the provider handle.

### Example
```nex
fn build(mem: Allocator) -> String {
    return String.new_in(mem)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| none on stable | `std::pmr::string s{&resource};` | Rust's custom allocator strings are unstable |

## from_utf8 {status=proposed group="Creating"}
```sig
static fn from_utf8(take bytes: Buffer<u8>) -> String throws(Utf8Error)
```
Turns a byte buffer into a string without copying it.

It takes ownership of the buffer and checks that it is UTF-8. `Utf8Error` is `invalid(usize)` or `incomplete(usize)`, with the offset of the first bad byte. ADR 0034 renames `Buffer` to `Vec`. By the Draft rule on `take` arguments, the buffer is consumed even when the call fails; the design does not say how to get the bytes back.

### Parameters
- `bytes`: the buffer, moved in.

### Returns
A `String` that owns the same storage.

### Errors
`Utf8Error.invalid(offset)` or `Utf8Error.incomplete(offset)`.

### Cost
No copy and no new allocation. Validation reads the input.

### Example
```nex
fn decode(take bytes: Buffer<u8>) -> String throws(Utf8Error) {
    return String.from_utf8(bytes)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `String::from_utf8(vec)` | none | Rust returns the bytes inside the error |

## allocator {status=proposed group="Reading"}
```sig
fn allocator() -> Allocator
```
Returns the allocator this string uses.

ADR 0034 says a container reads its provider back this way.

### Returns
A copy of the stored `Allocator` handle.

### Cost
Reads a stored handle.

### Example
```nex
fn sibling(s: String) -> String {
    return String.new_in(s.allocator())
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| none on stable | `s.get_allocator()` | C++ returns the allocator object |

## len {status=proposed group="Reading"}
```sig
len: usize
```
The length of the text in bytes.

It is read-only and written without parentheses. It counts bytes, not characters.

### Returns
The byte count.

### Cost
Constant time is expected from a stored field; the design does not measure it.

### Example
```nex fails=NX0301
fn size(s: String) -> usize {
    return s.len
}
```
This is rejected today.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.len()` | `s.size()` | All count bytes |

## capacity {status=proposed group="Reading"}
```sig
capacity: usize
```
The number of bytes the string can hold before it has to grow.

It is read-only. How capacity grows is not specified.

### Returns
The capacity in bytes.

### Cost
Reading it does no work.

### Example
```nex
fn room(s: String) -> usize {
    return s.capacity - s.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.capacity()` | `s.capacity()` | C++ excludes the terminator |

## reserve {status=proposed group="Growing"}
```sig
edit fn reserve(additional: usize) throws(AllocError)
```
Makes room for at least `additional` more bytes.

After success, that many bytes can be added without growing, as for `Buffer.try_reserve`. What the string does on failure is stated for `append`, not for `reserve`.

### Parameters
- `additional`: extra bytes of room wanted.

### Errors
`AllocError` when memory cannot be allocated.

### Cost
May allocate and move the text. Because it is an edit, no view of the string can be live across it.

### Example
```nex
fn prepare(edit out: String) throws(AllocError) {
    out.reserve(256)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.try_reserve(n)` | `s.reserve(s.size() + n)` | C++ takes a total and throws |

## append {status=proposed group="Growing"}
```sig
edit fn append(text: str) throws(AllocError)
```
Adds text to the end.

It also accepts an `f"..."` literal. A failed `append` leaves the text unchanged. The source cannot be a part of the same string. Views taken from the string must be dead first.

### Parameters
- `text`: the text to add.

### Errors
`AllocError` when the string cannot grow.

### Cost
Copies the new bytes and may reallocate. Growth policy is not specified.

### Example
```nex
fn report(edit out: String, name: str, count: u32) throws(AllocError) {
    out.append("Hello ")?
    out.append(name)?
    out.append(f", {count} messages")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.push_str(text)` | `s.append(text)` | Rust aborts without memory; C++ throws |

## push_char {status=proposed group="Growing"}
```sig
edit fn push_char(c: u32) throws(AllocError)
```
Adds one Unicode scalar value, encoded as UTF-8.

There is no `char` type, so the value is a `u32`. A value that is not a Unicode scalar traps, which covers surrogates and values past `0x10FFFF`.

### Parameters
- `c`: the scalar value.

### Errors
`AllocError` when the string cannot grow.

### Traps
Traps when `c` is not a Unicode scalar value.

### Cost
Adds 1 to 4 bytes and may reallocate.

### Example
```nex
fn end_line(edit out: String) throws(AllocError) {
    out.push_char(10)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.push(ch)` | none | Rust's `char` cannot hold an invalid value; `std::string::push_back` adds one byte |

## remove_range {status=proposed group="Removing"}
```sig
edit fn remove_range(start: usize, end: usize)
```
Removes the bytes from `start` up to, but not including, `end`.

It traps exactly where `s[start..end]` would, including a cut inside a character. The text after `end` moves down.

### Parameters
- `start`: first byte removed.
- `end`: first byte kept after the removal.

### Traps
Traps unless `start <= end <= len` on character boundaries.

### Cost
The design does not state it.

### Example
```nex
fn drop_prefix(edit s: String) {
    if s.starts_with("> ") {
        s.remove_range(0, 2)
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.replace_range(start..end, "")` | `s.erase(start, end - start)` | C++ takes a count and allows cutting a character |

## clear {status=proposed group="Removing"}
```sig
edit fn clear()
```
Makes the string empty.

Because it is an edit, every view of the string must be dead. Whether it keeps its capacity is not specified.

### Cost
Not specified.

### Example
```nex
fn reuse(edit buffer: String, next: str) throws(AllocError) {
    buffer.clear()
    buffer.append(next)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.clear()` | `s.clear()` | Rust keeps capacity |

## try_clone {status=decided group="Creating"}
```sig
fn try_clone(alloc)
```
Makes an independent copy of the string.

ADR 0021 keeps `try_clone` on `Buffer`, `String` and `Map` when their elements can be cloned, and the reference names `try_clone(alloc)` as the explicit deep copy. The parameter type, result type and error type are not written out; the example assumes a `String` result and `AllocError`. A deep copy of an owner is never implicit. It is not in the compiler.

### Parameters
- `alloc`: the allocator for the copy.

### Errors
An allocation failure. The error type is not stated.

### Cost
Allocates and copies all the bytes.

### Example
```nex
fn duplicate(s: String, mem: Allocator) -> String throws(AllocError) {
    return s.try_clone(mem)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.clone()` | `auto t = s;` | Rust and C++ copy without a way to handle failure as a value |
