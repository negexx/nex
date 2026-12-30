# Error handling: Nex, Rust, C++ and Zig (28 Dec 2026, repo at a0de373)

## Verdict
**Rust has the best design overall.** It stays first under every weighting I tried, except ones that put most of the weight on clarity.

| Rank | Nex's goals | General systems programming |
|---|---|---|
| 1 | Rust | Rust |
| 2 | Nex, as a design | Zig |
| 3 | Zig | Nex, as a design. Today it is not a usable option |
| 4 | C++ `std::expected` | C++ `std::expected` |
| 5 | C++ exceptions | C++ exceptions |

- **Nex and Zig are a statistical tie** (3.73 and 3.77). Nex goes ahead on its own goals only because Zig fails two gates.
- **Nex is best on one criterion, clarity for the reader.** It loses to Rust mainly on combining error types.
- **It depends in one case:** exceptions suit large C++ applications where errors are rare, handled far away, and can happen in constructors. My scores do not favour that use.

## Gates
Same five gates for all. "Safe code" means ordinary code for C++ and Zig, which have no enforced safe subset. "Frontend independence" means errors can be checked without code generation.

| Gate | Nex (design) | Rust | Zig | `expected` | Exceptions |
|---|---|---|---|---|---|
| Safety | Pass | Pass | **Fail**: a wrong `catch unreachable` is only checked in debug and safe builds | **Fail**: `*r` on an error is undefined behaviour | Pass for the mechanism only |
| Cleanup | Pass | Pass (`Drop`) | **Fail**: `defer`/`errdefer` are manual, so one can be forgotten | Pass with RAII | Pass if caught. With no handler, unwinding is implementation-defined |
| Visible cost | Pass | Pass, with a note: `?` can run a converting `From` that allocates | Pass | Pass | **Fail**: calls that may throw are unmarked |
| No mandatory runtime | Pass | Pass (`Result` itself) | Pass | Pass | **Fail**: needs an unwinder and exception storage |
| Frontend independence | Pass | Pass | Pass | Pass | Pass |

- The gates encode Nex's goals. For the general ranking I used them as information, not as vetoes.
- The frontend row, and the runtime row outside C++ exceptions, are my judgment.
- Nex's passes come from the specification and checker. I inspected its intermediate code: the open file is dropped on the parse-error and allocation-error paths, and not again after `close`. I did not run a Nex program, because this `nex.exe` has no native backend.

## Scores (1 to 5, my judgment)

| Criterion | Weight | Rust | Zig | Nex | `expected` | Exceptions |
|---|---|---|---|---|---|---|
| Need | 3 | 5 | 4 | 4 | 3 | 3 |
| Clarity | 3 | 4 | 4 | **5** | 3 | 1 |
| Cost | 2 | 4 | 4 | unknown | 4 | 2 |
| Interaction | 2 | 4 | 3 | 3 | 3 | 3 |
| Ease and diagnostics | 2 | 4 | 4 | 3 | 2 | 3 |
| Expressiveness | 1 | 5 | 3 | 2 | 4 | 4 |
| **Total** | | **4.31** | **3.77** | **3.73** | **3.08** | **2.46** |

Nex's cost is left out because nothing has been measured. A cost score of 2 to 5 would give it 3.46 to 3.92.

**Sensitivity**
- **General weights** (3, 2, 2, 3, 2, 2 in table order): Rust 4.36, Zig 3.64, Nex 3.42, `expected` 3.14, exceptions 2.71.
- **Random weights** (20,000 sets): Rust is first in 99.6%. Zig beats Nex in 89%.
- **Every score moved by -1, 0 or +1** (document weights): Rust is first in 77%. Zig beats Nex in 60%, so treat second place as open.
- **Nearly half the weight on clarity:** Nex passes Rust, 4.27 to 4.15.

## Best and worst of each

| | Best | Worst |
|---|---|---|
| **Rust** | `?` with `From`: write the conversion once, then every call site is short. Errors carry data | The conversion is invisible at the call. An ignored `Result` is only a warning. Ordinary allocation failure aborts by default; `try_reserve` is stable, `Box::try_new` is not |
| **Zig** | Error sets merge with `\|\|` and widen automatically. `error.OutOfMemory` is an ordinary error. Error return traces | Errors carry no data. Cleanup is manual. Inferred sets do not work with recursion and can differ by target |
| **Nex** | `throws(E)` in the signature, no hidden conversion, and an unhandled result is a compile error | Error types must match exactly, so each fallible call that crosses types needs its own `catch` block |
| **`expected`** | Ordinary values, typed errors, no unwinding | No propagation operator. `[[nodiscard]]` is up to each library |
| **Exceptions** | Shortest code on the success path. Works in constructors and operators | Failure is absent from the signature and the call |

## Same program in four languages
Open a file, parse a header, allocate, and release the file on every path.

**Rust** (compiled and run; all but the allocation error exercised). It also needs three one-line `From` impls.
```rust
enum LoadError { Io(io::Error), Parse(ParseError), Alloc(TryReserveError) }

fn load(path: &str) -> Result<Vec<u8>, LoadError> {
    let mut file = File::open(path)?;
    let mut header = [0u8; 2];
    let n = file.read(&mut header)?;
    let count = parse_count(&header[..n])?;
    let mut out = Vec::new();
    out.try_reserve_exact(count)?;
    out.resize(count, 0);
    file.read_exact(&mut out)?;
    Ok(out)
}
```

