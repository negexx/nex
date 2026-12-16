# Runs the command in CMD and checks only its exit status. CMD is the executable followed by its
# arguments, separated by "|", as nex_add_check_test joins NEX_ARGS. EXPECT_STATUS is the status
# that it must return. Its output is not captured, so it shows in the CTest log of a failed test.
# A script run with cmake -P has no policy version of its own, so the minimum is set here, as in
# run_nex_check.cmake.
cmake_minimum_required(VERSION 3.28)

foreach(name CMD EXPECT_STATUS)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "expect_status.cmake: ${name} is not defined")
    endif()
endforeach()

string(REPLACE "|" ";" command_line "${CMD}")
list(POP_FRONT command_line command)
execute_process(COMMAND "${command}" ${command_line}
    RESULT_VARIABLE exit_status)
if(NOT "${exit_status}" STREQUAL "${EXPECT_STATUS}")
    message(FATAL_ERROR "${CMD}: exit status ${exit_status}, expected ${EXPECT_STATUS}")
endif()

message(STATUS "${CMD}: exit ${exit_status}, as expected")
