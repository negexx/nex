# Ledger: plan docs/plans/2026-12-15-review-triage.md
Issue: #6

- Mode standard. Branch `ultraflow/review-triage` in `.claude/worktrees/review-triage`, from main 1b85f88.
- Ruling: the final branch review is run by a fresh agent on claude-opus-5-5 at medium effort, as the user asked, not by the configured Codex branch-reviewer — the user asked for it — it costs a different reviewer family than the project default.
- Ruling: the ownership rulings cover an `edit` ViewMut parameter only; a local ViewMut formed from an owner stays returnable and a `take` ViewMut return stays NX0206 under rule 4 — the plan check found the take sentence contradicted ADR 0006 and rule 4 — if wrong, a later slice reopens the returned-reborrow question.
- Ruling: corpus programs, `coverage.txt` and counts are not touched in this branch (user decision), so a conflict found in step 6a stops the step and goes to the user.
- Plan check: claude-opus-5-5 (medium) found 3 blockers and 10 majors; all fixed in the plan, not re-checked.
- Step 1: implementer sonnet — high complexity.
- Step 1: review PASS_WITH_MINORS (sonnet reviewer). Fixed: cpp-style.md line 14 reworded for the allowed `#pragma warning`. Accepted: no test reaches the `native_path` error branch (needs code page 65001 or an unmappable byte); the redundant-looking `std::span` stays because clang-tidy `bugprone-suspicious-stringview-data-usage` flags `path.data()` beside a length; the e2e gate skips silently at configure time on other code pages, which the plan accepts.
- Step 1: complete (commits 328a722..80cd302 plus the cpp-style wording commit, check: ctest gcc-debug, clang-cl-debug, msvc-debug 200/200, format-check and tidy clean -> pass)
- Step 2: review skipped — a CMake filter and contract text with no program logic; I read the diff and ran the check myself (tests-off tidy on clang-cl: 8 files, exit 0; before the edit it failed with 621 errors in 8 test files).
- Step 2: complete (commits 98176c9..7d48abf, check: tidy with NEX_BUILD_TESTS=OFF on clang-cl-debug -> exit 0; tests-on tidy and format-check clean per the implementer's report)
- Note: the implementer commits carry a `Co-Authored-By: Claude Sonnet 5.5` trailer because the briefs asked for it; Haiku 5.5 wrote step 2. Left as is, to keep one trailer across the branch.
- Step 3: review PASS_WITH_MINORS (sonnet reviewer). Fixed: added `nex_json_validate_expect_invalid_after_schema_is_usage` (`<schema> --expect-invalid`, status 2), run on gcc-debug.
- Step 3: complete (commits f7dcad4..71a0c13 plus the extra usage test, check: ctest -R "nex_json_validate|nex_check|JsonRender|JsonSchema" gcc-debug 30/30 and clang-cl-debug -> pass; full ctest 204/204 on both per the implementer; format-check and tidy clean per the implementer)
- Step 4: review PASS_WITH_MINORS (sonnet reviewer). Fixed: conformance-corpus.md line 35 now says coverage.txt must be a regular file and that a symbolic link registry cannot be read. Accepted: no test covers a symlinked registry or manifest (not in the plan; the MinGW run skips symlink checks); `path.extension().generic_string()` at two sites is a comparison only and is old behaviour.
- Step 4: complete (commits 71a0c13..5cb5c43 plus the contract wording, check: ctest -R corpus_lint gcc-debug and clang-cl-debug 2/2, real corpus 37 pass, 69 fail, 105 manifest entries -> pass; full ctest 204/204 on both, format-check and tidy clean per the implementer)
