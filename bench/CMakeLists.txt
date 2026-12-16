# Informational measurement programs. They are not part of ALL and no test runs them: build one on
# request, for example
#   cmake --build --preset clang-cl-release --target parse_storage_bench
# They measure; they assert nothing. The numbers that a decision rests on are counts (allocations,
# bytes), which the unit tests assert (tests/unit/alloc_count_test.cpp, the executable that counts).
# A bench does not link the counting allocator: its times are those of the code. See README.md.
add_executable(parse_storage_bench EXCLUDE_FROM_ALL parse_storage_bench.cpp)
# No module scan: with MSVC the compile command would name a module map that only a build of the
# target writes, and `tidy` reads the command of this file without building it.
set_target_properties(parse_storage_bench PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_include_directories(parse_storage_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_link_libraries(parse_storage_bench PRIVATE nex_frontend nex_options)
