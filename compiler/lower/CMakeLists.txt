# The lowering of checked bodies to the typed Nex IR (slice 9). It depends on the checker, the IR
# and nex_options only. Headers are included as "lower/<name>.hpp" from the include root compiler/.
add_library(nex_lower STATIC aggregates.cpp builtins.cpp cleanup.cpp entry.cpp exports.cpp lower.cpp
    scope.cpp types.cpp values.cpp)
target_include_directories(nex_lower PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_lower PUBLIC nex_analysis nex_ir nex_options)
