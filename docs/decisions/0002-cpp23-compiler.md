# 0002. Implement the Nex compiler in C++23

- Status: accepted
- Date: 2026-12-12
- Scope: compiler implementation and LLVM integration

## Context

Nex needs a checker that can run independently of native code generation and a backend that can use LLVM's optimization, debug information and target APIs. The original Rust proposal would require either bindings, a bridge or external tools for that integration. The project is still at the design stage.

## Decision

Use C++23 for the compiler and LLVM's C++ API directly inside a dedicated backend. Build with CMake and Ninja. Use CTest for compiler tests and maintain an LLVM-free checker configuration. See the [architecture](../architecture.md) and [alternatives](../design-alternatives.md#i1-implementation-language).

## Consequences

One implementation language covers the frontend, typed IR and native backend. Keep LLVM-specific types private and pin a compatible development package once verified. C++ lifetime errors are an implementation risk. Use RAII, explicit storage ownership, stable IDs, focused lifetime tests and memory diagnostics.

Rust remains a design reference and a benchmark baseline. A mixed Rust and C++ compiler would add a second build system and an internal foreign interface. A textual LLVM interface remains useful for inspection but would add serialization to the normal build path.

This decision leaves Nex source semantics, its public C ABI and performance goals unchanged. The LLVM release, supported host compiler versions and linker selection require a native integration test.
