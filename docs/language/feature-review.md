# Nex: 14 Keep, 7 P1 and 21 P2 features

> A review of proposed features, not a commitment. Only accepted ADRs bind the project.

Groups come from the V27 148-feature review (fixed plan). Keep means the existing behaviour stays. P1 means foundation work and P2 means follow-on work. Each example is written the same way in all three languages where the language allows it.

Nex snippets were run through nex check. A passing check does not mean it compiles to native code. Rust snippets were type-checked with rustc except the nightly allocator and slotmap ones. C++ snippets were syntax-checked with clang-cl except the modules and GoogleTest ones.

## Keep (14)

- #1 Exhaustive match
- #10 From-end indexing
- #11 Array spreads
- #55 Configuration structs
- #56 Named wrappers
- #58 Ordinary builders
- #63 Transparent ID aliases
- #64 Single-field ID structs
- #69 Private wrappers with checked constructors
- #80 Explicit startup initialization
- #86 Caller-owned memo table
- #108 Phantom type parameters
- #115 Explicit public re-exports
- #119 Built-in unit test blocks

## P1 (7)

- #8 @no_alloc
- #33 Built-in @derive
- #43 replace
- #72 Eager map insertion
- #90 Internal effect inference
- #124 Explicit allocator parameters
- #132 Zero-copy decoding of borrowed slices

## P2 (21)

- #2 Duration
- #3 Instant
- #4 nex explain
- #6 Explicit closures
- #29 Generational handles
- #31 Bounded compile-time calls
- #36 Equality operators
- #40 Import quick fixes
- #44 swap
- #46 items.swap(i, j)
- #54 Named optional parameters
- #59 Typestate builders
- #67 Compile-time range checks
- #75 Checked formatting to a writer
- #76 Formatting into fixed storage
- #77 Explicit owned formatting
- #78 Named interpolation inside format calls
- #93 Explain inferred effects
- #96 Automatic loop vectorization
- #97 Compile-time layout queries
- #123 Runtime assertion source context

## #1 Exhaustive match (Keep)

Every case of an enum must be handled. Passes nex check today

**Nex**

```nex
enum Lookup { found(u64), missing, unavailable }

fn code(result: Lookup) -> u8 {
    return match result {
        .found(_)    => 0,
        .missing     => 1,
        .unavailable => 2,
    }
}
```

**Rust**

```rust
enum Lookup { Found(u64), Missing, Unavailable }

fn code(result: Lookup) -> u8 {
    match result {
        Lookup::Found(_)    => 0,
        Lookup::Missing     => 1,
        Lookup::Unavailable => 2,
    }
}
```

**C++23**

```cpp
#include <cstdint>
#include <variant>
struct Found { std::uint64_t id; };
struct Missing {};
struct Unavailable {};
using Lookup = std::variant<Found, Missing, Unavailable>;

template <class... F> struct overloaded : F... { using F::operator()...; };

std::uint8_t code(Lookup result) {
    return std::visit(overloaded{
        [](Found)       { return std::uint8_t{0}; },
        [](Missing)     { return std::uint8_t{1}; },
        [](Unavailable) { return std::uint8_t{2}; },
    }, result);
}
```

C++ gets exhaustiveness from std::visit, not from the switch statement.

## #10 From-end indexing (Keep)

^1 is the last element. Passes nex check today

**Nex**

```nex
fn last(data: View<u8>) -> u8 {
    return data[^1]
}

fn without_checksum(data: View<u8>) -> View<u8> {
    return data[..^1]
}
```

**Rust**

```rust
fn last(data: &[u8]) -> u8 {
    data[data.len() - 1]
}

fn without_checksum(data: &[u8]) -> &[u8] {
    &data[..data.len() - 1]
}
```

**C++23**

```cpp
#include <cstdint>
#include <span>

std::uint8_t last(std::span<const std::uint8_t> data) {
    return data[data.size() - 1];            // unchecked: UB when empty
}

std::span<const std::uint8_t> without_checksum(std::span<const std::uint8_t> data) {
    return data.first(data.size() - 1);      // unchecked: UB when empty
}
```

Nex and Rust trap or panic on an empty input. C++ does not check.

## #11 Array spreads (Keep)

Build a fixed array from other fixed arrays. Passes nex check today

**Nex**

```nex
fn frame() -> [u8; 4] {
    let magic: [u8; 2] = [78, 88]
    let body: [u8; 1] = [7]
    return [..magic, ..body, 0]
}
```

**Rust**

```rust
fn frame() -> [u8; 4] {
    let magic: [u8; 2] = [78, 88];
    let body: [u8; 1] = [7];
    [magic[0], magic[1], body[0], 0]   // no spread syntax
}
```

**C++23**

```cpp
#include <array>
#include <cstdint>

std::array<std::uint8_t, 4> frame() {
    std::array<std::uint8_t, 2> magic{78, 88};
    std::array<std::uint8_t, 1> body{7};
    return {magic[0], magic[1], body[0], 0};   // no spread syntax
}
```

