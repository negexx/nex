# Evaluating a Nex feature

How to judge one feature or topic of Nex. An evaluation is advice; only an accepted [ADR](decisions/) binds the project.

## Rules

1. Gates come before scores. A pleasant feature that fails a gate fails.
2. Compare against alternatives that do the same job, including "do without it" and the simplest library version.
3. Use real programs, including the awkward cases, not only the showcase example.
4. Label every claim with its evidence level.
5. State what would change the verdict before testing.
6. Do not claim a performance result without a measurement.
7. "Unknown" is a valid answer. Do not score a guess.
8. Check an earlier ruling before reopening it: the ADRs, then the [proposals](proposals/README.md).

## Evidence levels

| Level | Meaning |
|---|---|
| Specified | Written in the reference, a proposal or an ADR. Cite the file and line. |
| Checked | `nex check` accepts or rejects a program as described. |
| Built | `nex build` compiles it and the program behaves as described. |
| Measured | A repeatable measurement exists, with its method. |
| Judgment | The evaluator's opinion. |

A passing `nex check` does not show that the program compiles.

## Gates

Each is pass, fail or unknown.

1. **Safety:** safe code cannot use it to break memory safety.
2. **Cleanup:** every resource is released exactly once on every path, apart from traps.
3. **Visible cost:** allocation, copying, blocking, synchronisation and dynamic dispatch can be found from the source or the API.
4. **No mandatory runtime:** it needs no garbage collector, global allocator or scheduler.
5. **Frontend independence:** checking it does not need LLVM.

## Core questions

1. **Need:** what problem does it solve, for which first use case, and what is the simplest alternative?
2. **Reading:** can a reader tell who owns the data, what can change and what work a call might do?
3. **Writing:** how much ceremony does the common case need? How does it look in the awkward case?
4. **Diagnostics:** can a newcomer predict the behaviour and fix the error message?
5. **Cost:** runtime, result and value size, compile time, binary size and compiler complexity.
6. **Interaction:** ownership, borrowing, cleanup, errors, generics, modules and C.
7. **Change:** what breaks for callers when code that uses it changes?
8. **Rejected programs:** which correct programs does it refuse, and what is the workaround?
9. **Rejection test:** what evidence would justify removing or redesigning it?

Add two to four questions for the feature itself. Examples: how error types combine; how much code a generic duplicates; whether a concurrency feature rules out data races.

## Scores

Score only after the gates. 1 is poor, 3 is acceptable with known costs, 5 is better than the alternatives compared.

| Criterion | Weight | Questions |
|---|---|---|
| Need | 3 | 1 |
| Clarity for the reader | 3 | 2 |
| Cost | 2 | 5 |
| Interaction with the language | 2 | 6, 7 |
| Ease of use and diagnostics | 2 | 3, 4 |
| Expressiveness | 1 | 8 |

The total is the weighted average of the scored criteria. List the unknown ones beside it; if they carry more than 4 of the 13 weight points, give no total.

## Verdict

- **Keep:** gates pass and no change is needed.
- **Revise:** the idea holds; name the change.
- **Defer:** not needed for the current goal, or the evidence is missing; name what would reopen it.
- **Reject:** fails a gate or loses to a simpler alternative.

A failed gate means Revise or Reject. An unknown gate rules out Keep.

## Report

1. Feature, date and the commit evaluated.
2. Verdict in one sentence.
3. Gates, with evidence.
4. Core and feature-specific answers, each with its evidence level.
5. Scores and total.
6. Alternatives compared. Mark any claim about another language that was not checked against its documentation.
7. Top risks and the rejection test.
8. Open questions for the owner.

## Running evaluations

One Opus subagent per feature, in parallel. Each reads this file, [Nex.md](../Nex.md), the [reference](reference.md) and the ADRs and proposals for its feature, and returns the report without editing the repository. Evaluators do not build the compiler; several builds at once would exceed the CPU limit. The coordinator checks surprising claims and compares the scores across features before presenting them. Each report is saved in [reviews/evaluations](reviews/evaluations/README.md) and added to its comparison table.
