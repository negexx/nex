# The native backend (slice 10): Nex IR to Windows x86-64 through LLVM's C++ API. Built only with
# NEX_ENABLE_LLVM=ON. LLVM's headers and libraries are private to this library and its tests. Headers
# are included as "llvm/<name>.hpp" from the include root compiler/.
add_library(nex_llvm STATIC
    target.cpp symbols.cpp function.cpp values.cpp aggregates.cpp builtins.cpp
    cleanup.cpp constants.cpp traps.cpp unsupported.cpp entry.cpp exports.cpp
    optimize.cpp lines.cpp emit.cpp)
target_include_directories(nex_llvm PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
# The runtime's contract is included as "runtime/nex_rt.hpp".
target_include_directories(nex_llvm PRIVATE "${PROJECT_SOURCE_DIR}")
target_include_directories(nex_llvm SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
# The LLVM package was built without RTTI.
target_compile_options(nex_llvm PRIVATE /GR-)
target_link_libraries(nex_llvm PUBLIC nex_ir nex_support nex_options)
llvm_map_components_to_libnames(nex_llvm_libraries
    Core MC Passes Support Target TargetParser X86CodeGen X86Desc X86Info)
target_link_libraries(nex_llvm PRIVATE ${nex_llvm_libraries})
