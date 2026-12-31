// The seam between the driver and the native backend. CMake builds one of two definitions:
// backend_llvm.cpp with NEX_ENABLE_LLVM=ON and backend_none.cpp without, so that the driver needs
// neither a macro nor an LLVM header.
#pragma once

#include "ir/ir.hpp"
#include "nex/check.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace nex {

// Whether this nex was built with the native backend.
[[nodiscard]] bool backend_available() noexcept;

struct NativeJob {
    std::string path_prefix;       // cut from the paths of the sources in traps
    std::filesystem::path output;  // replaced only when all went well
    bool release{};                // optimized
};

// Builds a program of a module that has an entry, and a library of any other. A library with
// exports gets its C header beside it, under its name with .h (link.hpp). The module is one
// that was lowered for nex build without a diagnostic. The run writes nothing where it succeeds.
// Its status is 1 for what the backend does not support and for a system that lacks something,
// such as the linker, and kInternalStatus for a fault of the backend.
[[nodiscard]] CheckRun build_native(const ir::Module& module, const SourceMap& map,
                                    const NativeJob& job);

// The text that nex build prints instead of a file: the assembly or the LLVM IR of the code.
enum class PrintForm : std::uint8_t { assembly, llvm_ir };

struct PrintJob {
    std::string path_prefix;  // cut from the paths of the sources in traps, as for NativeJob
    PrintForm form{};
    bool release{};  // optimized, as for NativeJob
};

// Prints the assembly or the LLVM IR of a module, which build_native would make an object of: the
// same checks, the same optimization and the same entry point. The module is one that was lowered
// for nex build without a diagnostic. The text is the output of the run, and nothing is linked or
// written. Its status is 1 for what the backend does not support, and kInternalStatus for a fault
// of the backend.
[[nodiscard]] CheckRun print_native(const ir::Module& module, const SourceMap& map,
                                    const PrintJob& job);

}  // namespace nex
