# 0034. `Vec` and the stored allocator

- Status: refused (superseded by [ADR 0060](0060-language-surface-and-ownership-simplification.md); only the `Buffer` to `Vec` rename stands). Previously accepted by the owner on 28 December 2026.
- Date: 2026-12-28

## Context

The growable contiguous owner is called `Buffer<T>` in the reference, the compiler, the corpus and [ADR 0021](0021-feature-audit-rulings.md) (rulings 9 and 37). The [slice 12 design](../proposals/api/collections/vec.md) proposes `Vec<T>`.

The containers also disagree about allocators. The [design overview](../../Nex.md#memory-allocation-and-libraries) says to store a stable allocator handle in the owning container for the prototype. The drafts for [maps](../proposals/api/collections/map.md), [sets](../proposals/api/collections/set.md), [pools](../proposals/api/allocation/pool.md), [deques](../proposals/api/collections/deque.md), [priority queues](../proposals/api/collections/priority-queue.md), [sorted maps](../proposals/api/collections/sorted-map.md), [text](../proposals/api/text/string.md) and the older [buffer draft](../proposals/api/collections/vec.md) put it in the type, as `A: Allocator = Heap`, when this was written. One rule is needed before any of them is built.

## Decision

The owner accepted these as proposed.

| Question | Ruling |
|---|---|
| Name | `Vec<T>`. No permanent `Buffer` alias |
| Where the allocator is | In the value, not in the type. `Vec<u8>` is one type for every provider |
| Which containers | All growable containers in `alloc`. The `A` parameter leaves the drafts listed above |
| Which providers | In slice 12, only process-lifetime providers created by the runtime or the test harness. Nex code can copy and pass an `Allocator` but cannot make one. User-defined providers, stack contexts and arenas need a lifetime rule first |
| Reading it back | `fn allocator() -> Allocator` returns the provider a container uses |
| Layout | Private and not part of any interface. The prototype stores a plain pointer to a provider descriptor |
| Order of work | The rename is its own change, with no behaviour change, before the new operations |

`Buffer` in rulings 9 and 37 of ADR 0021 now reads as `Vec`. The rulings themselves do not change.

## Reasons

- **Name.** `Vec` says growable and contiguous, and is familiar from Rust's `Vec` and C++'s `std::vector`. `buffer` often means storage of a fixed size, which in Nex is an array or a `ViewMut`.
- **Value, not type.** Owning signatures do not mention the provider, a test can switch providers against the same compiled function, and this works before specialization (slice 13). A type parameter alone would not prove that an allocator's backing state lives long enough.
- **Size does not force the other choice.** A stored provider fits a 24-byte header in two of the [measured layouts](../proposals/api/allocation/allocator.md#where-the-stored-provider-lives), the size of the type-parameter header.

## Alternatives

| Alternative | Why not |
|---|---|
| Keep `Buffer` | No migration. It keeps the less familiar name |
| `A: Allocator = Heap` in the type | 24 bytes with no provider logic, and it was the only layout whose reserved loop vectorized when the bound was read through a closure. It puts the provider into owning signatures or needs erasure |
| Stored for `Vec`, a parameter elsewhere | Two allocator models to learn, and code that shares one provider across containers must handle both |
| Choose a compact layout now (packed id or block prefix) | The layout can change later without breaking source. Packed id allows only 256 live providers. The block prefix wrote reserved space more slowly |

## Consequences

- A container with a plain handle costs one more word than one with a type parameter: about 7.6 MiB per million vectors, even empty.
- A provider call is indirect at growth and release. The C++ stand-ins showed no consistent cost. Generated Nex is not measured, because there is none yet.
- The lowering must let the native backend see that a provider call cannot change the locals a loop depends on, or reserved loops lose vectorization.
- Only `Vec<u32>` stand-ins were measured. Maps, sets, pools and deques were not. Revisit the layout for each when it is built.
- The rename touches the compiler, tests, examples, benchmarks and documents, listed in the [design](../proposals/api/collections/vec.md#scope-and-migration). Historical records stay as written.
- ADR numbers 0027 to 0033 were in use on other branches when this was written. They are merged now.
