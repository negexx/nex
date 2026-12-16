# Runs a test-only tool (nex_syntax_dump and the tools of step 14b) and checks its exit code, the
# start of its stdout and a part of its stderr.
# Run as: cmake -DDUMP=<tool> [-DINPUT=<file>] -DEXPECT_EXIT=<code> [-DEXPECT_START=<text>]
#               [-DEXPECT_ERROR=<text>] -P syntax_dump_check.cmake
# INPUT is the tool's arguments, a list; it is left out for the no-argument case. EXPECT_START must be the start of stdout and
# EXPECT_ERROR a part of stderr. Any mismatch stops with FATAL_ERROR and prints both streams.

if(DEFINED INPUT)
    execute_process(COMMAND "${DUMP}" ${INPUT}
        RESULT_VARIABLE status
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
else()
    execute_process(COMMAND "${DUMP}"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
endif()

set(streams "\nstdout:\n${out}\nstderr:\n${err}")

if(NOT status EQUAL EXPECT_EXIT)
    message(FATAL_ERROR "exit ${status}, expected ${EXPECT_EXIT}${streams}")
endif()

if(DEFINED EXPECT_START)
    string(FIND "${out}" "${EXPECT_START}" position)
    if(NOT position EQUAL 0)
        message(FATAL_ERROR "stdout does not start with '${EXPECT_START}'${streams}")
    endif()
endif()

if(DEFINED EXPECT_ERROR)
    string(FIND "${err}" "${EXPECT_ERROR}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "stderr does not contain '${EXPECT_ERROR}'${streams}")
    endif()
endif()
