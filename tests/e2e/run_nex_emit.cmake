# Starts the nex binary with the arguments in NEX_ARGS (separated by "|") and compares what it
# prints with a golden file, byte for byte.
#   NEX           the nex driver
#   EXPECT_FILE   the exact bytes of standard output
#   OUT_PREFIX    names the two files that hold the captured streams
# nex must exit 0 and write nothing to standard error. CTest runs it with cmake -P, see CMakeLists.
cmake_minimum_required(VERSION 3.28)

foreach(name NEX NEX_ARGS EXPECT_FILE OUT_PREFIX)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "run_nex_emit.cmake: ${name} is not defined")
    endif()
endforeach()

string(REPLACE "|" ";" nex_arguments "${NEX_ARGS}")
set(stdout_file "${OUT_PREFIX}.stdout")
set(stderr_file "${OUT_PREFIX}.stderr")

execute_process(COMMAND "${NEX}" ${nex_arguments}
    RESULT_VARIABLE exit_status
    OUTPUT_FILE "${stdout_file}"
    ERROR_FILE "${stderr_file}")

file(SIZE "${stderr_file}" stderr_size)
if(NOT "${exit_status}" STREQUAL "0" OR NOT stderr_size EQUAL 0)
    file(READ "${stderr_file}" error_text)
    message(FATAL_ERROR "nex ${NEX_ARGS}: exit status ${exit_status}, expected 0 with nothing on "
        "standard error:\n${error_text}")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${EXPECT_FILE}" "${stdout_file}"
    RESULT_VARIABLE compare_status)
if(NOT "${compare_status}" STREQUAL "0")
    file(READ "${stdout_file}" output_text)
    message(FATAL_ERROR "nex ${NEX_ARGS}: standard output differs from ${EXPECT_FILE}:\n"
        "${output_text}")
endif()

message(STATUS "nex ${NEX_ARGS}: standard output is ${EXPECT_FILE}")
