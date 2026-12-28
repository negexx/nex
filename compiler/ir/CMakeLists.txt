# The typed Nex IR (slice 9): its data, printer, verifier and type layout. It depends on
# nex_support and nex_options only. Headers are included as "ir/<name>.hpp" from the
# include root compiler/.
add_library(nex_ir STATIC types.cpp print.cpp verify.cpp layout.cpp)
target_include_directories(nex_ir PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_ir PUBLIC nex_support nex_options)
