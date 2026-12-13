# Source map, spans and diagnostics. No project dependencies. It becomes a STATIC library with
# its first source file (step 4 of docs/plans/slice-2-cpp-build.md).
add_library(nex_support INTERFACE)
target_include_directories(nex_support INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_support INTERFACE nex_options)
