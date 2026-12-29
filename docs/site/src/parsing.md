---
title: Parsing
module: Text
status: proposed
summary: Integer parsing by type, and `f"..."` patterns that read a line the way formatting writes it.
order: 30
---
Parsing turns text into values. The proposal gives every integer type a `parse` function, as in `u64.parse(text)`, and lets a `match` arm use an `f"..."` pattern to split a line into parts. Both work on `str`.

A pattern is the mirror of [formatting](formatting.md): the literal text must appear in the subject, and each hole takes what lies between.

Nothing on this page is built. `nex check` rejects it today.

## Choosing

Use a pattern when a line has fixed separators and you want the arms tried in order. Use `find` and `parse` when you need to know why a line failed, because a failed match does not say. A pattern cuts at the first separator. For the last one, use `find_last`. `find` and `find_last` belong to the string types and are not described here.

## Encoding errors

Invalid input can enter only as bytes. `Utf8Error` reports the offset of the first bad byte. The `incomplete` case means the input ended inside a character, so a chunked reader can keep the tail and add the next chunk. The parsing proposal declares the enum and does not name the function that returns it.

## Performance

The figures come from Rust stand-ins, not from Nex, on one pinned CPU of an AMD Ryzen 5 5600. Lower is better. Timings are noisy.

| Digits | Rust `parse` | C++ `from_chars` | Eight at a time | SSE4.1 |
|---|---|---|---|---|
| 1 to 3 | 6.6 ns | 5.1 ns | 3.7 ns | 3.4 ns |
| 1 to 5 | 7.8 ns | 5.9 ns | 5.5 ns | 3.4 ns |
| 5 to 10 | 9.9 ns | 8.2 ns | 6.0 ns | 3.5 ns |
| 1 to 20 | 13.1 ns | 17.2 ns | 8.4 ns | 4.5 ns |

| Pattern case | Rust idiomatic | Rust tuned | C++ `string_view` | Nex stand-in, search call | Nex stand-in, inline AVX2 |
|---|---|---|---|---|---|
| Four short arms | 22.6 ns | not measured | 16.3 ns | 12.4 ns | 10.5 ns |
| Access log, seven holes | 173.0 ns | 103.6 ns | 81.9 ns | 45.7 ns | 49.9 ns |

Whether patterns also work in an `if` is open.

## parse {status=proposed group="Numbers"}
```sig
static fn parse(text: str) -> T throws(ParseError)
```
Reads the whole text as a decimal integer of type `T`.

Every integer type has it. The text is digits, with a leading `-` for signed types. A `+`, spaces, `_` and a `0x` prefix are not accepted, and no trailing characters are left over. Which error a `-` gives on an unsigned type is not specified.

### Parameters
- `text`: the complete number.

### Returns
The value of type `T`.

### Errors
`ParseError.empty`, `ParseError.invalid` or `ParseError.out_of_range`.

### Cost
No allocation is implied, since the input is a view and the result is a scalar. The proposal gives no cost rule. See the stand-in table above.

