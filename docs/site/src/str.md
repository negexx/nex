---
title: str
module: Primitive types
status: partly
summary: A borrowed, read-only run of valid UTF-8 text.
order: 30
---
`str` is a view of text. It records a start and a length in bytes, owns nothing and is always valid UTF-8. A string literal is a `str` over static data.

`str` is `Copy`. A copy is another view of the same text with the same origin. Every offset is a byte offset. There is no `char` type and no character literal.

Today `nex check` knows `len`, `bytes()`, the range forms and string literals. All search, trim, split and conversion operations on this page are proposed. See [`String`](string.html) for owned text.

## Guarantees and rules

- The text is valid UTF-8. Invalid input enters only as bytes, through `from_utf8`.
- A range must start and end on a character boundary; cutting inside a character traps.
- A `str` is a view: it follows every origin and loan rule of [`View<T>`](view.html). It cannot be a struct field (NX0208), an `edit` or `take` parameter (NX0208), or a user generic argument (NX0602).
- Nothing is changed through a `str`. No `ViewMut` can be formed from it or from a part of it (NX0207).
- There is no normalization and no locale. Graphemes and case mapping belong in a package.

## Literals

A string literal is written in double quotes on one line. The escapes are `\n`, `\r`, `\t`, `\0`, `\\` and `\"`. An unknown escape and a raw line break are errors (NX0101). ADR 0021 decides raw strings `r"..."` and multiline `"""`; neither is built. Interpolation `f"..."` is proposed, and is not a value of type `str`.

```nex check
fn main() {
    let quoted = "say \"hi\""
    print(quoted)
}
```

## Operations that do not apply

`s[i]` is rejected (NX0404), because a `str` cannot be indexed. Use `bytes()` for bytes. `==` and `<` reject `str` today (NX0404). `str` is not `Ordered`. There is no `+`: append to a `String`.

```nex fails=NX0404
fn first(s: str) -> u8 {
    return s[0]
}
```

## Choosing

| Data | Type |
|---|---|
| Text that someone else owns | `str` |
| Text you build or keep | `String` |
| Bytes that may not be UTF-8, such as file contents | `View<u8>` |

Files read and write `View<u8>`. To pass text to C, pass pointer and length. For zero-terminated text, the design says to copy into a `String` and append `"\0"`. File names that are not valid Unicode wait for a `Path` type.

## Left out

| Not included | Write |
|---|---|
| `contains` | `s.find(t).is_some()` |
| `is_empty`, `trim_start`, `trim_end`, `strip_prefix` | `len`; `starts_with` then a slice |
| `+` | `append`, which can fail visibly |
| `replace`, `join` | A `split` loop |
| Regular expressions | A package |

`split_once` is left out because Nex has no tuples and a struct cannot hold a view. `is_some` and `ok_or` on `Option` are proposed helpers, not built.

## len {status=checks group="Reading"}
```sig
len: usize
```
The length of the text in bytes.

It is not a count of characters. `"café"` has length 5, because the last letter takes two bytes. It is read without parentheses and holds no loan.

### Returns
The byte count.

### Cost
Constant time.

### Example
```nex check
fn main() {
    let word = "café"
    print(word.len)
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.len()` | `sv.size()` | All three count bytes (`char` units for `sv`) |

## bytes {status=checks group="Reading"}
```sig
fn bytes() -> View<u8> from self
```
Returns a shared view of the text's UTF-8 bytes.

Indexing the result reads single bytes. The view has the origin of the string, so it follows the same borrowing rules. It never grants writing.

### Returns
A `View<u8>` with `len` equal to the string's `len`.

### Cost
Constant time, with no copy or allocation.

### Example
```nex check
fn first_byte(s: str) -> u8 {
    let b = s.bytes()
    if b.len == 0 {
        return 0
    }
    return b[0]
}
```
The bytes cannot be written:
```nex fails=NX0207
fn f(s: str) {
    var b = s.bytes()
    b[0] = 1
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.as_bytes()` | `std::as_bytes(std::span(sv))` | C++ gives `std::byte`, not `u8` |

