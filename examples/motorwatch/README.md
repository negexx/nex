# Motorwatch

A factory gateway receives a batch of motor temperatures. An operator wants the peak temperature and the number of readings at or above 80 °C. The network can deliver part of a batch or several batches at once.

[Compare the same program in Rust](rust/README.md) or run it from this directory with `cargo run --manifest-path rust/Cargo.toml` using an installed Rust toolchain.

This is a preview of the [planned Nex toolchain](../../docs/roadmap.md). The current compiler parses each source file. Type checking, borrow checking, test execution and native builds are future work. The sample uses a recorded packet so you can follow it without a device or a network API.

## Follow one packet

Each frame starts with a one-byte count followed by that many unsigned Celsius readings. The numbers below are decimal.

```text
  3  |  72   81   80  |  1   99
count    first frame     next frame
              ↑    ↑
             two alerts
```

In [main.nex](src/main.nex), `scan` asks [records.nex](src/records.nex) for the first complete payload. It visits only those readings. The expected **peak is 81 °C** and **two readings trigger alerts**. The caller can advance by `1 + readings.len` bytes to process the next frame separately.

| Input | Expected behavior for a fresh report |
|---|---|
| `[3, 72, 81, 80, 1, 99]` | Peak 81 °C, two alerts. Four bytes belong to this frame |
| `[1, 99]` | Peak 99 °C, one alert |
| `[1, 0]` | Peak 0 °C, zero alerts |
| `[0]` | Heartbeat. There is no peak |
| `[]` | `.missing_length` |
| `[2, 95]` | `.truncated`. Wait for the second reading before counting either |

## Where the features show up

| Code | What it buys the caller |
|---|---|
| [`payload`](src/records.nex) | A public module function, a typed error enum, explicit widening to `usize`, checked indexing and a half-open slice. The returned `View<u8>` borrows the packet. Finding the frame takes constant work |
| [`scan` and `Report`](src/main.nex) | An inline array, a constant threshold, a compile-time assertion and an exclusive `edit` argument. A generic loop calls a declared `Sink` implementation. The compiler can specialize it for `Report` |
| [`record` and `display`](src/main.nex) | Field defaults, a mutating method, a read-only method, `Ordered + Copy`, exhaustive `match`, `Option<u8>` and UTF-8 labels. Zero is a valid peak, so absence gets its own case |
| [`main` and the named tests](src/main.nex) | `throws` and `?` propagate a failed decode before any readings reach the sink. The hosted entry point maps failure to status 1. Tests can inspect the raw result with `expect.error` |
| [`preview`](src/adapters.nex) | A thumbnail can tolerate missing data. Lazy `catch []` and `get(0)` give it an optional first reading |
| [`validate` and `capture`](src/adapters.nex) | Explicit `Result` conversion keeps the decode reason. `try_reserve` requests space before `push_reserved` copies a frame for replay. `from input` lets the caller reuse the history buffer while reading the original |
| [`enqueue` and `probe`](src/adapters.nex) | A `take` argument moves a batch into a queue. A failed `try_push` releases it. `File.open` and consuming `close` let the operator check archive access and observe either error |
| [`fahrenheit`](src/adapters.nex) | A floating-point loop writes into caller-supplied `ViewMut<f32>` storage. A size mismatch leaves the destination untouched |

The [optional adapters](src/adapters.nex) illustrate host integrations. The demo entry point only computes and displays the report. The live scan is designed to borrow the bytes without allocating or copying the payload. Archiving deliberately copies it so the recording can outlive the packet. Allocation counts and generated code still need native measurement.

## A mistake the finished checker should catch

```nex
fn recycle(edit packet: Buffer<u8>) -> usize throws(DecodeError) {
    let readings = payload(packet)?
    packet.clear()                 // expected NX0201
    return readings.len            // the borrow is still live here
}
```

Save `let count = readings.len` before `clear()`, then return `count`. The last use of the view now precedes the mutation. Compare the [rejected version](../../tests/conformance/fail/inspect_clear_while_view_live.nex) with the [corrected one](../../tests/conformance/pass/inspect_save_length.nex).

## Calling from an existing C gateway

The [planned C adapter](../../Nex.md#c-interoperability) writes the payload length to `out_size`. The C caller adds one for the header. The adapter and generated header are pending slice 11.

```c
#include <stddef.h>
#include <stdint.h>

int32_t nex_payload_size(const uint8_t *input, size_t len, size_t *out_size);

int main(void) {
    const uint8_t packet[] = {3, 72, 81, 80, 1, 99};
    size_t count = 0;
    int32_t status = nex_payload_size(packet, sizeof packet, &count);
    if (status != 0) return status;
    return count == 3 && packet[1 + count] == 1 ? 0 : 4;
}
```

The wrapper returns 0 on success, 1 for a missing count, 2 for a truncated frame and 3 for a detectable invalid argument. Only success writes the output. The host retains its storage. This check alone cannot establish that the decoder avoided temporary copies.

## Planned workflow

Once package tooling ships, use `nex new motorwatch` to generate the manifest and put these files under its `src/`. The manifest format is still open. The proposed driver commands inside that package are

```sh
nex fmt
nex check --json
nex test
nex run
nex build --release --timings
nex build --emit=ir
nex build --emit=asm
```

The [master plan](../../docs/specs/2026-12-12-nex-master-plan.md#slices) also covers module and control-flow graphs, a reference interpreter, cached specialization, local packages and lockfiles, incremental builds, and C ABI tests on Windows and Linux x86-64.

The library still needs final declarations for allocator selection, `try_clone(alloc)`, bounded formatting, UTF-8 conversion, fixed-capacity collections and user-defined cleanup. The [feature catalogue](../../docs/language/features.md) tracks additional proposals. Slice 16 evaluates ideas such as worker transfer, more precise borrowing, code sharing and metaprogramming. It promises no particular extension.
