# Ledger: plan docs/plans/slice-1-language-reference.md
Issue: #2 (docs/backlog.md; the local tracker does not track labels, so the in-progress state is recorded here)
Ruling: restored docs/backlog.md and commented on #2 instead of creating a new issue — user chose this — none
Ruling: Draft 0.2 committed on main as f486556 before cutting ultraflow/slice-1 — user chose this — none
Ruling: corpus_lint exposes corpus_lint_run() so the test calls it in process — avoids spawning processes in the test — a later CMake slice may add a process-level test
Ruling: diagnostic scheme, statement continuation and origin clause rules decided in the plan — the spec leaves them to ADRs and a decision is needed to write the grammar — the reviewer in step 6 can still push back
Ruling: stray branch claude/slice-1-language-reference-caa105 (at c28459d) left alone — not created by this session's plan — none
Ruling: add a branch review (step 8) before ship, run with GPT-6.3 Astra at high effort instead of the configured gpt-6.2-sol — user asked for it; standard mode has no branch review by default — the model id is unverified until codex accepts it; if codex rejects `gpt-6.3-astra` ask the user for the exact id
Ruling: run codex directly with the swapped model id and leave ultraflow config/models.json unchanged — the config is shared across projects and has no per-project override — the project CLAUDE.md routing table still names gpt-6.2-sol for branch-reviewer
Step 1: implementer haiku reported DONE_WITH_CONCERNS (commit 430d6b3, test passes under cl, clang-cl and g++ per its report)
Step 1: review found no blockers, five test-gap majors and several minors; sent back to the implementer for one follow-up commit
Ruling: implementer commits carry the trailer of the model that wrote them (Haiku 5.5 for implementer steps) — accurate attribution — none
Step 2: implementer sonnet — high complexity; reported DONE_WITH_CONCERNS (commit 476af70: full grammar in reference.md, ADR 0005 and 0006 with open cases); review dispatched
Ruling: ADR 0005 open cases 1 to 3 — keep the grammar's behavior: `>` is not a continuation token, a newline is allowed before `->` and `throws` in declaration headers (not before `from` or `{`), and the `=>` continuation rule beats the match-arm rule — the written examples in Nex.md need these — step 4 rewrites the ADR "Open case" sections as decisions
Ruling: ADR 0006 open case 1 — zero eligible parameters with a view result is allowed only when every return path returns static data (string literals); a derived local view is NX0202; two or more eligible parameters require `from` — the reference says a literal is borrowed static text — a later slice may add an explicit static origin
Ruling: ADR 0006 open cases 2 and 3 — a `ViewMut` result needs an `edit` origin, and error types in `throws(E)` hold no views — silent in the plan, the safe choice for the first version — relaxing later is compatible
Ruling: grammar judgment calls (head restriction needing parentheses for struct literals in `if`, `for` and `match` heads, non-associative comparison, every parameter typed, `await` reserved, no raw multiline strings, no tuples or list patterns, `while`, `loop`, `break` and `continue` not reserved) — recorded as ADR 0007 in step 4 together with the invented forms (comma conformance list, `comptime assert` message, `fn f() => expr`), which the reviewer may cut — features.md calls raw strings Core while the reference calls them later, so the grammar follows the reference
Step 4 scope additions: fix stale line 9 of docs/language/README.md (says the grammar is open); resolve the ADR 0005 and 0006 open cases per the rulings above; ADR 0007 for the judgment calls
Step 2: review found no blockers, two majors (head-restriction scope, ADR 0005 wording vs open cases) and minors; sent back to the implementer with rulings, including resolving the ADR 0005 and 0006 open cases and the stale README and roadmap grammar wording (so those items leave step 4)
Ruling: plan "Shared decisions" text updated to match the match-arm exception and the ADR 0006 rulings — the earlier wording said "always" and contradicted the grammar — none
Ruling: a UTF-8 BOM at the start of a source file is skipped by the language, matching corpus_lint — Windows tools write BOMs — a later slice may reject it
Ruling: cut the comma conformance list and the comptime assert message form from the grammar — no source in Nex.md or features.md — can be re-added with evidence
Step 1: complete (commits 430d6b3, 3e02562; check: MSVC cl, clang-cl and g++ builds of corpus_lint_test -> pass per implementer; my own MSVC rebuild pending; follow-up review replaced by the implementer's 27-mutant check, 26 caught, the 27th caught by a crash, and by the branch review)
Step 2: complete (commits 476af70, a77c745; check: 115 productions defined once via throwaway cross-reference, review had no blockers, majors fixed; the grammar is hand-checked only)
Ruling: static data may be returned on any path even when an eligible origin exists — static data outlives every origin — a later slice may require an explicit static origin; step 3 states it in "Views and origins"
Ruling: the first version supports only `catch fallback_expression` in the corpus; `catch |e| { }` stays Draft with no corpus programs — the grammar leaves the block's value undefined — none
Step 3: implementer sonnet — high complexity; dispatched
Step 4 scope now: ADR 0004 (diagnostic scheme), ADR 0007 (grammar judgment calls), registry rows incl. NX0202; ADR 0005 and 0006 open cases already resolved in a77c745