## s[a..b] {status=checks group="Slicing"}
```sig
s[a..b] -> str
```
Borrows the text from byte `a` up to, but not including, byte `b`.

The result is a `str` with the origin of `s`. Both offsets must be on character boundaries. Range forms are Prototype.

### Parameters
- `a`: first byte included.
- `b`: first byte excluded.

### Returns
A `str` of `b - a` bytes.

### Traps
Traps unless `a <= b <= len`, or when an offset is inside a character.

### Cost
Constant time, with no copy. Shared loan.

### Example
```nex check
fn scheme(url: str) -> str {
    if url.len < 4 {
        return ""
    }
    return url[0..4]
}
```
With two `str` parameters, a returned slice needs `from` to name its source:
```nex fails=NX0206
fn pick(a: str, b: str) -> str {
    return a[0..1]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&s[a..b]` | `sv.substr(a, b - a)` | C++ clamps the count and allows cutting a character |

## s[a..] {status=checks group="Slicing"}
```sig
s[a..] -> str
```
Borrows the text from byte `a` to the end.

It equals `s[a..len]`.

### Parameters
- `a`: first byte included.

### Returns
A `str` with the origin of `s`.

### Traps
Traps when `a > len` or `a` is inside a character.

### Cost
Constant time. Shared loan.

### Example
```nex check
fn after_slash(path: str) -> str {
    if path.len == 0 {
        return path
    }
    return path[1..]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&s[a..]` | `sv.substr(a)` | `substr` throws when `a > size()` |

## s[..b] {status=checks group="Slicing"}
```sig
s[..b] -> str
```
Borrows the first `b` bytes of the text.

It equals `s[0..b]`.

### Parameters
- `b`: first byte excluded.

### Returns
A `str` with the origin of `s`.

### Traps
Traps when `b > len` or `b` is inside a character.

### Cost
Constant time. Shared loan.

### Example
```nex check
fn head(line: str) -> str {
    if line.len < 3 {
        return line
    }
    return line[..3]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&s[..b]` | `sv.substr(0, b)` | C++ clamps `b` |

## s[..] {status=checks group="Slicing"}
```sig
s[..] -> str
```
Borrows the whole text.

A range of a `str` is a `str`, so `s[..]` is the same text with the same origin.

### Returns
A `str` of `len` bytes.

### Cost
Constant time.

### Example
```nex check
fn same(s: str) -> str {
    return s[..]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&s[..]` | `sv` | No difference in result |

## s[^n..] {status=checks group="Slicing"}
```sig
s[^n..] -> str
```
Borrows the last `n` bytes of the text.

A from-end bound counts from `len` in bytes, and may be used at either end of a range. The offset it names must still be a character boundary. From-end bounds are Prototype.

### Parameters
- `n`: bytes counted from the end.

### Returns
A `str` with the origin of `s`.

### Traps
Traps when the range is out of bounds or starts inside a character.

### Cost
Constant time. Shared loan.

