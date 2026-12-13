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
