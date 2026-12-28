# Parsing

**Status:** proposed, not implemented · **Rating:** not rated. It is not approved until it has been measured and optimized for speed and memory. Nothing here binds the project unless an accepted decision record says so.

## What it is

Integers are parsed by their type, `u64.parse(text)`, and an `f"..."` in a `match` arm reads a line the way [formatting](formatting.md) writes it. Both work on [`str`](string.md). Stand-ins have been [measured](#benchmarks).

## Nex

```nex
match line {
    f"GET {url} {status: u16}" => request(url, status),
    f"#{_}"                    => {},
    f"{key}={value}"           => setting(key, value),
    _                          => unknown(line),
}
```

## Rust

```rust
fn request(line: &str) -> Option<(&str, u16)> {
    let (url, status) = line.strip_prefix("GET ")?.split_once(' ')?;
    Some((url, status.parse().ok()?))
}
```

## C++23

```cpp
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

std::optional<std::pair<std::string_view, std::uint16_t>> request(std::string_view line) {
    if (!line.starts_with("GET ")) return std::nullopt;
    line.remove_prefix(4);
    const auto at = line.find(' ');
    if (at == line.npos) return std::nullopt;
    std::uint16_t status{};
    const auto digits = line.substr(at + 1);
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), status);
    if (error != std::errc{} || end != digits.data() + digits.size()) return std::nullopt;
    return std::pair{line.substr(0, at), status};
}
```

## Design

### Numbers and bytes

```text
every integer type T
    static fn parse(text: str) -> T throws(ParseError)
    static fn parse_radix(text: str, radix: u32) -> T throws(ParseError)
enum Utf8Error { invalid(usize), incomplete(usize) }    offset of the first bad byte
enum ParseError { empty, invalid, out_of_range }
```

- `parse` takes the whole text: digits, with `-` for signed types. No `+`, spaces, `_` or `0x`.

- Invalid input enters only as bytes. `incomplete` means the input ended inside a character, so a chunked reader can keep the tail.

### Reading text with patterns

An `f"..."` in a `match` arm reads text the way it writes it.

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

## Measurements

### Benchmarks

Source is in [bench/text](../../../../bench/text); `full.txt` summarizes three launches. **No Nex compiler takes part:** the "Nex" columns are Rust stand-ins that lower the code as a Nex compiler might. Medians of three launches, one pinned logical CPU of an AMD Ryzen 5 5600 on Windows, a machine in normal use. Lower is better. **Timings are noisy:** launches often differ by 30 to 60%. The substring search rows swing by 30% to 150% in many cases, so no conclusion is drawn from them here.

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

## Open

1. Whether patterns also work in an `if`.