### Example
```nex check
fn extension(name: str) -> str {
    if name.len < 4 {
        return ""
    }
    return name[^4..]
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `&s[s.len() - n..]` | `sv.substr(sv.size() - n)` | Neither has from-end syntax |

## from_utf8 {status=proposed group="Converting"}
```sig
static fn from_utf8(bytes: View<u8>) -> str throws(Utf8Error)
```
Checks that bytes are UTF-8 and returns them as text.

It copies nothing. The result borrows the bytes. `Utf8Error` is `invalid(usize)` or `incomplete(usize)`, each with the offset of the first bad byte; `incomplete` means the input ended inside a character, so a reader of chunks can keep the tail.

### Parameters
- `bytes`: the input.

### Returns
A `str` over the same bytes.

### Errors
`Utf8Error.invalid(offset)` or `Utf8Error.incomplete(offset)`.

### Cost
Validation may scan the whole input, with no allocation. No copy.

### Example
```nex
fn line_length(bytes: View<u8>) -> usize throws(Utf8Error) {
    let text = str.from_utf8(bytes)?
    return text.len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `std::str::from_utf8(bytes)` | none | `std::string_view` does not check encoding |

## == {status=proposed group="Comparing"}
```sig
s == t -> bool
```
Compares the bytes of two strings for equality.

The work is linear and allocates nothing. There is no normalization or locale, so two spellings of one accented letter differ. `!=` is its negation. Today `==` on `str` is rejected.

### Parameters
- `s`, `t`: the texts.

### Returns
Whether the bytes are equal.

### Cost
Linear in the length, with no allocation.

### Example
```nex fails=NX0404
fn is_get(word: str) -> bool {
    return word == "GET"
}
```
This is the diagnostic today. The proposal accepts this program.

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s == t` | `s == t` | Both compare bytes |

## < {status=proposed group="Comparing"}
```sig
s < t -> bool
```
Orders two strings by their bytes.

Byte order, with no locale. The proposal names `<`; it does not say whether `<=`, `>` and `>=` follow. The reference says `str` is not `Ordered` today.

### Parameters
- `s`, `t`: the texts.

### Returns
Whether `s` sorts before `t` in byte order.

### Cost
Linear, with no allocation.

### Example
```nex fails=NX0404
fn before(a: str, b: str) -> bool {
    return a < b
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s < t` | `s < t` | Byte order in Rust; C++ compares `char` units |

## slice {status=proposed group="Slicing"}
```sig
fn slice(start: usize, end: usize) -> Option<str> from self
```
Borrows `[start, end)`, or returns `.none` where `s[start..end]` would trap.

That covers reversed or out-of-range bounds and offsets inside a character.

### Parameters
- `start`: first byte included.
- `end`: first byte excluded.

### Returns
`.some(text)` or `.none`.

### Cost
Constant time, with no copy. Shared loan.

### Example
```nex
fn tag(line: str) -> usize {
    return match line.slice(0, 3) {
        .some(t) => t.len,
        .none    => 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.get(start..end)` | none | `substr` does not check boundaries |

## find {status=proposed group="Searching"}
```sig
fn find(text: str) -> Option<usize>
```
Returns the byte offset of the first occurrence of `text`.

`find("")` is `.some(0)`. The offset is a plain number that borrows nothing, so the owner can change after it is read.

### Parameters
- `text`: what to look for.

### Returns
`.some(offset)` or `.none`.

### Cost
The search time is not specified, with no allocation.

### Example
```nex
fn key(line: str) -> str {
    return match line.find("=") {
        .some(at) => line[..at],
        .none     => line,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.find(text)` | `sv.find(text)` | C++ returns `npos` for absence |

## find_last {status=proposed group="Searching"}
```sig
fn find_last(text: str) -> Option<usize>
```
Returns the byte offset of the last occurrence of `text`.

Use it to cut at the last separator, which a pattern cannot do. The result for an empty `text` is not specified.

### Parameters
- `text`: what to look for.

### Returns
`.some(offset)` or `.none`.

### Cost
Not specified, with no allocation.

### Example
```nex
fn file_size(line: str) -> str {
    return match line.find_last(" ") {
        .some(at) => line[at + 1..],
        .none     => line,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.rfind(text)` | `sv.rfind(text)` | C++ returns `npos` |

## starts_with {status=proposed group="Searching"}
```sig
fn starts_with(text: str) -> bool
```
Tests whether the string begins with `text`.

To remove a prefix, test with this and then slice. The result for an empty `text` is not specified.

### Parameters
- `text`: the expected prefix.

### Returns
Whether the string begins with it.

### Cost
Not specified, with no allocation.

### Example
```nex
fn body(line: str) -> str {
    if line.starts_with("GET ") {
        return line[4..]
    }
    return line
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.starts_with(text)` | `sv.starts_with(text)` | Same idea |

## ends_with {status=proposed group="Searching"}
```sig
fn ends_with(text: str) -> bool
```
Tests whether the string ends with `text`.

The result for an empty `text` is not specified.

### Parameters
- `text`: the expected suffix.

### Returns
Whether the string ends with it.

### Cost
Not specified, with no allocation.

### Example
```nex
fn is_nex(name: str) -> bool {
    return name.ends_with(".nex")
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.ends_with(text)` | `sv.ends_with(text)` | Same idea |

## trim {status=proposed group="Slicing"}
```sig
fn trim() -> str from self
```
Returns the text without ASCII whitespace at both ends.

The result borrows the original. Only ASCII whitespace is removed; which characters count is not listed. ASCII-only trimming is still an open question. There is no `trim_start` or `trim_end`.

### Returns
A `str` that is a part of the original.

### Cost
Not specified beyond borrowing, with no allocation.

### Example
```nex
fn width(line: str) -> usize {
    return line.trim().len
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.trim_ascii()` | none | Rust's `trim` removes Unicode whitespace |

## split {status=proposed group="Iterating"}
```sig
for part in s.split(separator)
```
Visits the parts of the text between separators.

It exists only after `in`: there is no iterator object, and parts cannot be collected, so store offsets. It always yields at least one part. Each part borrows `s`. An empty separator traps.

### Parameters
- `separator`: the text to cut at. Its type is not written; it is a `str`.

### Returns
Nothing as a value. The loop binds each part as a `str`.

### Traps
Traps on an empty separator.

### Cost
No allocation. Scan time is not specified.

### Example
```nex
fn fields(line: str) -> usize {
    var n: usize = 0
    for part in line.split(",") {
        n += 1
    }
    return n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.split(sep)` | `sv \| std::views::split(sep)` | Rust and C++ return objects you can keep |

## lines {status=proposed group="Iterating"}
```sig
for line in s.lines()
```
Visits each line of the text.

A line ends at `\n` or `\r\n`, and there is no extra empty line at the end. It exists only after `in`. The text is borrowed for the loop, so it cannot be changed inside it.

### Returns
Each line as a `str` without its line ending.

### Cost
No allocation. Scan time is not specified.

### Example
```nex
fn longest(text: str) -> usize {
    var best: usize = 0
    for line in text.lines() {
        let len = line.trim().len
        if len > best {
            best = len
        }
    }
    return best
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.lines()` | `sv \| std::views::split('\n')` | C++ keeps a trailing `\r` |

## chars {status=proposed group="Iterating"}
```sig
for i, c in s.chars()
```
Visits each Unicode scalar value with its byte offset.

`c` is a `u32` and `i` is the byte offset where it begins. `for c in s.chars()` also works. It exists only after `in`. A `u32` with `'a'` literals is the recommendation over a `char` type, and is still open.

### Returns
For each character, the offset and the scalar value.

### Cost
No allocation. Decoding time is not specified.

### Example
```nex
fn spaces(s: str) -> usize {
    var n: usize = 0
    for i, c in s.chars() {
        if c == 32 {
            n += 1
        }
    }
    return n
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.char_indices()` | none | C++23 has no UTF-8 decoding in the standard library |

## print(s) {status=checks group="Output"}
```sig
print(value: str)
```
Writes a string to the output.

`print` is a prelude function that takes one value of an integer type, `bool`, `str` or a payload-free enum. It returns `void`. A `String` argument is outside the stubs today. How the output is encoded or terminated is not specified. Formatting with `f"..."` is proposed.

### Parameters
- `value`: the text.

### Cost
Not specified.

### Example
```nex check
fn main() {
    print("hello")
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `println!("{s}")` | `std::println("{}", s)` | Nex `print` takes one value and no format string today |
