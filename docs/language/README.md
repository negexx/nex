# Nex language documentation

- [Language reference](reference.md) covers the basic concepts, syntax and examples.
- [Feature catalogue](features.md) lists design options, their costs and the tests needed to evaluate them.
- [Motorwatch proposal](motorwatch-proposal.md) explores array inference from later uses, direct element loops and optional library helpers.
- [Library design priorities](library-priorities.md) outlines the API contracts for decoding, ownership, file replay and future workloads.
- [Slice 12 Vec API](../specs/2026-12-27-slice-12-vec.md) compares growable arrays in five languages and proposes the successor to today's `Buffer<T>`.
- [Slice 12 View and ViewMut API](../specs/2026-12-27-slice-12-views.md) covers shared reads, exclusive writes, checked ranges and overlapping copies.
- API and design proposals: [views](views.md), [buffers](buffers.md), [deques](deques.md), [maps](maps.md), [sorted maps](sorted-maps.md), [priority queues](priority-queues.md), [pools](pools.md) and [text](text.md).
- System and language proposals: [files and byte streams](file-io.md), [threads](threads.md), [operators and conversions](operator-reference.md) and [resource management](resource-management-and-destructors.md).
- [Feature audit](https://github.com/negexx/nex/blob/765a180/docs/reviews/feature-audit.md#owner-decisions) records the 47 owner decisions of 23 December 2026, and [ADR 0021](../decisions/0021-feature-audit-rulings.md) (accepted) records them as rulings.
- [Overview](../../Nex.md) explains the goals of Nex.
- [Decision records](../decisions/0003-language-surface.md) preserve the rationale for accepted choices.
- [Master plan](../specs/2026-12-12-nex-master-plan.md) tracks implementation and acceptance tests.

Edit the Markdown directly. Keep section headings stable for links and update the [Basic concepts index](reference.md#basic-concepts) when adding topics. The [grammar](reference.md#grammar) is complete in the reference. The diagnostic scheme is [ADR 0004](../decisions/0004-diagnostic-codes.md), and its [registry](../contracts.md#diagnostic-codes) lists each code that the reference names. The [corpus contract](../contracts.md#conformance-corpus-format) and its 158 cases under [tests/conformance/](../../tests/conformance) exist, and a [blind review](https://github.com/negexx/nex/blob/765a180/docs/reviews/slice-1-corpus-prediction.md) predicted the outcomes of the 103 it then had. Since slice 6, `nex check` checks the syntax, names, types, results, required constants, constraints and conformances of every case. Since slice 8 it also checks moves (NX0203, NX0210 and NX0211), mutable places (NX0207), the view headers (NX0206, NX0208), the origin of each returned view (NX0205) and loans and view lifetimes (NX0201, NX0202, NX0204 and NX0209), also through the results of calls and calls that may store a view. The grammar decisions are in [ADR 0005](../decisions/0005-statement-continuation.md), [ADR 0006](../decisions/0006-origin-clause.md) and [ADR 0007](../decisions/0007-grammar-judgment-calls.md).
