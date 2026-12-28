# Text: API, ownership and borrowing rules

**Proposal for discussion. Nothing here is accepted or implemented.** It builds on [views](../proposals/api/collections/views.md), [Vec](../proposals/api/collections/vec.md) and [maps](../proposals/api/collections/map.md). Stand-ins have been [measured](#benchmarks).

**Recommendation.** Two types, `str` (borrowed) and `String` (owned), both always valid UTF-8. Offsets are bytes and there is no `char` type. Splitting is built into `for`, because Nex has no closures or tuples. Formatting is one checked literal, `f"..."`, written straight into its destination.

## What exists today

`str` has `len` and `bytes()`, and `s[a..b]` type-checks. `String` has no members and does not lend as `str`. `==` and `<` reject `str`. There are no character literals or interpolation.

## API

```text
str                                            Copy. Pointer and length
    static fn from_utf8(bytes: View<u8>) -> str throws(Utf8Error)
    len: usize                                 bytes
    s[a..b], s[a..], s[..b]                    -> str. Traps out of range or inside a character
    s == t,  s < t                             bytes compared, in byte order
    fn bytes() -> View<u8> from self
    fn slice(start: usize, end: usize) -> Option<str> from self     .none where s[a..b] traps
    fn find(text: str) -> Option<usize>
    fn find_last(text: str) -> Option<usize>
    fn starts_with(text: str) -> bool
    fn ends_with(text: str) -> bool
    fn trim() -> str from self                 ASCII whitespace, both ends

only after `in`
    for part in s.split(separator)
    for line in s.lines()
    for i, c in s.chars()                      c: u32, i: its byte offset. `for c in` also works

String                                         not Copy, has cleanup
    static fn new() -> String                  never allocates. Hosted only
    static fn new_in(mem: Allocator) -> String
    fn allocator() -> Allocator
    static fn from_utf8(take bytes: Buffer<u8>) -> String throws(Utf8Error)   no copy
    len, capacity: usize                       read-only
    edit fn reserve(additional: usize) throws(AllocError)
    edit fn append(text: str) throws(AllocError)          also takes f"..."
    edit fn push_char(c: u32) throws(AllocError)          traps if c is not a Unicode scalar
    edit fn remove_range(start: usize, end: usize)        traps as s[a..b] does
    edit fn clear()

every integer type T
    static fn parse(text: str) -> T throws(ParseError)
    static fn parse_radix(text: str, radix: u32) -> T throws(ParseError)

format(f"...") -> String throws(AllocError)
format_into(edit dst: ViewMut<u8>, f"...") -> Option<str> from dst     .none if it does not fit

enum Utf8Error { invalid(usize), incomplete(usize) }    offset of the first bad byte
enum ParseError { empty, invalid, out_of_range }
```

A `String` lends as `str` as a `Buffer` lends as a `View`, so it repeats no read method. It never lends as writable bytes.

## Rules

- Invalid input enters only as bytes. `incomplete` means the input ended inside a character, so a chunked reader can keep the tail.
- `==` and `<` do linear work and never allocate. No normalization or locale.
- `find("")` is `.some(0)`. An empty separator traps.
- `split` always yields at least one part. `lines` ends a line at `\n` or `\r\n`, with no extra empty line at the end.
- `parse` takes the whole text: digits, with `-` for signed types. No `+`, spaces, `_` or `0x`.
- A failed `append` leaves the text unchanged.

`'a'` is an integer literal that takes its type from context. Graphemes, case mapping and normalization belong in a package.

For one cut at a fixed separator, use a [pattern](#reading-text-with-patterns).

## Splitting

| Option | Verdict |
|---|---|
| `find` and slices | For a separator known only at run time, or the last one |
| `split_once` returning two parts | No tuples, and views cannot be returned in a struct |
| A cursor updating `rest` | A view cannot be an `edit` parameter today |
| Built into `for` | Adopted. Each part borrows `s`; no iterator object |

The cost is three names the compiler knows, and parts cannot be collected: store offsets.

## Formatting

```text
out.append(f"{path}: {count:>6} files, {mask:08x}\n")?
print(f"{path} done")                      // allocates nothing
let s = f"{path}"                          // rejected: an f literal is not a value
let s = format(f"{path}")?                 // a new String, also the way to copy a str
```

Holes take integers, `bool`, `str`, `String`, payload-free enums and any type that declares `Show`, with width, zero fill, `>`, `x` and `b`. One write method per type needs five calls and five `?` for one line; `format("{}", x)` needs varargs; interpolation yielding a `String` hides an allocation.

### Your own types: `show`

```text
interface Show {                                  // built in
    fn show(edit out: TextOut) throws(WriteError)
}

struct Point: Show {                              // or: impl Show for Point
    x: i32
    y: i32

    fn show(edit out: TextOut) throws(WriteError) {
        out.append(f"({self.x}, {self.y})")?
    }
}

out.append(f"at {p}")?          // "at (3, 4)"
print(f"at {p}")                // no String is built
```

`Show` is a [declared interface](reference.md#conformance), like any other: a type with a matching `show` method that does not declare `Show` cannot fill a hole. `TextOut` is a built-in destination: a `String`, a fixed buffer or the console. It has `append` for a `str` or an `f"..."`. Writing to it, not to a `String`, keeps `print` free of allocation. Its exact surface, and what `print` does with a `WriteError`, are open.

## Reading text with patterns

An `f"..."` in a `match` arm reads text the way it writes it.

```text
match line {
    f"GET {url} {status: u16}" => request(url, status),
    f"#{_}"                    => {},
    f"{key}={value}"           => setting(key, value),
    _                          => unknown(line),
}
```

| Rule | Behavior |
|---|---|
| Hole with no type | A `str` view into the subject |
| `{n: u16}`, any integer type | Parsed as `parse` does. Bad digits or out of range: the arm does not match |
| `{_}` | Matched and not bound |
| End of a hole | The first place the following literal text appears. The last hole takes the rest |
| Two holes with nothing between | Compile error |
| Backtracking | None. One pass over the subject, no allocation |
| Exhaustiveness | A `_` arm is required |

Arms are tried in order, so put the specific ones first. A failed match does not say why; where that matters, use `find` and `parse`. A pattern cuts at the first separator: for the last one, use `find_last`.

## Left out

| Not included | Write |
|---|---|
| `contains` | `s.find(t).is_some()` |
| `is_empty`, `trim_start`, `trim_end`, `strip_prefix` | `len`; `starts_with` then a slice |
| `+` | `append`, which can fail visibly |
| `replace`, `join` | A `split` loop |
| Regular expressions | A package |

## Borrowing

```text
var s = format(f"key={n}")?
let key = s[..3]
s.append("!")?                   // rejected: key is used below
print(key)

let at = s.find("=")
s.append("!")?                   // accepted: a position borrows nothing
s.append(s[..3])?                // rejected: source and destination are one String

for line in text.lines() {
    text.clear()                 // rejected: the loop borrows text
}
```

## Bytes and C

Files read and write `View<u8>`. To C, pass pointer and length. For zero-terminated text, copy into a `String` and append `"\0"`. File names that are not valid Unicode wait for a `Path` type.

## Example: total sizes per path

```text
// Nex (proposed). Each line is "path size"
struct Stats { files: u64, bytes: u64 }
enum LogError { no_size, bad_size, no_memory }

fn read_log(log: str, edit totals: Map<String, Stats>) throws(LogError) {
    for line in log.lines() {
        let at = line.find_last(" ").ok_or(LogError.no_size)?
        let size = u64.parse(line[at + 1..]) catch { throw .bad_size }
        let i = totals.find_or_add(line[..at], Stats { files: 0, bytes: 0 })
            catch { throw .no_memory }
        totals.values[i].files += 1
        totals.values[i].bytes += size
    }
}

fn report(totals: Map<String, Stats>, edit out: String) throws(AllocError) {
    for path, stats in totals { out.append(f"{path} {stats.bytes}\n")? }
}
```

```rust
fn read_log(log: &str, totals: &mut HashMap<String, Stats>) -> Result<(), LogError> {
    for line in log.lines() {
        let (path, size) = line.rsplit_once(' ').ok_or(LogError::NoSize)?;
        let size: u64 = size.parse().map_err(|_| LogError::BadSize)?;
        if let Some(s) = totals.get_mut(path) {
            s.files += 1;
            s.bytes += size;
        } else {
            totals.insert(path.to_owned(), Stats { files: 1, bytes: size }); // aborts without memory
        }
    }
    Ok(())
}
```

## Compared with other languages

From memory, not checked against current documentation.

| | Nex proposal | Rust | Go | C++23 |
|---|---|---|---|---|
| Text is valid UTF-8 | Always | Always, in safe code | By convention | Not checked |
| Cut inside a character | Traps | Panics | Allowed | Allowed |
| Trim | ASCII | Unicode | Unicode | None |
| Out of memory | Must be handled | Aborts | Fatal | Exception |
| Formatting | Checked literal | Macro | Runtime format string | Checked format string |

## Prerequisites and adoption

1. Loans and result origins.
2. `String` lends as `str`; `==` and `<`. This also unblocks `String` keys in `Map`.
3. The search and trim methods, with `ok_or` and `is_some` on `Option`.
4. `'a'` literals and integer `parse`.
5. `String` methods, after `Buffer`.
6. `for` over `split`, `lines` and `chars`.
7. `f"..."`, `format`, `format_into`, `TextOut` and `show`.
8. Patterns in `match`.
9. Floats, which need exact rounding.

Tokenizers that loop on a condition will use `for condition { }`, the one loop keyword ([decision 3](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions)), which this proposal does not define.

## Open decisions

1. `u32` with `'a'` literals (recommended), or a `char` type.
2. The `f"..."` spelling, and that it is never a value.
3. ASCII-only `trim`.
4. `split`, `lines` and `chars` as compiler-known loop forms until there is a general iteration design.
5. Inline short strings, after measuring.
6. The surface of `TextOut`.
7. Whether patterns also work in an `if`.

This design is not approved until it has been measured and optimized for speed and memory.

## Benchmarks

Source is in [bench/text](../../bench/text); `full.txt` summarizes three launches. **No Nex compiler takes part:** the "Nex" columns are Rust stand-ins that lower the code as a Nex compiler might. Medians of three launches, one pinned logical CPU of an AMD Ryzen 5 5600 on Windows, a machine in normal use. Lower is better. **Timings are noisy:** launches often differ by 30 to 60%. The substring search rows swing by 30% to 150% in many cases, so no conclusion is drawn from them here.

**Lines,** nanoseconds per line:

| Mean line length | Rust `lines` | C++ `find` | Search per line, AVX2 | Bitmask, AVX2 |
|---:|---:|---:|---:|---:|
| 8 | 19.7 | 5.5 | 4.5 | 2.6 |
| 32 | 23.6 | 8.7 | 7.7 | 4.1 |
| 100 | 28.2 | 12.4 | 10.8 | 8.1 |
| 1,000 | 86.7 | 28.3 | 26.3 | 25.5 |

**UTF-8 validation,** nanoseconds per whole input, Rust `from_utf8` against the proposed routine (SIMD lookups with a short ASCII case):

| Text | 1 KiB: Rust | Proposed | 1 MiB: Rust | Proposed |
|---|---:|---:|---:|---:|
| ASCII | 67 | 47 | 29,800 | 16,600 |
| Latin with accents | 780 | 110 | 631,000 | 65,000 |
| Cyrillic | 1,207 | 139 | 1,183,000 | 114,000 |
| Chinese | 1,075 | 136 | 717,000 | 98,000 |
| Mixed | 2,698 | 147 | 2,620,000 | 111,000 |

**Integer parsing,** nanoseconds per number, numbers of mixed length:

| Digits | Rust `parse` | C++ `from_chars` | Eight at a time (SWAR) | SSE4.1 |
|---|---:|---:|---:|---:|
| 1 to 3 | 6.6 | 5.1 | 3.7 | 3.4 |
| 1 to 5 | 7.8 | 5.9 | 5.5 | 3.4 |
| 5 to 10 | 9.9 | 8.2 | 6.0 | 3.5 |
| 1 to 20 | 13.1 | 17.2 | 8.4 | 4.5 |

**Patterns,** nanoseconds per line. "Idiomatic" and "tuned" are hand-written Rust:

| Case | Rust idiomatic | Rust tuned | C++ `string_view` | Nex, search call | Nex, inline AVX2 |
|---|---:|---:|---:|---:|---:|
| Four short arms | 22.6 | - | 16.3 | 12.4 | 10.5 |
| Access log, seven holes | 173.0 | 103.6 | 81.9 | 45.7 | 49.9 |

A search call and inline search are within the noise of each other on the access log.

**The log example,** nanoseconds per line, by the number of distinct paths. "Plain" is the straightforward lowering, "tuned" uses the best routines; both use SipHash:

| Paths | Nex plain | Nex tuned | Rust | C++ |
|---:|---:|---:|---:|---:|
| 1,000 | 43 | 36 | 67 | 41 |
| 100,000 | 81 | 62 | 103 | 109 |
| 1,000,000 | 105 | 97 | 186 | 231 |

Peak memory in MiB:

| Paths | Nex plain | Nex tuned | Rust | C++ |
|---:|---:|---:|---:|---:|
| 1,000 | 0.15 | 0.12 | 0.18 | 0.16 |
| 100,000 | 12.7 | 12.2 | 12.2 | 12.8 |
| 1,000,000 | 49.3 | 42.9 | 42.8 | 47.2 |

- **The plain lowering uses more memory than Rust** at a million paths, by 15%. The map here is its own stand-in, not either [map redesign](../proposals/api/collections/map.md#two-redesigns).
- **The hash matters as much as the text.** With a fast unprotected hash, Nex tuned takes 23, 48 and 79 ns and Rust 44, 80 and 152. That hash is not the default.
- **`show`:** writing a point into a text took about 12 ns through a window in the destination, 29 to 49 ns through dynamic calls, and 68 ns with Rust's `Display`. The dynamic forms are what to avoid.
- **Appending a formatted line:** 16 ns with one bounds check for the line, against 75 for Rust's `write!`.
- **Short strings inline** (22 bytes), as map keys: with 500,000 keys of 4 to 12 bytes, building took 54 ns per key against 126 for heap strings, with 46 bytes per entry against 54. For keys of 48 to 96 bytes it gains nothing.