Neither Rust nor C++ has a spread for arrays.

## #55 Configuration structs (Keep)

Name the settings, give constant defaults. Passes nex check today

**Nex**

```nex
struct ConnectOptions {
    port: u16 = 443,
    retries: u8 = 2,
}

fn open(options: ConnectOptions) -> u16 {
    return options.port
}

fn demo() -> u16 {
    return open(ConnectOptions { retries: 5 })
}
```

**Rust**

```rust
struct ConnectOptions { port: u16, retries: u8 }

impl Default for ConnectOptions {
    fn default() -> Self { Self { port: 443, retries: 2 } }
}

fn open(options: ConnectOptions) -> u16 { options.port }

fn demo() -> u16 {
    open(ConnectOptions { retries: 5, ..Default::default() })
}
```

**C++23**

```cpp
#include <cstdint>

struct ConnectOptions {
    std::uint16_t port = 443;
    std::uint8_t retries = 2;
};

std::uint16_t open(ConnectOptions options) { return options.port; }

std::uint16_t demo() {
    return open({.retries = 5});
}
```

## #56 Named wrappers (Keep)

A short name for the common case, delegating to the full one. Passes nex check today

**Nex**

```nex
struct ConnectOptions { retries: u8 = 2 }

fn connect_with(port: u16, options: ConnectOptions) -> u16 {
    return port
}

fn connect(port: u16) -> u16 {
    return connect_with(port, ConnectOptions {})
}
```

**Rust**

```rust
#[derive(Default)]
struct ConnectOptions { retries: u8 }

fn connect_with(port: u16, options: ConnectOptions) -> u16 {
    port
}

fn connect(port: u16) -> u16 {
    connect_with(port, ConnectOptions::default())
}
```

**C++23**

```cpp
#include <cstdint>

struct ConnectOptions { std::uint8_t retries = 2; };

std::uint16_t connect_with(std::uint16_t port, ConnectOptions options) {
    return port;
}

std::uint16_t connect(std::uint16_t port) {
    return connect_with(port, {});
}
```

A pattern, not a language feature. Nex has no overloading or default arguments.

## #58 Ordinary builders (Keep)

Accumulate, then consume the builder to get one result. Passes nex check today

**Nex**

```nex
struct Sum {
    total: usize = 0,

    edit fn add(n: usize) {
        total += n
    }

    take fn finish() -> usize {
        return total
    }
}

fn demo() -> usize {
    var sum = Sum {}
    for i in 0..4 {
        sum.add(i)
    }
    return sum.finish()
}
```

**Rust**

```rust
#[derive(Default)]
struct Sum { total: usize }

impl Sum {
    fn add(&mut self, n: usize) {
        self.total += n;
    }

    fn finish(self) -> usize {
        self.total
    }
}

fn demo() -> usize {
    let mut sum = Sum::default();
    for i in 0..4 {
        sum.add(i);
    }
    sum.finish()
}
```

**C++23**

```cpp
#include <cstddef>
#include <utility>

struct Sum {
    std::size_t total = 0;

    void add(std::size_t n) {
        total += n;
    }

    std::size_t finish() && {
        return total;
    }
};

std::size_t demo() {
    Sum sum;
    for (std::size_t i = 0; i < 4; ++i) {
        sum.add(i);
    }
    return std::move(sum).finish();   // later use of sum still compiles
}
```

## #63 Transparent ID aliases (Keep)

A second name for the same type. It does not separate IDs. Passes nex check today

**Nex**

```nex
type UserId = u64
type OrderId = u64

fn find_user(id: UserId) -> u64 {
    return id
}

fn demo(order: OrderId) -> u64 {
    return find_user(order)     // accepted: same type
}
```

**Rust**

```rust
type UserId = u64;
type OrderId = u64;

fn find_user(id: UserId) -> u64 {
    id
}

fn demo(order: OrderId) -> u64 {
    find_user(order)     // accepted: same type
}
```

**C++23**

```cpp
#include <cstdint>
using UserId = std::uint64_t;
using OrderId = std::uint64_t;

std::uint64_t find_user(UserId id) {
    return id;
}

std::uint64_t demo(OrderId order) {
    return find_user(order);     // accepted: same type
}
```

## #64 Single-field ID structs (Keep)

Separate types for separate IDs. Passes nex check today

**Nex**

```nex
struct UserId { value: u64 }
struct OrderId { value: u64 }

fn find_user(id: UserId) -> u64 {
    return id.value
}

fn demo() -> u64 {
    let order = OrderId { value: 7 }
    return find_user(UserId { value: order.value })
}
```

**Rust**

```rust
struct UserId { value: u64 }
struct OrderId { value: u64 }

fn find_user(id: UserId) -> u64 {
    id.value
}

fn demo() -> u64 {
    let order = OrderId { value: 7 };
    find_user(UserId { value: order.value })
}
```

**C++23**