### Example
```nex
fn port(text: str) -> u16 throws(ParseError) {
    return u16.parse(text)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `text.parse::<u16>()` | `std::from_chars(first, last, value)` | Rust accepts a leading `+`. C++ stops at the first bad character, so the caller checks the end pointer |

## parse_radix {status=proposed group="Numbers"}
```sig
static fn parse_radix(text: str, radix: u32) -> T throws(ParseError)
```
Reads the whole text as an integer of type `T` in the given base.

The valid range of `radix`, the letter digits and what happens for an invalid radix are not specified. Because `0x` is not accepted by `parse`, strip the prefix yourself before calling this.

### Parameters
- `text`: the digits.
- `radix`: the base, for example 16.

### Returns
The value of type `T`.

### Errors
`ParseError`. An invalid digit for the base is expected to be `invalid`, but the proposal does not spell the cases out per error.

### Cost
Not specified.

### Example
```nex
fn color(text: str) -> u32 throws(ParseError) {
    return u32.parse_radix(text, 16)?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `u32::from_str_radix(text, 16)` | `std::from_chars(first, last, value, 16)` | Rust panics on a radix outside 2 to 36. For C++ it is a precondition |

## ParseError.empty {status=proposed group="ParseError"}
```sig
enum ParseError { empty, invalid, out_of_range }
```
The text given to `parse` had no characters.

The enum has these three cases and no payload. It reports no position. Match it with `catch` or `match`.

### Example
```nex
fn or_zero(text: str) -> u32 {
    return u32.parse(text) catch 0
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `IntErrorKind::Empty` | `std::errc::invalid_argument` | C++ does not separate empty from bad input |

## ParseError.invalid {status=proposed group="ParseError"}
```sig
ParseError.invalid
```
The text held a character that does not fit an integer of this form.

A space, `+`, `_` or `0x` prefix is not accepted by `parse`. The error carries no offset.

### Example
```nex
fn check(text: str) {
    match u8.parse(text) {
        .ok(n)    => print(n),
        .err(err) => print(err),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `IntErrorKind::InvalidDigit` | `std::errc::invalid_argument`, or an end pointer short of the end | C++ reports trailing text through the pointer, not an error |

## ParseError.out_of_range {status=proposed group="ParseError"}
```sig
ParseError.out_of_range
```
The digits are well formed but the value does not fit the target type.

`u8.parse("256")` is an example. Too large and too small share this case.

### Example
```nex
fn byte(text: str) -> u8 throws(ParseError) {
    return u8.parse(text)?     // "256" throws out_of_range
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `IntErrorKind::PosOverflow` and `NegOverflow` | `std::errc::result_out_of_range` | Rust separates the two directions |

## Utf8Error.invalid {status=proposed group="Utf8Error"}
```sig
enum Utf8Error { invalid(usize), incomplete(usize) }
```
Carries the offset of the first byte that is not valid UTF-8.

### Parameters
- The `usize` payload: byte offset of the first bad byte.

### Example
```nex
fn bad_offset(err: Utf8Error) -> usize {
    match err {
        .invalid(at)    => return at,
        .incomplete(at) => return at,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `Utf8Error::valid_up_to()` with `error_len() == Some(_)` | No standard UTF-8 validator | Rust also gives the length of the bad sequence |

## Utf8Error.incomplete {status=proposed group="Utf8Error"}
```sig
Utf8Error.incomplete(usize)
```
The input ended inside a character.

The offset marks the first bad byte, so a chunked reader can keep the bytes from there and join them to the next chunk.

### Parameters
- The `usize` payload: byte offset where the unfinished character starts.

### Example
```nex
fn keep_from(err: Utf8Error, len: usize) -> usize {
    match err {
        .incomplete(at) => return len - at,
        .invalid(_)     => return 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `error_len() == None` | No standard UTF-8 validator | Rust uses an optional length where Nex uses a second case |

## match pattern {status=proposed group="Patterns"}
```sig
f"literal {hole} literal" => expression
```
A `match` arm that reads a `str` and succeeds when the literal text appears in order.

Arms are tried in order, so put the specific ones first. A failed match does not say why. The match is one pass over the subject, with no backtracking and no allocation.

### Parameters
- The subject of the `match`: a `str`.

### Returns
The value of the matching arm. Hole bindings are available in the arm.

### Cost
One pass, no allocation. Text holes are views into the subject, so they hold a loan on it.

### Example
```nex
fn route(line: str) {
    match line {
        f"GET {url} {status: u16}" => request(url, status),
        f"#{_}"                    => {},
        f"{key}={value}"           => setting(key, value),
        _                          => unknown(line),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `strip_prefix`, `split_once`, then `parse` | `starts_with`, `find`, `substr`, `std::from_chars` | Neither language has a built-in string pattern of this kind |

## text hole {status=proposed group="Patterns"}
```sig
{name}
```
A hole with no type binds a `str` view into the subject.

It ends at the first place where the following literal text appears. The last hole takes the rest of the subject. An empty match is not ruled out by the proposal. Nothing is copied.

### Returns
A `str` borrowed from the subject.

### Cost
No allocation or copy.

### Example
```nex
fn setting_line(line: str) {
    match line {
        f"{key}={value}" => setting(key, value),
        _                => {},
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `line.split_once('=')` | `line.find('=')` and `substr` | Rust's `split_once` also cuts at the first separator |

## typed hole {status=proposed group="Patterns"}
```sig
{name: u16}
```
A hole with an integer type parses its text with the rules of `parse`.

Any integer type works. Bad digits or an out-of-range value make the arm not match, and the next arm is tried. No error value is produced.

### Returns
An integer of the named type, bound to `name`.

### Cost
No allocation. One parse of the captured text.

### Example
```nex
fn status_of(line: str) -> u16 {
    match line {
        f"HTTP/1.1 {code: u16} {_}" => return code,
        _                           => return 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `s.parse::<u16>().ok()?` | `std::from_chars` with an end check | Failure falls through to the next arm instead of returning early |

## ignored hole {status=proposed group="Patterns"}
```sig
{_}
```
A hole that is matched and not bound.

It follows the same ending rule as other holes, so `f"#{_}"` matches any line that starts with `#`.

### Cost
No binding and no parse.

### Example
```nex
fn is_comment(line: str) -> bool {
    match line {
        f"#{_}" => return true,
        _       => return false,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `line.starts_with('#')` | `line.starts_with('#')` | Same test |

## end of a hole {status=proposed group="Patterns"}
```sig
{a}SEPARATOR{b}
```
A hole ends at the first place the following literal text appears, and two holes with nothing between them are a compile error.

There is no backtracking: the first occurrence is final, even if a later one would let the rest of the pattern match. For the last separator, split with `find_last` instead.

### Example
```nex
fn split_header(line: str) {
    match line {
        f"{name}: {rest}" => setting(name, rest),     // "a: b: c" gives name "a", rest "b: c"
        _                 => {},
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `split_once(": ")` | `find(": ")` | Regular expression engines backtrack. These methods and Nex patterns do not |

## wildcard arm {status=proposed group="Patterns"}
```sig
_ => expression
```
A `match` with `f` patterns must have a `_` arm.

A string has unlimited values, so patterns cannot cover them all.

### Example
```nex
fn handle(line: str) {
    match line {
        f"PING {id: u32}" => print(id),
        _                 => unknown(line),
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `_ =>` in `match` | `default:` or a final `else` | C++ `switch` does not work on strings at all |
