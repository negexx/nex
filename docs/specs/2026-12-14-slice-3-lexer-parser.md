# Slice 3: lexer and parser (spec)

Status: **approved, revision 5**, 16 December 2026. Revision 5 (approved by the user) decides D6: the front end keeps the first 1,000 diagnostics and reports the number of the rest with `NX0105`. Revision 4 (approved by the user after an architecture review, [review](../plans/slice-3-architecture-review.md)) changes: one shared depth counter (D2); recovery rule R and the unclosed-body rule (D3, D4); item recovery depth relative to the item's start (D5); pooled list storage behind read-only accessors, decided by a bounded checkpoint (D1); the GCC portability gate; a bounded-memory strategy for error-dense input to be decided before slice 3 closes (D6, open). Revision 2 added the user's constraints 1A, 2B, 3B, 4A and 6A. Revision 3 (approved by the user after the plan check) makes three corrections that the plan found: the slice 2 test inputs, `misc-no-recursion`, and ill-formed UTF-8 and `'a'` ([plan](../plans/slice-3-lexer-parser.md#spec-corrections-found-while-planning)). Mode: standard. Tracker item: #4 in `docs/backlog.md`. Parent: [master plan, slice 3](2026-12-12-nex-master-plan.md#3-lexer-and-parser). Blocked by slice 2, which is finished on branch `ultraflow/slice-2` and not yet merged.

Tags on the criteria say where each one comes from: **[plan]** the master plan, **[backlog]** the slice 3 notes in `docs/backlog.md`, **[ADR 0005]** its Verification section, **[Q1]** to **[Q7]** the answers given in the brainstorm, **[1A]**, **[2B]**, **[3B]**, **[4A]**, **[6A]** the user's additions after the first draft (revision 2 of this spec), **[proposed]** added by this spec and open to veto at approval.

## Goal

Turn a Nex source file into tokens and a source-ranged syntax tree with a handwritten lexer, recursive descent and precedence-climbing expression parsing, report syntax errors with recovery, and expose the result through `nex check`.

## Why

The grammar in `docs/language/reference.md` was written by hand and has never been run: "the slice 3 parser and the conformance corpus are the executable check". The 106 corpus programs have never been read by a tool other than `corpus_lint`, which checks only their headers. Every later slice (names, types, control flow, ownership) consumes this tree, so its shape and its source ranges are the base of the whole compiler. The first user-visible result is that `nex check` rejects a file with a syntax error, with the code and line that the corpus expects.

## Non-goals

- No name resolution, types or ownership. A `fail/` program with a code from group 02 or later parses with no diagnostic. This includes NX0301 for an unknown attribute name, which any attribute name parses.
- No package rule. The reference says a syntax error in any file of a package stops semantic checking of every file. `nex check` takes one file and no package exists until slice 4, so slice 3 reports per file only.
- No product interface for the tree: no `nex check --emit=ast` and no tree contract in `docs/contracts/`. The tree dump is a test helper [Q3].
- No retention of comments or doc comments. The lexer skips them. Slice 14's formatter adds what it needs.
- No new grammar forms, no bitwise or shift operators, no editing of `compiler/support/` (slice 2).
- No speed or safety claim beyond what a test in this slice measures.

## Constraints

- **Grammar and rules.** The reference's [Grammar](../language/reference.md#grammar) (115 productions), [ADR 0005](../decisions/0005-statement-continuation.md) (newline rules), [ADR 0006](../decisions/0006-origin-clause.md) (`from` clause) and [ADR 0007](../decisions/0007-grammar-judgment-calls.md) bind the parser. A defect found in them stops the work: record an ADR that supersedes the row, fix the reference, and ask the user before changing a corpus program (master plan, Constraints).
- **Diagnostics.** Codes NX0101, NX0102, NX0103 as registered. NX0101 for malformed UTF-8 is reported at the lead byte of the first ill-formed sequence, as slice 2 ruled and [diagnostics-json.md](../contracts/diagnostics-json.md#source-input-errors) states; `nex check` stops reporting it from the source reader once the lexer does. NX0102 is reported at the line of the first token that cannot continue the parse; a line break counts as a token on the line it ends and the end of the file counts on the last line ([reference](../language/reference.md#lexical-and-syntax-errors)). The corpus matches code and line only.
- **C++.** [cpp-style](../contracts/cpp-style.md) and [ADR 0008](../decisions/0008-cpp-coding-standard.md): C++23 only, strict warnings as errors on all six presets, `clang-format` and `clang-tidy` 23.1.7 clean, no new suppression except `NOLINTNEXTLINE(misc-no-recursion)` with a reason on each recursive-descent function of the parser, listed in cpp-style.md (revision 3: recursive descent is mandated by the architecture and bounded by the depth guard; the test tree walkers are iterative and need none). Recoverable errors are values, with no exceptions in the frontend.
- **Architecture.** A target `nex_frontend` in `compiler/frontend/`, depending only on `nex_support`. Headers are included as `frontend/<name>.hpp`. Tree IDs are typed and a vector growth never invalidates a saved reference ([architecture](../architecture.md#host-implementation-rules)).
- **Rebase hygiene.** Two refactors of slice 2's C++ are in flight in other sessions, and slice 2 has not merged. Slice 3 adds new directories and keeps its edits to shared files small and separable (see [Shared files touched](#shared-files-touched)).

### Slice 2 interfaces this slice depends on

Header-level names, not only documented contracts, because the contracts describe output and not C++ types. If the in-flight refactors rename any of them, only the adapter code named below changes.

| Interface | Used for |
|---|---|
| `SourceMap::add`, `SourceMap::text`, `SourceMap::path`, `FileId`, `Span{file, begin, end}` (`support/source_map.hpp`) | The input text, and the span of every token, node and diagnostic. A tree carries the `FileId` of the revision it was parsed from |
| `Diagnostic`, `DiagnosticCode`, `Severity`, `Location`, `RelatedLocation`, `codes::kMalformedToken` (`support/diagnostic.hpp`) | Syntax diagnostics are ordinary `Diagnostic` values. `NX0102`, `NX0103` and `NX0104` are built with `DiagnosticCode::code<N>()` as constants of `nex_frontend` (`frontend/syntax_codes.hpp`), so `support`'s compiled-in list of codes stays untouched. A later cleanup can move them |
| `utf8_sequence_size`, `kByteOrderMark` (`support/utf8.hpp`) | The lexer's one UTF-8 adapter, a small function in `lexer.cpp`. Tests compare it with `first_invalid_utf8` as an oracle |
| `render_text`, `render_json` (`support/text_render.hpp`, `support/json_render.hpp`) and `run_check` (`tools/nex/check.hpp`) | Unchanged. Slice 3 hands `run_check` diagnostics and the existing renderers print them |
| The [diagnostics contract](../contracts/diagnostics-json.md) and its schema | Syntax diagnostics must validate against the schema with no change to it |

## Approach

### Layout

```
compiler/frontend/
  CMakeLists.txt        target nex_frontend (one target, lexer inside) [Q5]
  syntax_codes.hpp      NX0102, NX0103, NX0104 constants
  token.hpp             Token, TokenKind
  lexer.hpp, lexer.cpp  lex(map, file) -> LexResult
  syntax.hpp            tree types, typed IDs, SyntaxTree
  parser.hpp, parser.cpp parse(map, file) -> ParseResult
tests/unit/             lexer_test, parser tests, recovery_test, determinism_test, corpus_parse_test
                        (+ syntax_dump.hpp/.cpp, test-only)
```

Exact signatures are the plan's to fix. The shapes are `lex(const SourceMap&, FileId) -> std::expected<LexResult, SourceError>` and `parse(const SourceMap&, FileId) -> std::expected<ParseResult, SourceError>`, where a `ParseResult` holds the `SyntaxTree` and the `std::vector<Diagnostic>`. `SourceError` is slice 2's, for a stale or invalid id.

### Lexer

Eager: one pass produces a `std::vector<Token>` that ends with an end-of-file token. A token is a kind and a `[begin, end)` pair of 32-bit offsets (12 bytes), and holds no text: identifiers and literals are read back from the source by span. The lexical grammar is implemented as written, including longest match, the contextual words `read edit take test assert` as ordinary `IDENT` tokens whose spelling the parser inspects, and the keyword and reserved-word split. Newlines follow [the five rules](../language/reference.md#newlines-and-statement-continuation) with a bracket stack of paren, bracket, brace and match-body entries, and the `match` claim rule, in LF and CRLF form. The `NL` token's span is the first line break of the run, so its line is the line it ends. A malformed token becomes one `error` token that covers the malformed run and one NX0101 diagnostic at the position of the table in the reference. Lexical errors are always reported, whatever the parser later does. The lexer has no recursion and no limit on bracket depth other than memory.

The split of `>=` after type arguments is the parser's job (the reference says so): its token cursor consumes the `>` and leaves an `=` token that starts one byte later.

### Syntax tree [Q1: typed ID arenas]

One owning `SyntaxTree` holds one vector per category and typed IDs between them: declarations (items and struct, enum, interface and impl members), statements, expressions, types and patterns. A node is a `std::variant` of one small struct per production or production group, plus an `error` alternative per category. Children are IDs, never pointers or references, so growth cannot invalidate one. Every node carries a `LocalSpan` (the two 32-bit offsets, 8 bytes) of its source range, and `SyntaxTree::span` rebuilds the `Span` with the tree's own `FileId` (index and revision). **IDs are local to their owning tree [1A]**: an ID is a plain index that means something only with the tree that made it (a hardened build bounds-checks it against that tree's size), and no ID is ever shared between two trees. The tree holds the revision-aware `FileId` (slot and revision, from `SourceMap`) it was built from, and exposes it. Anything that keeps a node ID beyond its tree's life or passes one across a tree, cache or revision boundary (slices 4 to 14) pairs the ID with that `FileId`, so a stale revision is detected by slice 2's existing stale-id check and no second revision scheme exists. Slice 3 adds no type for this pairing, since it has no consumer yet; it adds the accessor and a test that a tree built from a replaced revision reports the old `FileId`. Destruction and cloning are flat vector operations, so no input makes the tree's destructor recurse. Code that walks the tree (the dump, the range validator) uses `std::visit` with explicit alternatives, so a missing case fails to compile where practical. The parser's depth limit bounds its recursion too.

### Parser

- **Recursive descent** for items, members, statements, types and patterns. **Precedence climbing with an explicit operator stack** for expressions (at most one waiting operator for each of the six binary levels; the same tree as a classic Pratt parse, constant stack for a chain of any length, and no self-recursive cycle without a depth guard), with the binding powers of the reference's [precedence table](../language/reference.md#expressions): call, index, `.` and `?` as postfix operators, prefix `-` and `!`, `* / %`, `+ -`, `catch` (level 5, its right operand an `add_expr` or a block, with the optional `|name|` capture), non-associative comparisons (`a < b < c` is NX0102), `&&`, `||`.
- **Head restriction**: a `no struct literal` flag set while parsing the head of `if`, `for` and `match`, cleared inside any `(`, `[` or `{` nested in the head.
- **Statements**: binding, discard, assignment (place check), `if`, `for`, `return`, `throw`, `comptime assert`, block and expression statements. An expression statement that is not a call, a call followed by `?` or `catch`, or a `match` is NX0103 at the first line of the statement.
- **Items**: all the productions of [Modules and imports](../language/reference.md#modules-and-imports) to [Attributes](../language/reference.md#attributes), with `NL` accepted only where the grammar lists one.
- **Depth limit [Q4, Q7, 4A]**: one depth guard (an RAII object on **one counter shared by every recursive path**, revision 4) is taken at **every point where a level of nesting opens**, not a list of chosen constructs. The limit is 256 live levels in total, whatever mix of constructs they are (an expression in a block in a call argument counts three), so the stack bound does not grow with the number of recursive functions. A function that is in a recursion cycle but opens no level carries the `misc-no-recursion` suppression and no guard; the plan lists each such function with the guard that bounds its cycle. The leaf counts as a level: 256 passes, the 257th gives NX0104. The measured stack use at the limit in the MSVC Debug preset is recorded; a shared counter alone does not prove the stack budget. The plan inventories each function that can reach itself (bracketed expression, call arguments, index and subscript bounds, block, `if`/`else if`, `match` and arm bodies, `catch` operand and block, array and struct literals, array types, type argument lists, generic and constraint lists, patterns and payload patterns, prefix operators, struct, enum, interface and impl bodies) and a test drives each one past the limit. Loops (binary chains, postfix chains, `catch` chains, item and statement lists) take no guard because they do not recurse. Past 256 levels the parser reports **NX0104** once at the offending token, skips to the end of the enclosing region and goes on.
- **Operation counters [4A]**: the lexer and the parser each count their work in plain integers that the result returns (`LexStats`, `ParseStats`): source bytes examined, token-cursor steps (advance, peek and split of `>=`), nodes created, tokens skipped by recovery, and bracket-stack pushes and pops. They are always compiled in, and the ledger records what they cost. They exist so that a test can gate linear scaling on a number that is the same on every machine and every run.

### Recovery [Q2, 2B: items and statements, grammar-aware synchronisation]

Recovery synchronises only on the lexer's own tokens, never on raw text or on a guess about indentation: the `NL` tokens, which already encode the continuation rules and are absent inside `(` and `[`, and the braces. The parser keeps a count of the braces it skips so the sync point is at the correct nesting depth. It never inserts a synthetic closing token.

- **Item level**: after an error, skip tokens until an `NL` at brace depth 0 (relative to the start of the item that failed, revision 4: an error inside a struct, impl or interface body therefore syncs at the item's own end, not at the next member) that is followed by a token that can start an item (`pub`, `fn`, `struct`, `enum`, `interface`, `impl`, `import`, `const`, `type`, `comptime`, `@`, `test` before a string literal), or the end of the file. The skipped region becomes an error declaration with its range.
- **Statement level**: inside a block, skip to the next `NL` at that block's own depth, counting nested braces on the way, or stop before the block's closing `}` (no `NL` precedes a `}`, so the brace is the other boundary). The skipped region becomes an error statement with its range, and the next statement parses normally.
- **Guarantees** (each is tested): recovery always terminates and consumes at least one token per step unless at the end of the file, so the work is linear; a recovery region gets at most one syntax diagnostic; an `error` token from the lexer never causes a syntax diagnostic of its own (it stands for any single operand or name); independent valid items and statements around an error still parse and appear in the tree; diagnostics come out in ascending order of their begin offset, with lexical and syntax diagnostics merged, and the order is deterministic.

### Driver

`tools/nex/check.cpp` calls `parse` in place of the UTF-8 check on the text it has read, and renders the returned diagnostics with the existing renderers. The UTF-8 check moves into the lexer. The 162 existing tests, including the e2e NX0101 tests, keep passing unchanged.

### Test tree dump [Q3: determinism with a test-only dump]

`tests/unit/syntax_dump.{hpp,cpp}` prints a canonical text form of a tree [3B]: for every node its kind, its `Span` (file, begin, end), **every meaningful field** (names, access modes, `pub`, literal spelling and kind, operators, flags such as the `from` target or a `catch` capture) and its children **in source order**, one node per line with indentation, error nodes included. A small test-only executable `nex_syntax_dump` prints it for a file, so two processes can be compared; both the in-process and the cross-process comparison use the full dump. The dump lives in the tests and has no contract. Completeness is tested, not assumed: the dump walks the tree with `std::visit` over every alternative (a new alternative fails to compile), and a field-sensitivity test parses pairs of programs that differ in exactly one field or one child's position and requires different dumps for every field of every production.

### Rejected alternatives

| Alternative | Why not |
|---|---|
| Pointer tree in a `pmr` arena | Gives no dense IDs for slice 14's cache and slices 4 to 9's side tables, and architecture asks for IDs. Chosen against by the user [Q1] |
| One uniform `Node` with a kind tag | Weakest typing for the slices that consume the tree [Q1] |
| Item-level recovery only | Finds independent errors only across items, so two errors in one function body count as one [Q2] |
| Synthetic closing tokens | More state and a risk of fabricated follow-on errors, with no consumer in this slice [Q2] |
| Diagnostics-only determinism; a public `--emit=ast` | The first cannot see a nondeterministic tree. The second commits to a format that slices 4 to 9 must keep changing [Q3] |
| A separate `nex_lexer` target | One more target for a component only the parser uses [Q5] |
| Corpus runner through `corpus_lint`'s header parser | Couples to a slice 1 file under refactor [Q6] |
| Corpus run only through `nex check`, or only in process | Both are kept: the in-process runner names the file and line of a failure directly, and the end-to-end run over the whole corpus tests the driver, the renderers and the exit status, as the master plan's test seams ask [Q6, 6A] |
| A wall-clock or throughput gate, including a wall-clock linear-scaling test | Flaky across machines and load. Linear scaling is gated on deterministic operation counts instead, and timings are recorded, not gated [Q4, 4A] |
| Lazy, on-demand tokens | Would save memory but couples the parser to lexer state and complicates the `>=` split. Not asked, see the assumptions below |

### Assumptions made without asking (veto at approval)

1. The lexer is eager and returns all tokens at once.
2. Comments and doc comments are not retained.
3. The public parser entry is the whole file. Tests that need an expression, statement, type or pattern wrap it in a `fn` body or declaration, so no fragment entry point exists only for tests.
4. The depth limit is 256, counted per level of nesting on one counter shared by every recursive path (revision 4).
5. A lexical error is always reported, even inside a region that the parser skips. The one exception is ill-formed UTF-8: only the first ill-formed sequence of a file gets a diagnostic (as slice 2 does, and its test `OnlyTheFirstInvalidByteIsReported` pins); later ones are `error` tokens with no diagnostic (revision 3).
6. The ADR for these decisions takes the next free number at write time (0010 today).
7. A test-only executable `nex_syntax_dump` exists for the two-process comparison.

## Shared files touched

Each edit is a few lines, and none is in `compiler/support/`.

| File | Edit |
|---|---|
| `CMakeLists.txt` | One `add_subdirectory(compiler/frontend)` |
| `tools/nex/CMakeLists.txt` | Link `nex_frontend` into `nex_cli` |
| `tools/nex/check.cpp` | Replace the `first_invalid_utf8` check and its `malformed_utf8` helper with a call to `parse` |
| `tests/unit/CMakeLists.txt` | One block at the end for the frontend tests |
| `tests/e2e/CMakeLists.txt` and a new `tests/e2e/run_corpus_case.cmake` | One block at the end for the whole-corpus run and the two-process comparison. The new script checks the diagnostic's line, read from the JSON with CMake's `string(JSON)`. `run_nex_check.cmake` is not modified (revision 3) |
| `docs/contracts/diagnostic-codes.md` | One row: NX0104 |
| `docs/contracts/diagnostics-json.md` | One paragraph in the `nex check` section: syntax diagnostics, and NX0101 now comes from the lexer |
| `docs/architecture.md` | Status line, the `nex_frontend` row, a short section on tokens, tree and recovery |
| `docs/decisions/` | One ADR for tree layout, recovery granularity, the determinism definition and NX0104 |
| `docs/language/reference.md`, a corpus program | Only if the parser finds a defect, and only after asking |

## Risks

| Risk | Mitigation |
|---|---|
| The hand-written grammar has an ambiguity or an inconsistency that no one has found | Tests are written from the reference's own accept and reject lines first. A disagreement stops the work and goes to an ADR and the user, and the corpus is not edited silently |
| Newline rules interact: `match` claiming `{`, `catch` blocks, a leading `.`, a trailing `>` | The ADR 0005 test list, each case in LF and CRLF, plus the backlog cases (`return` then `.case`, `>` breaks inside and outside parentheses, nested `match` and `catch`, `>=` after type arguments) with parse and range checked |
| Recovery cascades into follow-on errors | The guarantees above, the one-diagnostic rule for every syntax-error corpus program, and a seeded fuzz test |
| Stack overflow on deep input, in the parser or in any code that walks the tree | Depth limit with NX0104 and a test at 255, 256, 257 and 100,000 levels, for each site and for mixed sites. Flat tree storage. **The depth limit bounds the parser's recursion, not the height of the tree**: binary, postfix and `catch` chains are loops that build left-deep trees of any height, so every walker in the compiler (the dump, the validator, and every later pass) must be iterative or bounded; the dump and validator are tested on a 100,000-term chain with a linear-output digest (revision 4) |
| Off-by-one in the NX0102 line (NL counts on the line it ends, EOF on the last line) | The seven syntax-error corpus programs and the reference's reject lines pin it |
| Slice 2's interfaces change under the two in-flight refactors | The dependency table above, a single UTF-8 adapter, and no edits under `compiler/support/` |
| Tokens and nodes take 32-bit offsets and IDs, so a file near 4 GiB could overflow an ID | Accepted. A file under 4 GiB has fewer than 2^32 tokens and every node covers at least one token, but a test with such a file is not practical, so this is a recorded gap |
| A hidden super-linear path that the operation counters do not count (a string copy, a vector erase, a rescan inside a helper) | The counters sit at the cursor, node creation, recovery skipping and the bracket stack, and the scaling test runs several input families, including recovery-heavy and one-line-of-5-MB inputs. Wall-clock timings of the same inputs are recorded in the ledger and compared with the counts, so a divergence is noticed in review. This is a limit of the gate, stated, not a proof of linearity |
| The determinism dump omits a field, so a difference in it passes | The dump is a full `std::visit` over every alternative, and the field-sensitivity test fails if changing any one field leaves the dump equal |

## Test seams

- `lex`, `parse`, and the tree, token and statistics types (`LexStats`, `ParseStats`), called directly by unit tests.
- `run_check` (unit tests) and the built `nex check [--json]` (e2e).
- The test-only dump and range validator, and the `nex_syntax_dump` executable.
- The corpus runner, which reads the `expect:` header itself (format in [conformance-corpus](../contracts/conformance-corpus.md)).

## Acceptance criteria

Lexer

- [ ] Every token kind of the lexical grammar has an accepting test, including longest match (`..` over `.`, `->`, `=>`, `==`, `<=`), `0..n`, `1.` as `1` then `.`, `1_000.5`, `2.5e-3`, `1e9`, `0b1010_0101`, `0xdead_BEEF`, string escapes, the byte order mark, nested block comments, and the contextual words as ordinary identifiers. [plan]
- [ ] Each row of the reference's table of malformed tokens gives exactly one NX0101 at the stated place: bad digit separator (`1_`, `1__0`, `0x_FF`), number running into a letter, digit or `_` (`10u8`, `0b102`, `30s`), `0x` and `0b` with no digits, unterminated string and comment, unknown escape, a character that starts no token (`&`, `é`, a control character, a CR without LF), ill-formed UTF-8 (the first sequence of a file only), and `'a'` (one token, one NX0101 at the opening `'`). [plan]
- [ ] The lexer agrees with `first_invalid_utf8` on the offset of the first ill-formed sequence, over every one-byte and two-byte input and generated longer cases. [proposed]
- [ ] Each of the five newline rules has a test in LF and in CRLF form, plus: a `match` nested in call arguments, `match x catch { fallback() } {` then the arm `.a => 1` then `}`, two `match` heads in one statement, a block arm whose body continues a chain with a leading dot, a line ending in `>`, a closing `>` that starts a line inside `(` and the same break at the top level, a signature with `->` and `throws` on their own lines, and `x catch { fallback() } + 1` rejected beside `(x catch { fallback() }) + 1` accepted. [ADR 0005]

Parser

- [ ] Every one of the 115 productions has at least one accepting test, and every line of the reference's Grammar section that is marked rejected or `// error` has a rejecting test with its code and line. A disagreement between the reference and the parser is handled as in Constraints. [plan, ADR 0005]
- [ ] Precedence and associativity: each of the eight levels, left associativity of `+ - * / %`, `&&`, `||` and `catch`, right associativity of prefix `-` and `!`, `-a.b` as `-(a.b)`, `a + b catch c` as `(a + b) catch c`, `x catch 0 + 1` as `x catch (0 + 1)`, `fetch()?.decode()?`, and `a < b < c` rejected. [plan]
- [ ] The backlog cases parse as specified and their diagnostics have the stated range: `return` then a line starting with `.case`, `>` at the start of a line inside and outside parentheses, nested `match` and `catch` blocks, `>=` after type arguments. [backlog]
- [ ] An expression statement that is not a call, a call followed by `?` or `catch`, or a `match` is NX0103 at the first line of the statement, and one that is is accepted. [plan]

Corpus

- [ ] A CTest executable calls `parse` on every `.nex` file of every case under `tests/conformance/pass/` and `fail/` (106 programs, directory cases file by file). A `pass/` program gives no diagnostic. A `fail/` program whose code is outside NX0101 to NX0103 gives no syntax diagnostic. A `fail/` program with NX0101, NX0102 or NX0103 gives exactly one diagnostic, with that code, in the expected file and on the expected line. The runner reads `expect:` itself. [plan, Q6]
- [ ] **End-to-end over the whole corpus [6A, plan]**: `nex check --json` runs on every one of the 121 `.nex` files of the 106 programs (including both revisions of the two-revision cases), one CTest test per program, generated from the corpus directory. The expectation comes from the `expect:` header: for the file that a syntax-error program names (the seven are `bad_digit_separator`, `comptime_assert_with_message`, `expression_statement_not_call`, `from_two_names_syntax_error`, `number_runs_into_letter`, `struct_literal_in_if_head`, `unterminated_block_comment`) the run exits 1 and emits a schema-valid document with exactly one diagnostic, the expected code and the expected line; for every other file, of a `pass/` or a `fail/` program, it exits 0 and the document is empty, because syntax is all that slice 3 checks. The run uses the built `nex` binary, so it covers the driver, the renderers and the exit status. The count (106 programs, 121 files) is asserted, so a program added to the corpus is either covered or fails the test.

Recovery and robustness

- [ ] A file with independent errors in two items, and a file with independent errors in two statements of one block, each report two diagnostics and still parse the valid items and statements around them (checked in the tree dump). [plan, Q2]
- [ ] The guarantees listed under Recovery hold: at most one syntax diagnostic per recovery region, no syntax diagnostic from a lexical `error` token, ascending offsets, synchronisation only on `NL` tokens and braces at the right depth, no synthetic token in the tree, forward progress (every recovery step consumes a token unless at the end of the file), and termination on a seeded fuzz set (random bytes and shuffled token soups, a fixed seed, every input terminates and gives a tree whose ranges validate). [Q2, 2B, proposed]
- [ ] **The depth limit covers every recursive path [4A, Q7]**: for each function that the plan's inventory lists as able to reach itself, a generated input nested 255 and 256 levels deep parses with no diagnostic, 257 gives exactly one NX0104, and 100,000 levels give one NX0104 and no crash, in a Debug and a Release preset. A test fails when a recursive function is added to the parser without an entry in the inventory.
- [ ] **Linear scaling gated on operation counts [4A]**: for each of several generated input families (many small items, long statement lists, one very long line, long binary and call chains, nesting just under the limit repeated, and recovery-heavy files with an error in every item or statement), the `LexStats` and `ParseStats` counts for inputs of 1, 10 and 100 times a base size grow by no more than 1.5 times the size ratio, plus a fixed allowance that the plan states. The counts are deterministic, so the test cannot flake. The base size and the allowance are fixed in the plan. [4A, proposed bound]
- [ ] Wall-clock time, throughput (MB/s) and memory (peak working set, bytes per token and per node, heap allocations) of the same input families are measured in the release presets and recorded in the ledger with the machine, compiler, command and number of runs. They are not gated. [Q4, 4A]

Tree

- [ ] A range validator, run over every corpus tree and every unit-test tree, checks that every node has a span in its file (the tree's `FileId` is the source's; a node holds only offsets and the tree rebuilds the `Span`), that a child's span lies inside its parent's, that siblings are ordered and do not overlap, and that error nodes carry their skipped range. [plan]
- [ ] Parsing the same text twice in one process gives equal diagnostics and equal full dumps (spans, every meaningful field, child order), and two separate `nex_syntax_dump` runs and two separate `nex check --json` runs on every one of the 121 corpus files give byte-identical output. The field-sensitivity test described under the test dump passes. [plan, Q3, 3B]
- [ ] IDs are local to their tree [1A]: a test shows that an out-of-range ID is caught by the tree's bounds check in a hardened build, and that a tree built from a replaced revision reports the old `FileId`, which `SourceMap` then calls stale. An in-range ID used with the wrong tree cannot be detected, since an ID is a plain index. The header says so and the pairing rule above is the defence.

Driver and registry

- [ ] `nex check` and `nex check --json` report syntax diagnostics; NX0101 for ill-formed UTF-8 now comes from the lexer, with the same code and position, and the slice 2 tests keep their assertions. Test inputs that are not valid Nex modules (`let answer = 42`, a run of `a`, `let <bad byte>( = 1`) are rewritten to valid Nex and their expected columns recomputed, because the grammar rejects them (revision 3). [plan]
- [ ] `diagnostic-codes.md` has the NX0104 row, `corpus_lint` still passes on the corpus, and `nex_frontend` defines NX0102, NX0103 and NX0104 as constants. [Q7]

Quality and records

- [ ] All C++ follows cpp-style: the strict flag sets build with no warning on `clang-cl`, `msvc` and `gcc` presets in Debug and Release, `format-check` is clean on all six, `tidy` is clean on the four `clang-cl` and `msvc` presets, with no new suppression other than the `misc-no-recursion` ones above, and the reviewer checks the idiom checklist. [plan]
- [ ] `ctest` passes on all six presets: the 162 existing tests and the new ones. Any test skipped on a platform is named. [plan]
- [ ] The ADR is written, `docs/architecture.md` and `docs/contracts/diagnostics-json.md` are updated, the master plan's slice 3 boxes are ticked on this evidence only, and the ledger records every measurement with the machine, compiler, command and number of runs. [plan]
- [ ] With more than 1,000 diagnostics, `nex check` reports exactly the first 1,000 of the uncapped list and one `NX0105` note with the number suppressed; with 1,000 or fewer it reports no note. Tree and `ParseStats` are equal at every limit. `--max-errors` is accepted and a bad value is a usage error. The release memory measurements before and after are recorded in the ledger. [D6]

## Open questions

None. The seven assumptions above are marked for veto. The exact signatures, the base size and bound of the linear-scaling test, and the order of the work are for the plan.

## Size

One slice, larger than slice 2 (whose non-test C++ is about 1,700 lines): a lexer, a parser for 115 productions, recovery, a test dump and a corpus runner. No line count is estimated. The plan will split it into vertical steps (lexer, expression parser, statements, items, recovery and depth limit, driver, corpus runner, measurements).

## Revision 4 additions (architecture review, approved 14 December 2026)

Each is binding. The reasoning, the measurements and the rejected alternatives are in [the review](../plans/slice-3-architecture-review.md) and ADR 0010 (written at step 15).

- **Storage [D1].** Node lists (path segments, type arguments, import items, later parameters, arguments, members) are reached through opaque handles and a read-only accessor (`std::span<const T> SyntaxTree::list(handle)`), never through a `std::vector` member. Typed arenas, variants, tree-local IDs and flat destruction stay. A bounded checkpoint (plan step 4a') builds pooled lists with 8-byte local ranges and keeps them if, on the deterministic pass rule (identical behaviour on every test, at most 0.01 heap allocations per node on every workload, retained bytes no worse than before, no reproducible time regression), they win; otherwise the vector-backed layout stays behind the same accessor. Compact preorder rows, interning and an explicit parse stack are rejected for this slice.
- **Recovery rule R [D3]**: invalid input only. With a line break pending, no brace or match body open and the next token one of `pub fn struct enum interface impl import type const comptime @`, the lexer pops every open `(` and `[`, resets the base `match` claim counter and emits the `NL` that rule 2 or rule 4 would have suppressed. It amends the newline rules of [ADR 0005](../decisions/0005-statement-continuation.md) for invalid input; a valid program is not changed. Required evidence: a counter `LexStats::recovery_breaks` that is 0 on every valid program, every corpus file, every accepted example of the reference and every generated valid input, and token streams identical to the streams without rule R on all of them. `test` is not an item starter for this rule (it is contextual), and valid local `const` and `comptime assert` statements and contextual identifiers are protected by tests.
- **Unclosed body rule [D4]**: at a statement start inside a function body, a token that cannot start a statement but unambiguously starts an item or member ends the body. One NX0102 is reported, the declaration becomes an error declaration, no token is inserted or fabricated, the following declaration parses, and forward progress is guaranteed. It is not a synthetic closer. Valid local `const` and `comptime assert` statements and contextual identifiers are protected by tests.
- **Split `>=` and the validator**: a non-token-boundary endpoint is valid only one byte into a `>=` token that the parser split, as the end of a type that has type arguments, or as the begin of an error node. Negative controls: inside an identifier, inside `==`, `<=` or `=>`, at an unsplit `a >= b`, or the begin of a non-error node.
- **Validity**: when an item fails, the arenas are rolled back to their size at the start of the region, and the validator requires every node to be reachable from `items()` exactly once.
- **GCC**: the lexer's `std::ranges::shift_left` is replaced by `std::ranges::rotate(recent_, std::next(recent_.begin()))`; every step runs a GCC syntax check of the frontend and the new tests, and a `gcc-debug` build and test run happens at the close of step 4a and at each later checkpoint (not only at step 15).
- **Diagnostics ordering**: scanning and parsing are linear; merging and ordering the diagnostics is O(d log d) in their number d, and the header says so. The linear counters do not cover it, and the scaling gate states this.
- **Error-dense input [D6, decided 16 December 2026]**: `parse` keeps the first 1,000 lexical and syntax diagnostics in ascending offset order. Later ones are counted and not stored. When any are suppressed, the list ends with one `NX0105` diagnostic of severity `note`, placed at the first suppressed one, whose message gives the count. The limit can be changed for testing and debugging: an option of `parse`, and `nex check --max-errors=<n>`, where 0 means no limit. The limit changes no token, no tree and no `ParseStats`. The JSON format is unchanged. Before it, 1,000,000 error regions peaked at about 627 MB and 10 MiB of `$` at about 2.8 GB; a memory benchmark after it records the change.

## Corrections after approval (16 December 2026)

Made at plan step 15, after the build, so that this spec says what was built. Each item names the text it corrects, what the build does, and its ledger ruling or step. The approved text above is not edited and no criterion is ticked. Where an item and the text above differ, the item holds. Ledger: [docs/plans/slice-3-lexer-parser.progress.md](../plans/slice-3-lexer-parser.progress.md). Decisions and measurements: [ADR 0010](../decisions/0010-syntax-tree-and-recovery.md).

1. **Shared-files table, row `tests/e2e/CMakeLists.txt`.** The row says `run_nex_check.cmake` is not modified (revision 3). It was modified in commit 13b2ec3 (step 12, ledger ruling 9): the script takes an optional `EXPECT_LINE`, checked with `EXPECT_CODE`, and `tests/e2e/CMakeLists.txt` passes a `LINE` argument to it. The new `run_corpus_case.cmake` reads the line itself.
2. **"The 162 existing tests"** (Driver, and the Quality criterion "ctest passes"). 162 was slice 2's count before the merged refactor. The base had 196 tests, one of them skipped (ledger, baseline at db08fe9). Step 12 rewrote the inputs of 17 of them (13 unit, 4 e2e), as revision 3 allows, and removed none. Those 17 do not pass unchanged.
3. **Recovery synchronises only on `NL` tokens and braces** (Recovery, first paragraph; criterion "synchronisation only on `NL` tokens and braces at the right depth"). The build also synchronises on boundary tokens and body enders (ledger rulings 95 and 97, step 10b). The item scan stops, past the failing token at any depth, at `struct`, `enum`, `interface`, `impl`, `import` and `type`, and at `test` before a string. The statement scan stops at the function-body enders `struct enum interface impl import type fn pub @` and at `test` before a string. An unclosed body ends at its enders with one NX0102 and no inserted token.
4. **"So the work is linear"** (Recovery, guarantees). Holds at a fixed nesting depth. A failing nest is rescanned once for each failing level, up to about 249 steps per token at the depth cap for nested `if`/`else` (step 10c; ledger ruling 8, step 14a). The file cost is linear, with that constant.
5. **"Independent valid items and statements around an error still parse"** (Recovery, guarantees). Holds for items and statements on their own lines. On the same line after a broken item, a valid item can become part of a silent error region (ledger ruling 96, probes d and o; pinned as limitations by tests).
6. **"Equal full dumps"** (Test tree dump, and the determinism criterion). In process, `parse_checked` compares the indented dump only for trees of up to 2,000 nodes, and always compares the structural digest (ledger, step 4b; `tests/unit/parse_fixture.hpp`). The two-process comparison uses the full dump.
7. **The 100,000-term chain** (Risks, "stack overflow"). The validator and the digest run on it; the indented dump does not, because its output is quadratic (ledger, steps 4b and 11; `tests/unit/depth_test.cpp`).
8. **Tidy** (Quality criterion, and the process). Full-set clang-tidy runs were checkpoints after steps 7 and 14b, by the maintainer's rulings (ledger, process rulings of 14 December 2026; checkpoint 2 after step 14b fixed seven findings in four test files). C++ changed after the step 14b run is tidied only on the files it touches, and the ledger records which (ledger, ruling 38).
9. **NX0104 at a malformed token** (16 December 2026). The approved criterion "The depth limit covers every recursive path" says that "257 gives exactly one NX0104". When the token that would start the 257th level is a malformed (`error`) token, no NX0104 is reported: its NX0101 is the only diagnostic, and a later ill-formed UTF-8 byte has none, because the lexer reports only the first ill-formed sequence of a file (`parser.cpp`, `report`; checked with `nex check`; ADR 0010, topic 4).
10. **Recovery after the branch review** (Recovery, "Item level" and the synchronisation rules; revision 4's "Unclosed body rule [D4]"; item 3 above; slice 3 step 20, ledger rulings 20 and 23; ADR 0010, topic 8). (a) At the start of a line, a word that starts an item counts as one only with what its item needs after it (`fn` and a name, `comptime assert`, `test` and a string); otherwise it is a wrong name, and ends no region and no body, except where an operand is wanted. With no brace, `(` or `[` open, the line break before the word still ends an item's region whatever follows it. (b) An unclosed body also ends where a name or punctuation is wanted, at such an item on a new line (`g(1`, then `fn good() {}`), not only at a statement start. (c) An import list, and a struct literal or a match of a constant, are braces of the module: an item start on a new line ends them, `const` and `comptime` included, but not inside a block of a match arm or a `catch`. (d) `test` before a string on a new line is an item where an operand is wanted outside every body. (e) An assignment target is a name, a member or an index: a slice is rejected. Where (a) does not hold, and the other limits, are in ADR 0010, topic 8.
11. **What counts as a measurement** (criterion 23; maintainer instruction, 16 December 2026). The measurements that criterion 23 covers are those of the step 19 record in the ledger and its verification entries: each has the machine, compiler, command and run count. Older figures that cannot be reproduced from the repository are marked as working notes, in the ledger and where ADR 0010 or the architecture quote them. They informed decisions and are not evidence. This includes the stack use at 256 levels named under "Depth limit" (step 11; its probe is not committed) and the layout timings of the step 4a' checkpoint.
