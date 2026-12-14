# Informational measurement programs. They are not part of ALL and no test runs them: build one on
# request, for example
#   cmake --build --preset clang-cl-release --target parse_storage_bench
# They measure; they assert nothing. The numbers that a decision rests on are counts (allocations,
# bytes), which the unit tests assert (tests/unit/alloc_count_test.cpp). Times are supporting
# evidence only.
add_executable(parse_storage_bench EXCLUDE_FROM_ALL parse_storage_bench.cpp
    "${PROJECT_SOURCE_DIR}/tests/unit/alloc_counter.cpp")
target_include_directories(parse_storage_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
target_link_libraries(parse_storage_bench PRIVATE nex_frontend nex_options)