**Nex** (accepted by `nex check`, not run). Only `File.open` and `close` exist today, so the header is passed in.
```nex
enum LoadError { io(IoError), parse(ParseError), alloc(AllocError) }

fn load(path: str, header: View<u8>, edit out: Buffer<u8>) -> usize throws(LoadError) {
    let file = File.open(path) catch |e| { throw .io(e) }
    let count = parse_count(header) catch |e| { throw .parse(e) }
    out.try_reserve(count) catch |e| { throw .alloc(e) }
    file.close() catch |e| { throw .io(e) }
    return count
}
```

**C++** (both versions compiled and run; allocation error not exercised)
```cpp
// Exceptions
std::vector<unsigned char> load(const char* path) {
    File f{std::fopen(path, "rb")};               // unique_ptr with a closing deleter
    if (!f) throw Io("open");
    unsigned char h[2];
    auto n = std::fread(h, 1, 2, f.get());
    std::vector<unsigned char> out(parse_count({h, n}));   // may throw Parse or bad_alloc
    if (std::fread(out.data(), 1, out.size(), f.get()) != out.size()) throw Io("read");
    return out;
}

// std::expected: the middle steps
auto count = parse_count({h, n});
if (!count) return std::unexpected(count.error());
try { out.resize(*count); }
catch (const std::bad_alloc&) { return std::unexpected(AllocError{}); }
```

**Zig** (sketch, not compiled: Zig is not installed. The file calls are placeholders)
```zig
const ParseError = error{ BadMagic, Truncated };
const LoadError = ParseError || IoError || error{OutOfMemory};

fn load(gpa: Allocator, path: []const u8) LoadError![]u8 {
    const file = try openFile(path);
    defer file.close();
    var header: [2]u8 = undefined;
    const n = try file.read(&header);
    const count = try parseCount(header[0..n]);   // cannot say how short the input was
    const out = try gpa.alloc(u8, count);
    errdefer gpa.free(out);                       // forgetting this leaks
    try file.readAll(out);
    return out;
}
```

## Measured
Three non-inlined calls deep, clang 23.1.7 `-O2`, best of 7, run twice on this machine. It is a microbenchmark, so only the order of magnitude matters. It covers C++ only.

| | Success | Error |
|---|---|---|
| Exceptions | 3.2 to 3.4 ns | about 2,350 ns |
| `expected` | 4.2 to 4.3 ns | about 10 ns |

## What Nex should copy
1. **Declared error conversion, from Rust.** This is the biggest gap. Let an enum case opt in to wrapping another error, so `?` works across types. Declaring it on the enum keeps it findable. Zig-style merging is the alternative, but it fits poorly with errors that carry data.
2. **Error return traces, from Zig.** I found no equivalent in the Nex documents I read. Zig has them on by default only in debug builds.
3. **Failure-injecting allocator for tests, from Zig** (`FailingAllocator`). It suits Nex's rule that allocation failure is recoverable.

## What Nex should avoid
- Hidden or allocating conversions inside `?`.
- Unmarked propagation, as with C++ exceptions.
- Unchecked access to the success value, as with `*r`.
- Error values that cannot carry data. Nex already allows them.

**Keep** `throws(E)`, the hard error on unhandled results, and lazy `catch`.

## Nex problems found on the way
- **An error can still vanish silently.** Passing a `Result` to a function that ignores its read parameter, or storing it in a struct nobody reads, passes `nex check`. Passing or storing counts as handling by specification.
- **Owned data inside an error cannot be taken out by `match` today** (`NX0210`). ADR 0021 ruling 12 decides the fix; it is not implemented.
- **The docs are incomplete or disagree.** `catch |e| match e { ... }` is accepted, but the errors page shows only block forms after `|err|`. That page also says no native code exists yet, while the `File` page says `nex build` compiles `File` code.

**Verdict on Nex's design: Revise**, by adding declared conversion. That change could take it clearly past Zig, but I have not tested it. **I would change my mind** if real Nex programs rarely cross error types, or if its unmeasured costs turn out poor.

## Evidence limits
- Checked against official docs: Rust's `?`, `must_use` and allocation behaviour; Zig 0.17.1 errors; C++ `expected` and `throw`. Some long pages were read in part.
- Less certain: Zig's lack of error data rests on forum threads and my own knowledge. The reference pages I read do not address it.
- C++ has a proposed propagation operator (P2561). I found no sign it was adopted.
- Local probes: rustc 1.97.1 and clang 23.1.7 with Microsoft's library. Rust and C++ both only warned on an ignored result.
- I did not read `docs/reviews/`, and I did not edit the repository.

Probes and the sensitivity script (`sens.py`) are in `C:\Users\dagda\AppData\Local\Temp\claude\s\623838590575\scratchpad\compare`.

Sources: [Rust operators](https://doc.rust-lang.org/reference/expressions/operator-expr.html), [Rust Result](https://doc.rust-lang.org/std/result/), [Rust Vec](https://doc.rust-lang.org/std/vec/struct.Vec.html), [Rust allocation errors](https://doc.rust-lang.org/std/alloc/fn.handle_alloc_error.html), [Zig 0.17.1](https://ziglang.org/documentation/0.17.1/), [std::expected](https://en.cppreference.com/w/cpp/utility/expected), [C++ throw](https://en.cppreference.com/w/cpp/language/throw), [libstdc++ nodiscard change](https://gcc.gnu.org/pipermail/libstdc++-cvs/2026q1/044386.html), [P2561](https://wg21.link/p2561), [Zig error data thread](https://ziggit.dev/t/allow-returning-a-value-with-an-error/7746)
