# 0004 · Diagnostic codes

**Accepted** · 13 December 2026 · Nex Draft 0.2

## Context

The [conformance corpus](../contracts.md#conformance-corpus-format) states each rejected program as a code and a line, `expect: NXnnnn line N`. [`corpus_lint`](../contracts.md#registry) reports a code that has no row in the [registry](../contracts.md#diagnostic-codes), so the corpus cannot use a code before the scheme says what codes look like and what they mean. `Nex.md` already prints `error[NX0201]` for a view conflict, and slice 2 adds `nex check --json`, whose output tools read. A code has to stay the same while a check moves between passes and while its message is reworded.

## Decisions

| Question | Decision | Consequence |
|---|---|---|
| Code form | `NX` followed by four digits, `NXppnn`. `pp` is the phase group. `nn` runs from 00 to 99 within the group | Every code has six characters and matches `NX[0-9]{4}`, the pattern the registry and the corpus use |
| Groups | 00 driver and source input, 01 lexical and syntax, 02 ownership and borrowing, 03 names and modules, 04 types, 05 errors and results, 06 generics and constraints, 07 constants and compile-time, 08 attributes and foreign layout, 09 tests. The [registry](../contracts.md#groups) holds the table | Ten groups, each named for a part of the language |
| What a group names | The part of the language a rule belongs to, not the pass that reports it | A check can move to another pass without a new code. A reader finds the area of a rule from its code. An unknown attribute name is a name-resolution failure, so it is NX0301 in group 03, and group 08 holds only the rules about where a known attribute may appear and foreign layout, which the first version leaves unspecified |
| Pinned code | `NX0201` means cannot mutate or invalidate an owner while a view of it is live. It is the first row of group 02, and the registry starts at NX0101 | `Nex.md` already shows `error[NX0201]` for this rule |
| Reuse and retirement | A code is never reused. A retired code keeps its row, and its Meaning starts with `Retired:` | A program or tool that names a retired code still gets the same meaning |
| Message text | Messages and help text may change. Codes may not | The corpus matches the code and the line, never the message, so rewording breaks no program |
| Registry | `docs/contracts.md` has one table row per code, in code order. A `fail/` program whose code has no row is `unregistered-code`. A second row for a code is `registry` | A code enters the corpus only after its row exists |
| Machine output | `nex check --json` (slice 2) carries the code as an identifier, spelled as in the registry | Editors and scripts match a diagnostic by its code, not by its message |

## Alternatives and follow-up

Sequential numbers, assigned in the order that codes were added, are short. A number then says nothing about the part of the language, and the registry would need a separate index to group rules. Letters for each phase, such as `P` for parsing, tie a code to the pass that reports it. A check that moves to another pass would keep a code that now misleads. String names such as `unused-view` change when the wording changes, and the corpus matches `NXnnnn` in both the `expect:` header and the registry, so names would need a second scheme.

Adding a group or changing the form needs a new ADR, because the registry pattern and every existing code depend on it.

## Verification

`tests/conformance/tools/corpus_lint_test.cpp` checks both rules against fixtures in `tests/conformance/tools/fixtures/`. The `unregistered-code` case runs a program that expects `NX0299`, which has no row, and expects `[unregistered-code]` on that line. The `registry` case runs `registry-duplicate.md`, which repeats the `NX0201` row, and expects `[registry]` on the second row.

## Amendment 15 December 2026

The registry starts at `NX0001`, not `NX0101`, as the Pinned code row above says. Group 00 (driver and source input) holds `NX0001` and `NX0002`, which slice 2 added for reading source files. Their rows are defined in the [source input errors](../contracts.md#source-input-errors) of the diagnostics contract. The text above is kept as it was written on 13 December 2026.

## Note 29 December 2026

Slice 9 added group 10, lowering and native code (NX1001 to NX1004). The [registry](../contracts.md#groups) is the current list of groups.
