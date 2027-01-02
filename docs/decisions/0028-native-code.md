# 0028. Native code: layout, calls, traps and cleanup

- Status: accepted
- Date: 2026-12-26
- Amended by [ADR 0050](0050-vec-and-allocator-lowering.md): the layout of a `Vec`, its drop functions, and `Vec` leaves the unsupported list.
- Amended by [ADR 0057](0057-drop-block.md): drop functions. Not implemented.

## Context

The native backend, the C headers of slice 11 and the tests must agree on where the parts of a value are, and tests must be able to say so without LLVM. The owner ruled on 26 December 2026 that a `str` slice bound off a character boundary traps as `range` ([change record](../changes/slice-10-native-backend.md#spec)), which the IR of [ADR 0025](0025-ir-form-and-interpreter.md) did not check.

This record covers code generation by `nex_llvm`. The runtime, linking and the program contract are a later record (0029).

## Decision

### Type layout

`ir::Layouts` (`compiler/ir/layout.hpp`, in `nex_ir`, with no LLVM) gives the size, alignment and offsets of the types of a module for a 64-bit target.

| Type | Size in bytes | Alignment |
|---|---|---|
| Integer, `bool` | Its width, 1 for `bool` | The size |
| Reference, `File` | 8 | 8 |
| View, `ViewMut`, `str` (pointer, length) | 16 | 8 |
| `Buffer`, `String` (pointer, length, capacity) | 24 | 8 |
| `void`, empty struct | 0 | 1 |
| Array | Element size times length; 0 for no elements | That of the element |

- A struct keeps its fields in declaration order, each at the next multiple of its alignment. Its size is a multiple of its alignment, which is the greatest of its fields'.
- An enum has its tag, the case index, at offset 0: 1 byte up to 256 cases, 2 up to 65,536, else 4. The payloads of each case form a struct of their own, which starts at the first multiple of **that struct's** alignment after the tag. So the offset of a payload can differ from case to case. In C terms the enum is a union with one struct for each case, `union { struct { tag; struct { ... } payload; } case0; ... }`, where a case without payloads is its tag alone. The alignment is the greatest of the tag's and the case structs', and the size is that of the longest case, rounded up to it.
- A size that does not fit 64 bits is marked `too_large` and is the greatest 64-bit number. Sizes and offsets saturate and do not wrap. An array of no elements of a type that is too large has size 0. A size that fits may still be more than a backend takes.

### `check_boundary`

`check_boundary` takes a `str` and one offset, and traps `range` unless the offset is the length or the byte there is not a UTF-8 continuation byte (`10xxxxxx`). **It amends the list of checks in ADR 0025.**

Lowering emits two, for the lower and then the upper bound, just before each `Subview` of a `str`, after the `check_range` of the slice. So the offset is never past the length when the byte is read; the interpreter reports a fault if it is. `verify` checks the types of the operands, not that a `check_range` comes first. A backend must emit the trap.

### Code and calls

- Every slot is an `alloca` of the entry block; LLVM's passes promote what they can. Nothing built carries `nsw`, `nuw`, `inbounds`, `noalias`, `nonnull` or another flag by which LLVM may assume more than Nex promises. Checked arithmetic uses the overflow intrinsics. A division tests for zero, then for the signed minimum by `-1`; `%` replaces a divisor of `-1` with `1`.
- An integer has the LLVM type of its width, and a `bool` is an `i8` of which only the lowest bit is read. A reference and a `File` are one pointer. A view and a `str` are two scalars, pointer and length. `void` is nothing.
- An array, a struct and an enum are only ever in memory, and are passed by address. The callee copies such an argument and does not write to it. A result in memory is written through a pointer that comes before the parameters. An instruction finds its destination first, builds a value in memory in a temporary and then copies it, so the destination may be part of an operand.
- Functions use the C calling convention. A symbol is `nex$` and the qualified name, with `.` written `$` and any other byte that no identifier takes written `$$xx`; a repeated name gets a numbered suffix in module order. The names and the convention are internal and may change.
- Constants are private read-only bytes, and equal texts are shared. A constant that nothing reads is left out if it is too large to define.

### Traps and cleanup

- A failed check calls `nex_rt_trap(kind, site)` in a cold block; the site is the source path and range. `llvm.trap` and `unreachable` follow. A trap runs no cleanup. The optimizer removes the `llvm.trap` behind the call, so code is generated with `TrapUnreachable`: a `ud2` follows every call of `nex_rt_trap` in both profiles.
- Each struct, enum and array type that owns a `File` and is dropped has one internal function that cleans it up: fields, payloads and elements from the last to the first, and of an enum those of its active case ([ADR 0026](0026-cleanup-and-division-rulings.md)). A `File` is dropped or closed through the runtime; a failed close still consumes it.

### What is not supported

`nex::native::unsupported` reports, as NX1002 and once for each function, what `emit` cannot build from a lowered module: `Buffer`, `String`, the test built-ins and a failing test, a value over 2^31-1 bytes and a constant over 64 MiB. It is stricter than `emit`: it also reports a type that holds or leads to one of these, even where `emit` never has to build that part (behind a reference or a view, in a case that is not used, in an empty array), and a function with more than 512 MiB of slots. It does not expand a constant to measure it.

## Consequences

Layout has one source that tests can read without LLVM. It is compared with values written by hand, with LLVM's data layout and with a C compiler (`tests/native/layout_test.cpp`). The layout is internal to the compiler and is not a stable ABI. Tests run native code against the slice 9 interpreter, without optimization and with the O2 pipeline of the release profile. The agreement programs trace every call, which holds the optimizer back. The profiles differ in one known way: O2 turns some tail calls into loops, so a recursion that overflows the stack in debug may return or run on in release. A frame larger than the stack is a crash and not a Nex trap.

Each bound of a `str` slice costs one more check in the IR. No cost has been measured.
