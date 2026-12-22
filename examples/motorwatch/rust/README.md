# Motorwatch in Rust and Nex

Run `cargo run` and `cargo test` from this directory with a Rust toolchain. The crate uses only the standard library. The [Nex preview](../README.md) currently supports syntax checks.

Both entry points use the same packet. The first frame holds 72, 81 and 80 °C. Its peak is **81 °C**, two readings reach the limit, and the 99 °C reading belongs to the next frame.

| Operation | Nex | Rust |
|---|---|---|
| [Entry point](../src/main.nex) · [Rust source](src/main.rs) | `var report = Report {}` | `let mut report = Report::default();` |
| Update the report | `scan(packet, report)?` | `scan(&packet, &mut report)?;` |
| [Decode](../src/records.nex) · [Rust source](src/records.rs) | Check the length, then slice `body[..count]` | `split_first()` and `get(..count)` return options that `ok_or` converts to typed errors |
| Record a peak | Match `.none` and `.some` explicitly | `self.peak.max(Some(celsius))` |
| [Borrow while archiving](../src/adapters.nex) · [Rust source](src/adapters.rs) | `View<u8> from input` | `input: &'a [u8]` and `Result<&'a [u8], CaptureError>` |
| Grow the queue | `queue.try_push(batch)?` | `queue.try_reserve(1)?;` then `queue.push(batch);` |
| Convert temperatures | Indexed loop over a `ViewMut<f32>` | `dst.iter_mut().zip(celsius)` after the same size check |
| Check archive access | `file.close()?` propagates a close error | `drop(file)` releases the handle and ignores close errors |

## What the trade-offs look like

**Borrowing.** Both decoders can omit an explicit origin when the input is the only possible source. The Nex sample spells it out for clarity. In `capture`, the result borrows the packet and the history buffer can immediately move to the queue. Nex names the source directly. Rust's [lifetime rules](https://doc.rust-lang.org/reference/lifetime-elision.html) require the matching lifetime here. Rust can also [return a borrow from either of two inputs](https://doc.rust-lang.org/book/ch10-03-lifetime-syntax.html) by giving them a common lifetime. The initial [Nex origin rules](../../../docs/language/reference.md#origin-of-a-returned-view) require one origin.

**Reading a call.** Nex puts the permission on the parameter, which keeps calls short. Rust makes the exclusive borrow visible at the call site for this local variable. With Nex, a reviewer needs the signature to see which argument changes. In both versions the decoder fails before the first call to `record`.

**Standard library.** Rust's [ordering of options](https://doc.rust-lang.org/std/option/index.html#comparison-operators) puts `None` below even `Some(0)`. That makes the one-line maximum correct for both a heartbeat and a zero-degree reading. The Nex match shows the two cases directly. Rust's [fallible reservation](https://doc.rust-lang.org/std/vec/struct.Vec.html#method.try_reserve) supports the same explicit capacity check. The proposed Nex `try_push` combines it with ownership transfer.

**File errors.** The Rust probe checks opening only. [Rust's File destructor](https://doc.rust-lang.org/std/fs/struct.File.html) cannot report a close error. For a writer, `sync_all()` can surface synchronization errors, but it does different work from closing a file. The proposed Nex consuming close makes both outcomes observable.

**Evidence.** The Rust tests check all 256 length bytes, truncated packets, pointer identity, history ownership, the alert threshold, file access and chart conversions. A compile-fail example exercises the live-view conflict in the [Nex negative case](../../../tests/conformance/fail/inspect_clear_while_view_live.nex). Pointer identity checks the returned slice only. A performance comparison needs native Nex output, equivalent builds and measurements of temporary copies and allocations.
