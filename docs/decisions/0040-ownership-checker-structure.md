# 0040. The structure of the ownership checker

- Status: accepted by the owner on 29 December 2026
- Date: 2026-12-29

## Context

Two files of `compiler/analysis/ownership/`, `holders.cpp` and `loans.cpp`, held several separate parts each. The types that every checker shares were in the header of the move checker, and each checker found the reached blocks of a graph again ([spec](../specs/2026-12-29-slice-8-refactor.md)). The change keeps the output of every input that was compared, and changes no rule of [ADR 0020](0020-loan-checking.md) or [ADR 0024](0024-cleanup-plan.md).

## Decision

- **The block walks stay separate.** There are five, over sets of 64: `Liveness`, `NextUses`, `Cover`, `MovedAnalysis` and `HeldAnalysis`. They differ in direction, stop rule, queue and kept state.
- **The facts of a graph have one owner for one check.** `GraphFacts`, in `walk.hpp`, holds the reached blocks and the edges between them. `ownership.cpp` makes it once for each graph and hands it to the three checkers, which refer to it, so it outlives them. `plan_cleanup` runs in another command stage and finds its own.
- **What every checker shares has its own headers.** `findings.hpp` holds what a checker finds and how the findings are cut at the limit. `walk.hpp` holds the small rules of the walks and the order of the source.
- **The holders are a file for each part:** `liveness`, `versions`, `spread_order.hpp`, `matching`, `next_uses`, `handovers`, and `holders.cpp` for the members of `Holders` and the evidence.
- **The loans are a file for each part:** `loan_scan` (the accesses and the loans), `loan_cover` (the loan that each edit and move is under), `loan_reports` (one report for each access, in source order), and `loans.cpp` for what outlives its owner and the checker that explains.
- **A late view comes from one thing.** `Late` holds a `std::variant` of the handover and the ended block, in place of two optionals of which exactly one was set.

## Alternatives

- **One generic solver for the walks.** It would need a setting for each difference, in the code where a mistake accepts a dangling view.
- **One walk for mutability, moves and loans.** It would change the rank and the order of findings, which are fixed.
- **Splitting `cleanup.cpp` too.** It has one consumer and the thinnest exact tests.

## Consequences

- A check finds the reached blocks and the edges once for its checkers. No speed or memory gain is claimed.
- The parts of the holders are joined by small headers, so a change to one of them may now cross files.
