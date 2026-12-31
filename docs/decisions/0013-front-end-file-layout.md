# 0013. File layout of the front end

- Status: accepted by the owner on 29 December 2026
- Date: 2026-12-19

## Context

Slice 3 left the parser in one `parser.cpp` of 3,132 lines and the tree in one `syntax.hpp` of 1,447 lines. The [refactor plan](https://github.com/negexx/nex/blob/765a180/docs/plans/slice-3-refactor.md) asked for separate responsibilities with no change of behaviour and no confirmed loss of speed, memory or stack. Numbers 0011 (names and modules, slice 4) and 0012 (type checking, on the branch of slice 5) are taken.

## Decision

- **Tree.** The IDs, the nodes and the declaration payloads are in `detail/syntax_ids.hpp`, `detail/syntax_nodes.hpp` and `detail/syntax_declarations.hpp`. `syntax.hpp` stays the tree and the one header that users include. The twelve ID types are aliases of one aggregate `Id<Tag>`.
- **Lexer.** The table of words is in `detail/lexer_words.hpp`. The rest stays in `lexer.cpp`.
- **Parser.** One translation unit. `detail/parser.hpp` declares the class, `detail/parser_state.hpp` holds what it works with, and six `detail/parser_<area>.hpp` headers define the grammar; `parser.cpp` includes them and holds the driver, the diagnostics and the recovery of regions. The class and its state are in an anonymous namespace. A second source file of the library, `parser_recovery.cpp`, holds the token sets and the scan that find where a skipped region ends.

## Alternatives that were measured and rejected

Unless a row says otherwise, it was measured against the original build (`6662994`) and against the accepted step before it, where there was one; M1 was not built and M2 was not timed. The numbers and logs are in the [progress record](https://github.com/negexx/nex/blob/765a180/docs/plans/slice-3-refactor.progress.md).

| Alternative | Why not |
|---|---|
| The parser in six `parser_<area>.cpp` files | clang-cl `valid1` confirmed slower (+4.8%), and 72 KiB more stack on clang-cl Release |
| One unit, with the class visible outside `parser.cpp` (in six headers, or all in `parser.cpp`) | `valid1` about 5% slower than the original and 3.5% slower than the last accepted step |
| One template for the twelve arenas | clang-cl `comment` confirmed slower (+22%), twice |
| The lexer's line rules apart, in three forms | each slower |
| Word lookup by length (L1) | `valid100` lexed faster outside the spread on one preset, not the two required, and `string` 20% slower on clang-cl |
| A token reserve from the source length (L2) | a higher counted peak on sparse input |
| Arenas and pools growing by 1.5, not 2 (M2) | more allocations, a higher peak on `valid1`, more retained bytes on `recovery`; the peak on `valid100` was 16% lower |
| A token below 12 bytes (M1) | rejected on paper: the public members would become functions |

## Consequences

- A grammar area can be read and changed in its own file. The whole parser still compiles as one unit, so a change to any area rebuilds all of it, and the areas cannot be compiled or tested alone.
- The headers under `detail/` of the parser must be included by `parser.cpp` alone. Nothing checks this; a second includer would get its own private copy of the parser.
- Two `misc-anonymous-namespace-in-header` suppressions, six `IWYU pragma: keep` in `parser.cpp` and three `IWYU pragma: export` in `syntax.hpp` ([list](../cpp-style.md#nolint-in-use)).
- clang-cl Release leaves 752 KiB of stack on the worst 256-level input, 8 KiB less than before: `parse_block_expression` is inlined into `parse_expression`. Accepted by the user; the other five presets are within one 4 KiB page of before.
- Probable small losses in clang-cl lexing by the median, not confirmed by the pass rule: about 2.5% on the large valid input and 5% on inputs with many errors. GCC and MSVC show neither.
- Revisit the one translation unit if link-time optimisation is adopted: it might remove the cost of separate files. Not measured.
