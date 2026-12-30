# Slice 12, step 1: rename `Buffer` to `Vec`

Spec: [slice 12](../specs/2026-12-30-slice-12-resources.md), approved. Records: [ADR 0034](../decisions/0034-vec-and-stored-allocator.md), [ADR 0048](../decisions/0048-vec-operation-names.md). No behaviour changes but the spelling.

## Names

| Old | New |
|---|---|
| `Buffer` in Nex source, messages, printed IR and documents | `Vec` |
| `try_push`, `try_reserve` | `push`, `reserve` |
| `TypeKind::buffer` (analysis and IR) | `TypeKind::vec` |
| `Builtin::buffer_clear`, `buffer_try_push`, `buffer_try_reserve`, `buffer_push_reserved` | `vec_clear`, `vec_push`, `vec_reserve`, `vec_push_reserved` |
| `kBufferMembers`, `FakeBuffer`, `on_buffer` and test names | the same with `Vec` |

C++ words that are not the Nex type stay: `std::pmr::monotonic_buffer_resource`, `text_buffer`, `json_buffer`, `TextBuffer` and local byte buffers. So do Rust and C++ calls such as `try_reserve` in the benchmarks and in comparisons with other languages.

## Out of this step

- `docs/decisions/`, `specs/`, `plans/`, `changes/`, `reviews/`: historical.
- `docs/proposals/`, `docs/roadmap.md`, `docs/backlog.md` and the master plan: the coordinating session is changing them.
- `.claude/CLAUDE.md`: left for the owner.

This narrows the spec's first criterion to the compiler, the tools, the tests, the corpus, `bench/compiler`, `Nex.md`, the reference, the contracts, the architecture, the C++ style guide and the documentation site.

## Steps

1. Baseline: build `clang-cl-release` and run every test on the merged base.
2. Change the tests and the corpus. Run them: they fail, because `Vec` is not known.
3. Change the compiler and the tools until they pass. Recompute recorded digests and counts, and check each changed pin against the rename alone.
4. Change the documents and rebuild the site.
5. `clang-cl-native` build and tests, `format-check`, `tidy`, review.

## Check

The same tests run before and after, with the same result. A diff of the tests shows only the spelling, the columns it moves and recorded digests.
