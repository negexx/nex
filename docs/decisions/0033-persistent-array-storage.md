# 0033. The nodes of persistent arrays lie in chunks

- Status: proposed
- Date: 2026-12-26

## Context

The type arguments of instances and the binding states of inference are hash-consed arrays with 76-byte nodes in one vector. In two worst-case programs their storage holds 55.8% and 31.8% of the live memory at the peak. When the vector grows, the old and the new copy are both live. Its table holds only numbers, so growing it hashes every node again. See the [slice 6 refactor spec](../specs/2026-12-26-slice-6-refactor.md).

## Decision

- Nodes lie in chunks of one size, and no node moves. A reference to a node stays valid as long as the arrays do.
- A node is numbered in the order of its creation, and an equal node gets the number it has. This is a contract: the order of types and lists reaches diagnostics.
- The number of nodes that an operation makes is part of its behaviour, and tests pin it.
- Kept only if step 7 of the [plan](../plans/slice-6-refactor.md) meets its threshold: a slot of the table holds the number of a node and 32 bits of its hash, so that growth reads no node.

## Consequences

- The peak no longer has a second copy of the nodes. The gain is recorded in the results file of the refactor.
- The last chunk has unused room, at most one chunk for each store.
- A stored hash costs 8 to 16 bytes for each node, and about 16 more for a moment while the table grows. It is refused if it takes back the memory that the chunks save.
- To revisit: nodes of variable length, if a profile of ordinary programs asks for them.