```cpp
#include <cstdint>
struct UserId { std::uint64_t value; };
struct OrderId { std::uint64_t value; };

std::uint64_t find_user(UserId id) {
    return id.value;
}

std::uint64_t demo() {
    OrderId order{7};
    return find_user(UserId{order.value});
}
```

find_user(order) is a type error in all three.

## #69 Private wrappers with checked constructors (Keep)

The only way to make the value checks it. Passes nex check today

**Nex**

```nex
pub struct Percentage {
    value: u8,

    pub static fn new(value: u8) -> Option<Percentage> {
        if value > 100 {
            return .none
        }
        return .some(Percentage { value: value })
    }

    pub fn get() -> u8 {
        return value
    }
}
```

**Rust**

```rust
pub struct Percentage {
    value: u8,
}

impl Percentage {
    pub fn new(value: u8) -> Option<Percentage> {
        if value > 100 {
            return None;
        }
        Some(Percentage { value })
    }

    pub fn get(&self) -> u8 {
        self.value
    }
}
```

**C++23**

```cpp
#include <cstdint>
#include <optional>

class Percentage {
    std::uint8_t value;
    explicit Percentage(std::uint8_t v) : value(v) {}

public:
    static std::optional<Percentage> make(std::uint8_t value) {
        if (value > 100) {
            return std::nullopt;
        }
        return Percentage{value};
    }

    std::uint8_t get() const {
        return value;
    }
};
```

## #80 Explicit startup initialization (Keep)

Load once in main and pass it down. No hidden global. Passes nex check today

**Nex**

```nex
struct Config { port: u16 }
enum ConfigError { missing }

fn load_config() -> Config throws(ConfigError) {
    return Config { port: 443 }
}

fn run(config: Config) { }

fn main() throws(ConfigError) {
    let config = load_config()?
    run(config)
}
```

**Rust**

```rust
struct Config { port: u16 }
#[derive(Debug)]
enum ConfigError { Missing }

fn load_config() -> Result<Config, ConfigError> {
    Ok(Config { port: 443 })
}

fn run(config: Config) {}

fn main() -> Result<(), ConfigError> {
    let config = load_config()?;
    run(config);
    Ok(())
}
```

**C++23**

```cpp
#include <cstdint>
#include <expected>

struct Config { std::uint16_t port; };
enum class ConfigError { missing };

std::expected<Config, ConfigError> load_config() {
    return Config{443};
}

void run(Config config) {}

int main() {
    auto config = load_config();
    if (!config) {
        return 1;
    }
    run(*config);
}
```

## #86 Caller-owned memo table (Keep)

The caller owns the cache as ordinary data. Passes nex check today

**Nex**

```nex
fn fib(n: usize, edit memo: [usize; 8]) -> usize {
    if n < 2 {
        return n
    }
    if memo[n] == 0 {
        let a = fib(n - 1, memo)
        let b = fib(n - 2, memo)
        memo[n] = a + b
    }
    return memo[n]
}

fn demo() -> usize {
    var memo: [usize; 8] = [0, 0, 0, 0, 0, 0, 0, 0]
    return fib(7, memo)
}
```

**Rust**

```rust
fn fib(n: usize, memo: &mut [usize; 8]) -> usize {
    if n < 2 {
        return n;
    }
    if memo[n] == 0 {
        let a = fib(n - 1, memo);
        let b = fib(n - 2, memo);
        memo[n] = a + b;
    }
    memo[n]
}

fn demo() -> usize {
    let mut memo = [0usize; 8];
    fib(7, &mut memo)
}
```

**C++23**

```cpp
#include <array>
#include <cstddef>
#include <cstdint>

std::size_t fib(std::size_t n, std::array<std::size_t, 8>& memo) {
    if (n < 2) {
        return n;
    }
    if (memo[n] == 0) {
        auto a = fib(n - 1, memo);
        auto b = fib(n - 2, memo);
        memo[n] = a + b;
    }
    return memo[n];
}

std::size_t demo() {
    std::array<std::size_t, 8> memo{};
    return fib(7, memo);
}
```

Today the Nex call site has no marker. ADR 0021 decides it will be written fib(n - 1, edit memo), not built yet.

## #108 Phantom type parameters (Keep)

One wrapper, many ID types. The tag is never stored. Passes nex check today

**Nex**

```nex
struct User {}
struct Order {}
struct Id<Tag> { value: u64 }

fn find_user(id: Id<User>) -> u64 {
    return id.value
}

fn demo() -> u64 {
    let id: Id<User> = Id { value: 7 }
    return find_user(id)
}
```

**Rust**

```rust
use std::marker::PhantomData;
struct User;
struct Order;
struct Id<Tag> { value: u64, tag: PhantomData<Tag> }

fn find_user(id: Id<User>) -> u64 {
    id.value
}

fn demo() -> u64 {
    let id: Id<User> = Id { value: 7, tag: PhantomData };
    find_user(id)
}
```

**C++23**

```cpp
#include <cstdint>
struct User {};
struct Order {};
template <class Tag> struct Id { std::uint64_t value; };

std::uint64_t find_user(Id<User> id) {
    return id.value;
}

std::uint64_t demo() {
    Id<User> id{7};
    return find_user(id);
}
```

