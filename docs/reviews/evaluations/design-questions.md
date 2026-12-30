# Design questions

Short answers given while evaluating, 28 December 2026. Opinions, not decisions.

## Should features move to std?

Move something to std when a library can do it with the same meaning. Control flow that leaves the caller (`throw`, `?`, `catch` with `return`) cannot. Fewer special cases also makes the language smaller: a `match` arm that always leaves could take any type.

## Add closures?

Yes, as a small first version: passed to a function, never stored or returned. After call-site `edit` and ADR 0021 rulings 12 and 13. Not scored; code size and build time are unmeasured. See [the proposal](../../proposals/language/closures.md).

## Replace `throw` with a std function?

No. With a helper `fn fail() -> Result<void, E>`, `fail()?` already works as a guard (`nex check`, exit 0). But the checker does not know it never succeeds, so as the last statement of a `u32` function it is NX0504. Fixing that needs a never type, which adds more to the language than removing `throw` takes away. The other route, `return .err(x)`, is still language syntax and is NX0405 in a `throws` function today.
