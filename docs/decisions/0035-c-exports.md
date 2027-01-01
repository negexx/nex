# 0035. C exports: adapter, status codes, header and trust boundary

- Status: accepted
- Date: 2026-12-29

## Context

Slice 11 lets a C host call checked Nex code. [ADR 0021](0021-feature-audit-rulings.md) ruled where `@export(C)` goes and that views are written as pointer and length; the checks on views built from C input were left open. The owner approved this record with the [slice 11 spec](../changes/slice-11-c-exports.md) on 29 December 2026. Numbers 0032 and 0033 belong to the slice 6 records.

## Decision

### What can be exported

A non-generic top-level `pub fn` with a body, marked `@export(C)`, in a library package. Parameters are integers or `View<u8>`, the result is an integer or `void`, and `throws` names an enum without payloads. A function without `throws` takes no view. The C symbol is the function's name.

Breaking a rule of the attribute is `NX1004`: a method, not a function, not `pub`, generic, a wrong or missing argument, a repeat, a type that C cannot express, a duplicate or reserved name. What is legal and not built yet is `NX1001`: `bool`, floating point, `ViewMut`, other view elements, an `edit` parameter, a view result, a `@repr(C)` struct or enum, an error that is not a payload-free enum, an explicit `Result`, a view without `throws`, and an export in a package with `main`. `nex build` reports both. `nex check` reports `NX1004` alone (added 1 January 2027), as `NX1001` is a limit of this compiler and not a rule of the language.

A reserved name is a C or C++ keyword, `std`, one that starts with `_` or `nex_rt_`, a name of `<stdint.h>` or `<stddef.h>`, an entry point (`main`, `wmain`, `WinMain`, `wWinMain`, `DllMain`, and the C startup names `mainCRTStartup`, `wmainCRTStartup`, `WinMainCRTStartup`, `wWinMainCRTStartup`), or `memcpy`, `memmove`, `memset`, `memcmp`, `malloc`, `calloc`, `realloc`, `free`, `exit` or `abort`. Any other clash with the C runtime is not detected and may silently replace its function. Nor is a clash with a macro of another header, such as `max` of `<windows.h>`, or a library name that gives the header the name of another standard one, such as `math.h`.

### The C signature

The parameters keep their order; a `View<u8>` is `const uint8_t *` then `size_t`. Without `throws` the result is the C result. With `throws` the function returns `int32_t` and a result other than `void` is stored through a last parameter `out`.

| Status | Meaning |
|---|---|
| 0 | Success |
| 1 to n | The error case of index status - 1 |
| n + 1 | A detectably invalid argument: a null `out`, a null view with a length, or a length above `PTRDIFF_MAX` |

`n` is the number of cases. The order and number of the cases are part of the C contract: a change means that every host is rebuilt against the new header, or it misreads a status. `out` is written only on success. A null view of length 0 is an empty view.

The adapter adds no `nonnull`, `noalias`, `zeroext` or `signext` to its parameters, so it assumes nothing about them that C has not checked.

### Trust boundary

A host must give each view as a readable range that no thread changes during the call, and `out` as an aligned, writable object that is not shared and is apart from the views. Breaking this is undefined behaviour and the adapter cannot see it. No pointer is kept after the call.

A trap ends the host's process as in [ADR 0029](0029-native-runtime.md): nothing unwinds into C and nothing after the call runs. A stack overflow is a crash and not a trap, and a host's handler may see it.

### The header

This amends [ADR 0029](0029-native-runtime.md): a library with exports is written with `<name>.h` beside `<name>.lib`. The header starts with a marker line, is the same bytes for the same source, and names the status codes, the obligations above and the need to link `nex_rt.lib`. A parameter name that C cannot take is written `argN`.

`nex build` replaces a header only where the file starts with the marker. It refuses a header that would be a source, `stdint.h`, `stddef.h` or the output itself. A failure that it reports changes neither file, unless undoing it fails too: the error then names the file that stays, or the `.old` file that holds the earlier one, as for a PDB. A build that is killed can leave them unmatched. A marked header beside a library that no longer exports is warned about and kept.

## Consequences

C and C++ hosts can use a Nex library without knowing a Nex layout. The adapter is the only code that trusts C input, and it covers `View<u8>` only. Wider views, `ViewMut`, `@extern(C)`, `Ptr<T>` and the trap hook need their own decisions. Two libraries whose packages have the same module paths cannot be linked into one host, because the internal `nex$` names of [ADR 0028](0028-native-code.md) are external and hold no package name.