Rust needs PhantomData. Nex and C++ do not.

## #115 Explicit public re-exports (Keep)

Offer one declaration through another module. Passes nex check today

**Nex**

```nex
// src/version.nex
pub fn version() -> i32 {
    return 1
}

// src/api.nex
pub import version.{version}

// src/main.nex
import api.{version}

fn main() -> i32 {
    return version()
}
```

**Rust**

```rust
mod version {
    pub fn version() -> i32 {
        1
    }
}

mod api {
    pub use crate::version::version;
}

use api::version;

fn main() {
    std::process::exit(version());
}
```

**C++23**

```cpp
// version.ixx
export module version;
export int version() {
    return 1;
}

// api.ixx
export module api;
export import version;   // whole module, not one name

// main.cpp
import api;

int main() {
    return version();
}
```

C++ modules can only re-export a whole module.

## #119 Built-in unit test blocks (Keep)

Tests live next to the code. Passes nex check today

**Nex**

```nex
fn double(n: u32) -> u32 {
    return n * 2
}

test "doubles a number" {
    expect.equal(double(4), 8)
}
```

**Rust**

```rust
fn double(n: u32) -> u32 {
    n * 2
}

#[test]
fn doubles_a_number() {
    assert_eq!(double(4), 8);
}
```

**C++23**

```cpp
#include <cstdint>
#include <gtest/gtest.h>   // third-party library

std::uint32_t twice(std::uint32_t n) {
    return n * 2;
}

TEST(Twice, DoublesANumber) {
    EXPECT_EQ(twice(4), 8u);
}
```

C++ has no built-in test blocks. nex check checks test blocks; nex test does not exist yet.

## #8 @no_alloc (P1)

The compiler proves a function never allocates, callees included. Not built: nex check rejects it

**Nex**

```nex
@no_alloc
fn checksum(data: View<u8>) -> u32 {
    var sum: u32 = 0
    for i in 0..data.len {
        sum += u32(data[i])
    }
    return sum
}
```

**Rust**

```rust
// No equivalent. Convention and review only.
fn checksum(data: &[u8]) -> u32 {
    let mut sum: u32 = 0;
    for i in 0..data.len() {
        sum += u32::from(data[i]);
    }
    sum
}
```

**C++23**

```cpp
#include <cstddef>
#include <cstdint>
#include <span>
// No equivalent. Clang has [[clang::nonallocating]] as an extension.
std::uint32_t checksum(std::span<const std::uint8_t> data) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < data.size(); ++i) {
        sum += data[i];
    }
    return sum;
}
```

## #33 Built-in @derive (P1)

Opt in to Copy, Ordered or Key. Not built: nex check rejects it

**Nex**

```nex
@derive(Copy)
@derive(Ordered)
struct Version {
    major: u32,
    minor: u32,
}

fn newer(a: Version, b: Version) -> bool {
    return a > b
}
```

**Rust**

```rust
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
struct Version {
    major: u32,
    minor: u32,
}

fn newer(a: Version, b: Version) -> bool {
    a > b
}
```

**C++23**

```cpp
#include <compare>
#include <cstdint>

struct Version {
    std::uint32_t major_;
    std::uint32_t minor_;
    auto operator<=>(const Version&) const = default;
};

bool newer(Version a, Version b) {
    return a > b;
}
```

In all three, the field order decides the comparison.

## #43 replace (P1)

Put a new owned value in, get the old one back. Not built: nex check rejects it

**Nex**

```nex
fn rotate(edit current: Buffer<u8>, take fresh: Buffer<u8>) -> Buffer<u8> {
    let old = replace(current, fresh)
    return old
}
```

**Rust**

```rust
fn rotate(current: &mut Vec<u8>, fresh: Vec<u8>) -> Vec<u8> {
    let old = std::mem::replace(current, fresh);
    old
}
```

**C++23**

```cpp
#include <cstdint>
#include <utility>
#include <vector>
using Bytes = std::vector<std::uint8_t>;

Bytes rotate(Bytes& current, Bytes fresh) {
    Bytes old = std::exchange(current, std::move(fresh));
    return old;
}
```

## #72 Eager map insertion (P1)

get_or_insert takes an already evaluated value. Not built: nex check rejects it

**Nex**

```nex
fn count(edit hits: Map<u32, u32>, key: u32) -> u32 {
    return hits.get_or_insert(key, 0)
}
```

**Rust**

```rust
use std::collections::HashMap;

fn count(hits: &mut HashMap<u32, u32>, key: u32) -> u32 {
    *hits.entry(key).or_insert(0)
}
```

**C++23**

```cpp
#include <cstdint>
#include <unordered_map>

std::uint32_t count(std::unordered_map<std::uint32_t, std::uint32_t>& hits,
                    std::uint32_t key) {
    return hits.try_emplace(key, 0).first->second;
}
```

Nex Map is itself not built yet, so the exact return type is my assumption.

