---
title: Formatting
module: Text
status: proposed
summary: A checked `f"..."` literal that is written straight into a String, a fixed buffer or the console.
order: 20
---
Formatting turns values into text. The proposal has one literal, `f"..."`, which the compiler checks and writes straight into its destination: a `String`, a fixed buffer or the console. Holes in braces name the values, so `f"Hello {name}"` reads the binding `name`.

An `f` literal is not a value. It can only be given to something that writes it: `append`, `print`, `format` or `format_into`. `let s = f"{path}"` is rejected in the proposal, so no `String` is ever built without a visible call.

A type joins formatting by declaring the built-in `Show` interface. The same literal syntax reads text in a `match` arm, see [parsing](parsing.md).

Nothing on this page is built. `nex check` rejects it today, and the reference leaves string interpolation out of the first grammar, with no cost is measured on Nex code.

## Spelling is not settled

The proposal documents contradict each other, and both forms are recorded here.

| Question | The formatting proposal (this page) | Feature sheets #75 to #77 |
|---|---|---|
| Write to a destination | `out.append(f"Hello {name}")?` | `write(out, "Hello {}", name)` |
| Build an owned string | `format(f"...")?` | `format(memory, "Hello {}", name)` |
| `format_into` result | `Option<str>`, `.none` if it does not fit | Returns a `usize` and throws |

The `f"..."` spelling and the rule that it is never a value are open. So is the surface of `TextOut`.

## Why a literal

One write method per type needs five calls and five `?` for one line. A `format("{}", x)` call needs variadic arguments. Interpolation that yields a `String` hides an allocation. The checked literal avoids all three.

## Cost

`print(f"...")` allocates nothing and builds no `String`. `format` allocates a new `String`. `format_into` writes into storage the caller owns. The only measurements are Rust stand-ins, not Nex: writing a point into a text took about 12 ns through a window in the destination, 29 to 49 ns through dynamic calls and 68 ns with Rust's `Display`. Appending a formatted line took 16 ns against 75 ns for Rust's `write!`. The proposal says these timings are noisy, with launches differing by 30 to 60%.

## Other string forms

`assert` and `comptime assert` take a plain string literal message and reject `f"..."`. The decided raw string forms `r"..."` and `"""` do not combine with `f"..."` yet (ADR 0021, ruling 28).

## f literal {status=proposed group="Literal"}
```sig
f"text {value:spec} text"
```
A checked literal that writes its text and the value of each hole into a destination.

A hole is `{name}` or `{name:spec}`. The documented examples use a name or a field (`{self.x}`) inside the braces. Whether other expressions are allowed, and how to write a literal brace, are not specified.

