// The seam between the driver and the native backend. CMake builds one of two definitions:
// backend_llvm.cpp with NEX_ENABLE_LLVM=ON and backend_none.cpp without, so that the driver needs
// neither a macro nor an LLVM header.
#pragma once

namespace nex {

// Whether this nex was built with the native backend.
[[nodiscard]] bool backend_available() noexcept;

}  // namespace nex