## #90 Internal effect inference (P1)

A compiler analysis with no syntax of its own. The comments show what it would record. Code checks today, the analysis is not built

**Nex**

```nex
// inferred: reads data, no writes, no allocation, may trap
fn first(data: View<u8>) -> u8 {
    return data[0]
}

// inferred: writes total, may trap on overflow
fn add(edit total: u32, n: u32) {
    total += n
}
```

**Rust**

```rust
// Not inferred across calls; signatures carry only borrows.
fn first(data: &[u8]) -> u8 {
    data[0]
}

fn add(total: &mut u32, n: u32) {
    *total += n;
}
```

**C++23**

```cpp
#include <cstdint>
#include <span>
// The optimizer infers some of this, with no guarantee.
std::uint8_t first(std::span<const std::uint8_t> data) {
    return data[0];
}

void add(std::uint32_t& total, std::uint32_t n) {
    total += n;
}
```

## #124 Explicit allocator parameters (P1)

The caller chooses the storage for a new owner. Not built: nex check rejects it

**Nex**

```nex
fn collect(edit allocator: Allocator, input: View<u8>) -> Buffer<u8> throws(AllocError) {
    var out = Buffer.new_in(allocator)
    for i in 0..input.len {
        out.try_push(input[i])?
    }
    return out
}
```

**Rust**

```rust
// Vec<T, A> and new_in need nightly Rust.
#![feature(allocator_api)]
use std::alloc::Allocator;
use std::collections::TryReserveError;

fn collect<A: Allocator>(allocator: A, input: &[u8])
    -> Result<Vec<u8, A>, TryReserveError>
{
    let mut out = Vec::new_in(allocator);
    for i in 0..input.len() {
        out.try_reserve(1)?;
        out.push(input[i]);
    }
    Ok(out)
}
```

**C++23**

```cpp
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <vector>

std::pmr::vector<std::uint8_t> collect(std::pmr::memory_resource& allocator,
                                       std::span<const std::uint8_t> input)
{
    std::pmr::vector<std::uint8_t> out{&allocator};
    for (std::size_t i = 0; i < input.size(); ++i) {
        out.push_back(input[i]);      // throws on failure
    }
    return out;
}
```

Allocator and new_in are spellings I chose; the proposal has no fixed API.

## #132 Zero-copy decoding of borrowed slices (P1)

Validate a length, return a view into the input. Passes nex check today

**Nex**

```nex
enum DecodeError { missing_length, truncated }

fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    if input.len == 0 {
        throw .missing_length
    }
    let count = usize(input[0])
    let body = input[1..]
    if count > body.len {
        throw .truncated
    }
    return body[..count]
}
```

**Rust**

```rust
enum DecodeError { MissingLength, Truncated }

fn payload(input: &[u8]) -> Result<&[u8], DecodeError> {
    if input.is_empty() {
        return Err(DecodeError::MissingLength);
    }
    let count = usize::from(input[0]);
    let body = &input[1..];
    if count > body.len() {
        return Err(DecodeError::Truncated);
    }
    Ok(&body[..count])
}
```

**C++23**

```cpp
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
enum class DecodeError { missing_length, truncated };
using Bytes = std::span<const std::uint8_t>;

std::expected<Bytes, DecodeError> payload(Bytes input) {
    if (input.empty()) {
        return std::unexpected(DecodeError::missing_length);
    }
    std::size_t count = input[0];
    Bytes body = input.subspan(1);
    if (count > body.size()) {
        return std::unexpected(DecodeError::truncated);
    }
    return body.first(count);
}
```

C++ does not stop the returned span from outliving the input.

## #2 Duration (P2)

A time span that carries its unit. Not built: nex check rejects it

**Nex**

```nex
fn timeout() -> Duration {
    return Duration.milliseconds(250)
}
```

**Rust**

```rust
use std::time::Duration;

fn timeout() -> Duration {
    Duration::from_millis(250)
}
```

**C++23**

```cpp
#include <chrono>

std::chrono::milliseconds timeout() {
    return std::chrono::milliseconds{250};
}
```

## #3 Instant (P2)

A monotonic clock reading. Not built: nex check rejects it

**Nex**

```nex
fn measure() -> Duration {
    let start = Instant.now()
    work()
    return start.elapsed()
}

fn work() { }
```

**Rust**

```rust
use std::time::{Duration, Instant};

fn measure() -> Duration {
    let start = Instant::now();
    work();
    start.elapsed()
}

fn work() {}
```

**C++23**

```cpp
#include <chrono>

void work() {}

auto measure() {
    auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::steady_clock::now() - start;
}
```

## #4 nex explain (P2)

A command that shows what the compiler knows. The code is ordinary; the tool is the feature. The code passes, the explain command is not built

**Nex**

```nex
// nex explain src/main.nex
fn first(data: View<u8>) -> u8 {
    return data[0]
}
```

**Rust**

```rust
// Closest: rustc --explain E0502 explains a code,
// not your function. rust-analyzer shows hover types.
fn first(data: &[u8]) -> u8 {
    data[0]
}
```

