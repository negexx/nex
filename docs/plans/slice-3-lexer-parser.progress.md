# Ledger: plan docs/plans/slice-3-lexer-parser.md
Issue: #4
Base: main 1b85f88 (slice 2 and its refactor merged). Branch ultraflow/slice-3 (renamed from claude/slice-3-spec-98396c). Spec commit 0e028d8, plan 0ddb127, spec revision 3 db08fe9.
User approvals (14 Dec 2026, in chat): spec revision 2 approved; start of planning and implementation in this session; spec revision 3 (the three corrections in the plan) approved.
Plan check: Opus medium reviewer, 4 blockers and 9 majors, fixed in the plan before execution.
Ruling: this session executes the plan although the user's memory prefers a fresh session per slice — the user said "u can start with plans and implementation" in this session — a long history costs context, the ledger and git log let a later session resume.
Baseline (orchestrator, 14 Dec 2026): configure, build and ctest on clang-cl-debug at db08fe9: 196/196 pass, CheckCommand.NonRegularFileIsNx0001 skipped. (The slice 2 ledger said 162 before the merged refactor; the suite is now 196.)
Build helper (scratchpad, not in the repo): `nx.sh gate <preset> [ctest -R filter]` and `nx.sh lint <preset>` wrap the MSVC environment, the pinned LLVM 23.1.7 on PATH and VCPKG_ROOT.
Step 1: implementer sonnet — high complexity.
Step 1: review (Sonnet reviewer): no blockers; 2 majors (stray cmake_test_discovery json from gtest_discover_tests WORKING_DIRECTORY; no test for lone CR ending a line comment) and 11 minors, all fixed in ef15b7c.
Plan fix: step 1 text now says 27 keywords and 12 reserved words (reference.md lists 27 and 12; the plan said 25 and 18).
Ruling: a lone CR inside a block comment is comment text (no diagnostic, not a line break) — reference block_char is any scalar; a lone CR ending a line comment is NX0101 — keeps the reference table row "CR without LF"; costs a rule change in step 3 if the reference later says otherwise.
Ruling: tests find the repo root from parse_fixture.hpp's source_location (repo_root()), not from the ctest working directory — gtest_discover_tests WORKING_DIRECTORY left a stray json in the repo root — none if wrong.
Note for later steps: MSVC STL rejects std::ranges::find on a 12-byte Token (vectorised find static_assert); use find_if/any_of. LexStats::bytes_examined is a scan-step count (non-ASCII lead byte counts twice). Lexer diagnostics are not promised in offset order; parse sorts. skip_block_comment returns true when it held an LF (step 3 uses it).
Step 1: complete (commits 10f459e..ef15b7c, check: nx.sh gate clang-cl-debug -> 229/229 pass, 1 pre-existing skip; nx.sh lint clang-cl-debug -> format-check and tidy 0 errors, 0 warnings; git status clean)
