# The test interpreter of the IR (slice 9) and its fakes of File, Vec and String. It depends on
# nex_ir only. Headers are included as "ir/<name>.hpp" from the include root tests/.
add_library(nex_ir_eval STATIC eval.cpp fakes.cpp)
target_include_directories(nex_ir_eval PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/.."
    PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(nex_ir_eval PUBLIC nex_ir nex_options)