**C++23**

```cpp
#include <cstdint>
#include <span>
// Closest: clang -Rpass=.* prints optimizer remarks.
std::uint8_t first(std::span<const std::uint8_t> data) {
    return data[0];
}
```

## #6 Explicit closures (P2)

A callable that captures locals. Changing a capture is listed. Not built: nex check rejects it

**Nex**

```nex
fn apply(x: u64, op: fn(u64) -> u64) -> u64 {
    return op(x)
}

fn demo() -> u64 {
    let limit: u64 = 10
    return apply(5, x => x + limit)
}
```

**Rust**

```rust
fn apply(x: u64, op: impl Fn(u64) -> u64) -> u64 {
    op(x)
}

fn demo() -> u64 {
    let limit: u64 = 10;
    apply(5, |x| x + limit)
}
```

**C++23**

```cpp
#include <cstdint>

std::uint64_t apply(std::uint64_t x, auto op) {
    return op(x);
}

std::uint64_t demo() {
    std::uint64_t limit = 10;
    return apply(5, [&](std::uint64_t x) { return x + limit; });
}
```

Spelling from closures.md, a proposal for discussion.

## #29 Generational handles (P2)

A handle to a pool slot that cannot reach a later occupant. Not built: nex check rejects it

**Nex**

```nex
struct Node { value: u64 }

fn demo() -> u64 throws(AllocError) {
    var pool: Pool<Node> = Pool.new()
    let id = pool.insert(Node { value: 7 })?
    pool.remove(id)
    return match pool.find(id) {
        .some(node) => node.value,
        .none       => 0,
    }
}
```

**Rust**

```rust
// Third-party crate: slotmap
use slotmap::{DefaultKey, SlotMap};
struct Node { value: u64 }

fn demo() -> u64 {
    let mut pool: SlotMap<DefaultKey, Node> = SlotMap::new();
    let id = pool.insert(Node { value: 7 });
    pool.remove(id);
    match pool.get(id) {
        Some(node) => node.value,
        None => 0,
    }
}
```

**C++23**

```cpp
#include <cstdint>
#include <optional>
struct Id { std::uint32_t slot, generation; };
struct Slot { std::uint64_t value; std::uint32_t generation; bool used; };

// No standard pool: you write the check yourself.
std::optional<std::uint64_t> find(const Slot* slots, Id id) {
    const Slot& s = slots[id.slot];
    if (!s.used || s.generation != id.generation) {
        return std::nullopt;
    }
    return s.value;
}
```

Spelling from the [pool proposal](../proposals/api/allocation/pool.md).

## #31 Bounded compile-time calls (P2)

Call an ordinary function to compute a constant. Not built: nex check rejects it

**Nex**

```nex
fn scale(digits: u32) -> u64 {
    var result: u64 = 1
    for i in 0..digits {
        result = result * 10
    }
    return result
}

const cents: u64 = scale(2)
```

**Rust**

```rust
const fn scale(digits: u32) -> u64 {
    let mut result: u64 = 1;
    let mut i = 0;
    while i < digits {
        result = result * 10;
        i += 1;
    }
    result
}

const CENTS: u64 = scale(2);
```

**C++23**

```cpp
#include <cstdint>

constexpr std::uint64_t scale(std::uint32_t digits) {
    std::uint64_t result = 1;
    for (std::uint32_t i = 0; i < digits; ++i) {
        result = result * 10;
    }
    return result;
}

constexpr std::uint64_t cents = scale(2);
```

Nex and C++ need no marker on every call site; Rust needs const fn.

## #36 Equality operators (P2)

== uses one declared equality. Not built: nex check rejects it

**Nex**

```nex
struct Point {
    x: i32,
    y: i32,

    fn equals(other: Point) -> bool {
        return x == other.x && y == other.y
    }
}

fn same(a: Point, b: Point) -> bool {
    return a == b
}
```

**Rust**

```rust
struct Point { x: i32, y: i32 }

impl PartialEq for Point {
    fn eq(&self, other: &Point) -> bool {
        self.x == other.x && self.y == other.y
    }
}

fn same(a: Point, b: Point) -> bool {
    a == b
}
```

**C++23**

```cpp
struct Point {
    int x, y;

    bool operator==(const Point& other) const {
        return x == other.x && y == other.y;
    }
};

bool same(Point a, Point b) {
    return a == b;
}
```

How Nex declares the equality operation is my assumption.

## #40 Import quick fixes (P2)

An editor or command offers the missing import. The result is ordinary code. The code passes, the quick fix is not built

**Nex**

```nex
// Error: File is not declared. Fix offered:
import std.fs.{File, IoError}

fn open() throws(IoError) {
    let file = File.open("a.bin")?
    file.close()?
}
```

**Rust**

```rust
// rust-analyzer and rustc suggest this today:
use std::fs::File;

fn open() -> std::io::Result<()> {
    let _file = File::open("a.bin")?;
    Ok(())
}
```

**C++23**

