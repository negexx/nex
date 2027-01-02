# Proposals

Active non-binding design drafts. **Nothing here is binding** unless an [accepted decision record](../decisions) says so; what the language does today is in the [reference](../reference.md), and the consolidated surface direction is in [ADR 0060](../decisions/0060-language-surface-and-ownership-simplification.md).

## Language

| Proposal | Topic |
|---|---|
| [Operators and conversions](language/operators.md) | Integer, float, bitwise, shift and named conversion rules |
| [Resource management](language/ownership.md) | Ownership, deterministic cleanup and `drop {}` blocks |

## API

| Proposal | Topic |
|---|---|
| [Arenas](api/allocation/arenas.md) | Scoped arena allocation |
| [Vec](api/collections/vec.md) | Growable contiguous collection |
| [Map](api/collections/map.md) | Insertion-ordered dense hash map |
| [Views](api/collections/views.md) | `View<T>` and `ViewMut<T>` operations |
| [Files](api/system/files.md) | Hosted file I/O and streams |
| [String](api/text/string.md) | Owned UTF-8 text |
| [Formatting](api/text/formatting.md) | Checked formatting to writers and buffers |
| [Parsing](api/text/parsing.md) | Allocation-free text and number parsing |