The literal is not a value. `let s = f"{path}"` is rejected. To get an owned string, call [format](#format).

### Parameters
- `value`: what to print. See [hole types](#hole-types).
- `spec`: optional width, zero fill, alignment and base. See the entries in the Holes group.

### Returns
Nothing. The destination receives the text.

### Cost
Writing needs no intermediate `String`. The literal is checked at compile time, unlike a runtime format string.

### Example
```nex
fn report(edit out: String, name: str, count: u32) throws(AllocError) {
    out.append(f"Hello {name}, {count} messages")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `format_args!("Hello {name}")` | `"Hello {}"` given to `std::format_to` | Rust captures names in a macro. C++ uses positional `{}` in a checked format string |

## String.append {status=proposed group="Destinations"}
```sig
edit fn append(f"...") throws(AllocError)
```
Writes a formatted literal onto the end of a `String`.

The call grows the string as needed, so it can fail with `AllocError`, and you handle that with `?`. The proposal does not say what the string holds after a failed append. Appending a plain `str` belongs to the `String` type.

### Parameters
- A `f"..."` literal.

### Errors
`AllocError` when the string cannot grow.

### Cost
May allocate to grow the string. No temporary string is built for the literal. The Rust stand-in lowers one line with one bounds check.

### Example
```nex
fn summary(edit out: String, path: str, count: u32, mask: u32) throws(AllocError) {
    out.append(f"{path}: {count:>6} files, {mask:08x}\n")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `write!(out, "{path}: {count:>6}")?` | `std::format_to(std::back_inserter(out), "{}: {:>6}", path, count)` | Rust and C++ abort or throw when the string cannot grow. Nex returns the error |

## print {status=proposed group="Destinations"}
```sig
fn print(f"...")
```
Writes a formatted literal to the console without building a `String`.

`print` exists in `nex check` today, but printing an `f` literal does not. The proposal writes to a built-in destination, `TextOut`. What `print` does when the write fails with `WriteError` is open. Whether it adds a newline is not specified.

### Parameters
- A `f"..."` literal.

### Returns
Nothing.

### Cost
Allocates nothing.

### Example
```nex
fn done(path: str) {
    print(f"{path} done")
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `println!("{path} done")` | `std::println("{} done", path)` | Rust panics if stdout fails, C++ throws. The Nex failure behaviour is open |

## format {status=proposed group="Destinations"}
```sig
fn format(f"...") -> String throws(AllocError)
```
Builds a new `String` from a formatted literal.

This is the only route that creates an owned string, and it is also the way to copy a `str`: `format(f"{path}")?`.

### Parameters
- A `f"..."` literal.

### Returns
A new `String` holding the formatted text.

### Errors
`AllocError` when the string cannot be allocated or grown.

### Cost
Allocates one owned string and writes into it. The number of allocations is not specified.

### Example
```nex
fn copy_path(path: str) -> String throws(AllocError) {
    return format(f"{path}")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `format!("{path}")` | `std::format("{}", path)` | Rust aborts on out of memory and C++ throws `std::bad_alloc`. Nex makes the caller handle it |

## format_into {status=proposed group="Destinations"}
```sig
fn format_into(edit dst: ViewMut<u8>, f"...") -> Option<str> from dst
```
Writes a formatted literal into fixed storage and returns the written text, or `.none` when it does not fit.

The result borrows `dst`, so `dst` cannot be changed or dropped while the `str` is in use. The proposal does not say what `dst` holds after `.none`. Sheets #75 to #77 give a different signature, see [the spelling section](#s-spelling-is-not-settled).

### Parameters
- `dst`: the bytes to write into. The caller owns them.
- A `f"..."` literal.

### Returns
`.some(text)` with a `str` view into `dst`, or `.none` when the text does not fit.

### Cost
No allocation. The result holds a loan on `dst`.

### Example
```nex
fn label(edit buffer: ViewMut<u8>, id: u32) -> usize {
    match format_into(edit buffer, f"id-{id}") {
        .some(text) => return text.len,
        .none       => return 0,
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `write!(&mut cursor, "id-{id}")` with `std::io::Cursor<&mut [u8]>` | `std::format_to_n(buf, n, "id-{}", id)` | Rust returns an error after a partial write. C++ truncates and reports the full length. Nex returns `.none` |

## TextOut.append {status=proposed group="Destinations"}
```sig
edit fn append(text: str) throws(WriteError)
edit fn append(f"...") throws(WriteError)
```
Writes a `str` or a formatted literal to the destination that a `show` method receives.

`TextOut` is a built-in destination: a `String`, a fixed buffer or the console. Writing to it, not to a `String`, keeps `print` free of allocation. Its exact surface is open, and only `append` is named. The cases of `WriteError` are not specified.

### Parameters
- `text`: a string slice, or a `f"..."` literal.

### Errors
`WriteError` when the destination cannot take the text.

### Cost
The call itself builds no string. The cost depends on the destination.

### Example
```nex
struct Name: Show {
    first: str

    fn show(edit out: TextOut) throws(WriteError) {
        out.append("Dr. ")?
        out.append(f"{self.first}")?
    }
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `f.write_str(s)` and `write!(f, ..)` on `fmt::Formatter` | `ctx.out()` written with `std::format_to` | Rust returns `fmt::Result`. C++ writes through an output iterator |

## Show.show {status=proposed group="Your own types"}
```sig
fn show(edit out: TextOut) throws(WriteError)
```
The one method of the built-in `Show` interface, which lets a type fill a hole.

`Show` is a declared interface. A type with a matching `show` method that does not declare `Show` cannot fill a hole. Declare it on the type, as `struct Point: Show`, or for a type declared elsewhere with `impl Show for Point`. ADR 0021 (ruling 37) restricts `impl` to types declared elsewhere.

`show` reads `self` and writes to `out`. It cannot change the value.

### Parameters
- `out`: the destination.

### Errors
`WriteError`. Pass it on with `?`.

### Cost
`print` of a `Show` type builds no `String`. In the Rust stand-ins, a window in the destination was faster than dynamic calls.

### Example
```nex
struct Point: Show {
    x: i32
    y: i32

    fn show(edit out: TextOut) throws(WriteError) {
        out.append(f"({self.x}, {self.y})")?
    }
}

fn place(edit out: String, p: Point) throws(AllocError) {
    out.append(f"at {p}")?      // "at (3, 4)" for x 3, y 4
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `impl std::fmt::Display for Point` | A `std::formatter<Point>` specialisation | C++ also has to parse the spec inside the formatter. Nex `show` takes no spec |

## hole types {status=proposed group="Holes"}
```sig
{integer} {bool} {str} {String} {enum} {Show type}
```
A hole accepts integers, `bool`, `str`, `String`, payload-free enums and any type that declares `Show`.

Floats are not in the list. Enums with payloads are not accepted unless they declare `Show`. The text printed for a `bool` or an enum case is not specified. A `Show` type prints whatever its `show` writes.

### Returns
The value is read, not moved.

### Cost
No allocation for the value. Printing a `Show` type calls its `show` method.

### Example
```nex
fn line(edit out: String, name: str, ok: bool, total: u64) throws(AllocError) {
    out.append(f"{name} {ok} {total}")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| Any type implementing `Display` | Any type with a `std::formatter` | Both include floats. The Nex list does not |

## width and right alignment {status=proposed group="Holes"}
```sig
{value:6}    {value:>6}
```
A width in the spec sets a field width, and `>` places the value at the right of it.

The proposal lists width and `>` as supported and shows only `{count:>6}`. It does not specify the default alignment, a fill character other than zero, or the behaviour when the value is wider than the field. It lists no `<` or `^`.

### Parameters
- The number after `:` or `>`: the field width.

### Cost
No allocation.

### Example
```nex
fn row(edit out: String, count: u32) throws(AllocError) {
    out.append(f"{count:>6} files")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `{count:>6}` | `{:>6}` | Both pad with spaces, never truncate, and also offer `<`, `^` and a custom fill |

## zero fill {status=proposed group="Holes"}
```sig
{value:08x}
```
A `0` before the width pads the field with zeros.

The documented example is `{mask:08x}`, eight hex digits. How zero fill treats a negative number, or a type that is not an integer, is not specified.

### Cost
No allocation.

### Example
```nex
fn mask_line(edit out: String, mask: u32) throws(AllocError) {
    out.append(f"{mask:08x}")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `{mask:08x}` | `{:08x}` | Both place the zeros after the sign |

## hex {status=proposed group="Holes"}
```sig
{value:x}
```
The `x` spec prints an integer in hexadecimal.

The proposal writes lower-case `x` only. An upper-case form and a `0x` prefix are not specified. The text for negative values is not specified.

### Cost
No allocation.

### Example
```nex
fn address(edit out: String, value: u64) throws(AllocError) {
    out.append(f"{value:x}")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `{value:x}` | `{:x}` | For a negative number Rust prints the two's complement bits and C++ prints a minus sign |

## binary {status=proposed group="Holes"}
```sig
{value:b}
```
The `b` spec prints an integer in binary.

A `0b` prefix and the text for negative values are not specified.

### Cost
No allocation.

### Example
```nex
fn flags(edit out: String, bits: u8) throws(AllocError) {
    out.append(f"{bits:b}")?
}
```

### In Rust and C++
| Rust | C++23 | Difference |
|---|---|---|
| `{bits:b}` | `{:b}` | Same spelling |