```cpp
// clangd offers the missing include today:
#include <fstream>

void open() {
    std::ifstream file{"a.bin"};
}
```

## #44 swap (P2)

Exchange two values of one type without a spare copy. Not built: nex check rejects it

**Nex**

```nex
fn exchange(edit a: Buffer<u8>, edit b: Buffer<u8>) {
    swap(a, b)
}
```

**Rust**

```rust
fn exchange(a: &mut Vec<u8>, b: &mut Vec<u8>) {
    std::mem::swap(a, b);
}
```

**C++23**

```cpp
#include <cstdint>
#include <utility>
#include <vector>

void exchange(std::vector<std::uint8_t>& a, std::vector<std::uint8_t>& b) {
    std::swap(a, b);
}
```

## #46 items.swap(i, j) (P2)

Exchange two elements by index, with a bounds check. Not built: nex check rejects it

**Nex**

```nex
fn reorder(edit items: ViewMut<u32>) {
    items.swap(0, items.len - 1)
}
```

**Rust**

```rust
fn reorder(items: &mut [u32]) {
    items.swap(0, items.len() - 1);
}
```

**C++23**

```cpp
#include <cstdint>
#include <span>
#include <utility>

void reorder(std::span<std::uint32_t> items) {
    std::swap(items[0], items[items.size() - 1]);   // unchecked
}
```

## #54 Named optional parameters (P2)

Optional arguments are named and have constant defaults. Not built: nex check rejects it

**Nex**

```nex
fn connect(host: str, port: u16 = 443, retries: u8 = 2) { }

fn demo() {
    connect("example.com", retries: 5)
}
```

**Rust**

```rust
// No optional parameters. Use an options struct.
struct Options { port: u16, retries: u8 }
impl Default for Options {
    fn default() -> Self { Self { port: 443, retries: 2 } }
}
fn connect(host: &str, options: Options) {}

fn demo() {
    connect("example.com", Options { retries: 5, ..Default::default() });
}
```

**C++23**

```cpp
#include <cstdint>
#include <string_view>
struct Options { std::uint16_t port = 443; std::uint8_t retries = 2; };
void connect(std::string_view host, Options options = {}) {}

void demo() {
    connect("example.com", {.retries = 5});
}
```

Ruling 46 accepted this; it is not implemented.

## #59 Typestate builders (P2)

Only a sealed value can be published. The order is a type rule. Passes nex check today

**Nex**

```nex
struct Draft {
    count: u32,

    take fn seal() -> Sealed {
        return Sealed { count: count }
    }
}

struct Sealed {
    count: u32,

    fn publish() -> u32 {
        return count
    }
}

fn demo() -> u32 {
    let draft = Draft { count: 2 }
    return draft.seal().publish()
}
```

**Rust**

```rust
struct Draft { count: u32 }
struct Sealed { count: u32 }

impl Draft {
    fn seal(self) -> Sealed {
        Sealed { count: self.count }
    }
}

impl Sealed {
    fn publish(&self) -> u32 {
        self.count
    }
}

fn demo() -> u32 {
    let draft = Draft { count: 2 };
    draft.seal().publish()
}
```

**C++23**

```cpp
#include <cstdint>
#include <utility>
struct Sealed {
    std::uint32_t count;
    std::uint32_t publish() const { return count; }
};
struct Draft {
    std::uint32_t count;
    Sealed seal() && { return {count}; }
};

std::uint32_t demo() {
    Draft draft{2};
    return std::move(draft).seal().publish();
}
```

## #67 Compile-time range checks (P2)

Reject a bad constant while compiling. Shown here with comptime assert. comptime assert passes, the interval check is not built

**Nex**

```nex
const percent: u8 = 75
comptime assert(percent <= 100)
```

**Rust**

```rust
const PERCENT: u8 = 75;
const _: () = assert!(PERCENT <= 100);
```

**C++23**

```cpp
#include <cstdint>

constexpr std::uint8_t percent = 75;
static_assert(percent <= 100);
```

The proposal would tie the check to a constructor with a declared interval.

## #75 Checked formatting to a writer (P2)

Placeholders are checked at compile time and written straight out. Not built: nex check rejects it

**Nex**

```nex
fn report(edit out: TextOut, name: str, count: u32) throws(WriteError) {
    write(out, "Hello {}, {} messages", name, count)?
}
```

**Rust**

```rust
use std::fmt::Write;

fn report(out: &mut String, name: &str, count: u32) -> std::fmt::Result {
    write!(out, "Hello {}, {} messages", name, count)
}
```

**C++23**

```cpp
#include <cstdint>
#include <format>
#include <iterator>
#include <string>
#include <string_view>

void report(std::string& out, std::string_view name, std::uint32_t count) {
    std::format_to(std::back_inserter(out), "Hello {}, {} messages", name, count);
}
```

## #76 Formatting into fixed storage (P2)

No allocation; too small is an error, never a cut string. Not built: nex check rejects it

**Nex**

```nex
fn label(edit storage: ViewMut<u8>, name: str) -> usize throws(WriteError) {
    return format_into(storage, "Hello {}", name)?
}
```

**Rust**

```rust
use std::io::Write;

fn label(storage: &mut [u8], name: &str) -> std::io::Result<usize> {
    let total = storage.len();
    let mut rest = storage;
    write!(rest, "Hello {}", name)?;
    Ok(total - rest.len())
}
```

**C++23**

```cpp
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string_view>

std::optional<std::size_t> label(std::span<char> storage, std::string_view name) {
    auto r = std::format_to_n(storage.data(), storage.size(), "Hello {}", name);
    if (static_cast<std::size_t>(r.size) > storage.size()) {
        return std::nullopt;
    }
    return r.size;
}
```

The [formatting proposal](../proposals/api/text/formatting.md) spells this with an f literal and returns Option<str>.

## #77 Explicit owned formatting (P2)

Allocation is visible: you pass the allocator and handle failure. Not built: nex check rejects it

**Nex**

```nex
fn message(edit memory: Allocator, name: str) -> String throws(AllocError) {
    return format(memory, "Hello {}", name)?
}
```

**Rust**

```rust
fn message(name: &str) -> String {
    format!("Hello {}", name)   // global allocator, aborts on failure
}
```

**C++23**

```cpp
#include <format>
#include <string>
#include <string_view>

std::string message(std::string_view name) {
    return std::format("Hello {}", name);   // global allocator, throws
}
```

## #78 Named interpolation inside format calls (P2)

Names in a marked literal, only inside a formatting call. Not built: nex check rejects it

**Nex**

```nex
fn report(edit out: TextOut, name: str, count: u32) throws(WriteError) {
    write(out, f"Hello {name}, {count} messages")?
}
```

**Rust**

```rust
use std::fmt::Write;

fn report(out: &mut String, name: &str, count: u32) -> std::fmt::Result {
    write!(out, "Hello {name}, {count} messages")
}
```

**C++23**

```cpp
#include <cstdint>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
// No named interpolation: positions only.
void report(std::string& out, std::string_view name, std::uint32_t count) {
    std::format_to(std::back_inserter(out), "Hello {}, {} messages", name, count);
}
```

## #93 Explain inferred effects (P2)

nex explain shows why a guarantee is blocked. The code is ordinary. The code passes, the explain report is not built

**Nex**

```nex
// nex explain square
//   may trap: x * x has no range bound
fn square(x: u32) -> u32 {
    return x * x
}
```

**Rust**

```rust
// Nothing comparable. Overflow panics in debug
// builds and wraps in release builds.
fn square(x: u32) -> u32 {
    x * x
}
```

**C++23**

```cpp
#include <cstdint>
// Nothing comparable. Unsigned overflow wraps.
std::uint32_t square(std::uint32_t x) {
    return x * x;
}
```

## #96 Automatic loop vectorization (P2)

The optimizer runs independent iterations in SIMD lanes. No new syntax. Not built: neither ^ nor vectorization

**Nex**

```nex
fn mask(edit data: ViewMut<u8>) {
    for i in 0..data.len {
        data[i] = data[i] ^ 0x5A
    }
}
```

**Rust**

```rust
fn mask(data: &mut [u8]) {
    for i in 0..data.len() {
        data[i] = data[i] ^ 0x5A;
    }
}
```

**C++23**

```cpp
#include <cstddef>
#include <cstdint>
#include <span>

void mask(std::span<std::uint8_t> data) {
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = data[i] ^ 0x5A;
    }
}
```

## #97 Compile-time layout queries (P2)

Ask for size, alignment and field offset. Not built: nex check rejects it

**Nex**

```nex
struct Header { kind: u8, length: u32 }

comptime assert(sizeof(Header) == 8)
comptime assert(alignof(Header) == 4)
comptime assert(offsetof(Header, length) == 4)
```

**Rust**

```rust
#[repr(C)]
struct Header { kind: u8, length: u32 }

const _: () = assert!(size_of::<Header>() == 8);
const _: () = assert!(align_of::<Header>() == 4);
const _: () = assert!(std::mem::offset_of!(Header, length) == 4);
```

**C++23**

```cpp
#include <cstddef>
#include <cstdint>
struct Header { std::uint8_t kind; std::uint32_t length; };

static_assert(sizeof(Header) == 8);
static_assert(alignof(Header) == 4);
static_assert(offsetof(Header, length) == 4);
```

## #123 Runtime assertion source context (P2)

A failed assert says where it was. assert passes, the source site is not on main yet

**Nex**

```nex
fn halve(n: u32) -> u32 {
    assert(n % 2 == 0)
    return n / 2
}
```

**Rust**

```rust
fn halve(n: u32) -> u32 {
    assert!(n % 2 == 0);   // panic names file, line, column
    n / 2
}
```

**C++23**

```cpp
#include <cassert>
#include <cstdint>

std::uint32_t halve(std::uint32_t n) {
    assert(n % 2 == 0);    // prints file and line unless NDEBUG
    return n / 2;
}
```
