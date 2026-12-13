# Starts the nex binary with the arguments in NEX_ARGS (separated by "|") and checks what it does.
#   EXPECT_STATUS  the exit status it must return
#   EXPECT_STDOUT  "json": standard output must be one JSON document that validates against SCHEMA,
#                  with no carriage return and exactly one final LF; "empty": it must be empty
#   EXPECT_STDERR  "": standard error must be empty; otherwise it must start with this text
#   EXPECT_STDOUT_CONTAINS  optional: standard output must contain this text, such as a code
# NEX and VALIDATOR are the built executables, SCHEMA is the checked-in schema, and OUT_PREFIX
# names the two files that hold the captured streams. CTest runs it with cmake -P, see CMakeLists.
foreach(name NEX VALIDATOR SCHEMA NEX_ARGS EXPECT_STATUS EXPECT_STDOUT EXPECT_STDERR OUT_PREFIX)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "run_nex_check.cmake: ${name} is not defined")
    endif()
endforeach()

string(REPLACE "|" ";" nex_arguments "${NEX_ARGS}")
set(stdout_file "${OUT_PREFIX}.stdout")
set(stderr_file "${OUT_PREFIX}.stderr")

execute_process(COMMAND "${NEX}" ${nex_arguments}
    RESULT_VARIABLE exit_status
    OUTPUT_FILE "${stdout_file}"
    ERROR_FILE "${stderr_file}")
if(NOT "${exit_status}" STREQUAL "${EXPECT_STATUS}")
    message(FATAL_ERROR "nex ${NEX_ARGS}: exit status ${exit_status}, expected ${EXPECT_STATUS}")
endif()

file(SIZE "${stdout_file}" stdout_size)
file(SIZE "${stderr_file}" stderr_size)

if("${EXPECT_STDOUT}" STREQUAL "empty")
    if(NOT stdout_size EQUAL 0)
        message(FATAL_ERROR
            "nex ${NEX_ARGS}: standard output has ${stdout_size} bytes, expected none")
    endif()
elseif("${EXPECT_STDOUT}" STREQUAL "json")
    if(stdout_size EQUAL 0)
        message(FATAL_ERROR "nex ${NEX_ARGS}: standard output is empty, expected a JSON document")
    endif()
    # Read the bytes as hex. A text read drops carriage returns, which is the very byte this checks
    # for. Each byte is two hex digits: CR is 0d and LF is 0a.
    file(READ "${stdout_file}" stdout_hex HEX)
    string(REGEX MATCHALL "[0-9a-f][0-9a-f]" stdout_bytes "${stdout_hex}")
    # The Windows check: a text-mode stream would turn each LF into CR LF.
    if("0d" IN_LIST stdout_bytes)
        message(FATAL_ERROR
            "nex ${NEX_ARGS}: standard output has a carriage return, it must be LF only")
    endif()
    list(LENGTH stdout_bytes byte_count)
    math(EXPR last_index "${byte_count} - 1")
    math(EXPR before_last_index "${byte_count} - 2")
    list(GET stdout_bytes ${last_index} last_byte)
    list(GET stdout_bytes ${before_last_index} before_last_byte)
    if(NOT last_byte STREQUAL "0a" OR before_last_byte STREQUAL "0a")
        message(FATAL_ERROR "nex ${NEX_ARGS}: standard output must end with exactly one LF")
    endif()
    execute_process(COMMAND "${VALIDATOR}" "${SCHEMA}" "${stdout_file}"
        RESULT_VARIABLE validation_status
        OUTPUT_VARIABLE validation_output
        ERROR_VARIABLE validation_errors)
    if(NOT validation_status EQUAL 0)
        message(FATAL_ERROR "nex ${NEX_ARGS}: standard output is not a valid document:\n"
            "${validation_output}${validation_errors}")
    endif()
else()
    message(FATAL_ERROR "run_nex_check.cmake: EXPECT_STDOUT must be json or empty")
endif()

if(DEFINED EXPECT_STDOUT_CONTAINS AND NOT "${EXPECT_STDOUT_CONTAINS}" STREQUAL "")
    file(READ "${stdout_file}" stdout_text)
    string(FIND "${stdout_text}" "${EXPECT_STDOUT_CONTAINS}" contains_position)
    if(contains_position EQUAL -1)
        message(FATAL_ERROR
            "nex ${NEX_ARGS}: standard output does not contain ${EXPECT_STDOUT_CONTAINS}")
    endif()
endif()

if("${EXPECT_STDERR}" STREQUAL "")
    if(NOT stderr_size EQUAL 0)
        file(READ "${stderr_file}" error_text)
        message(FATAL_ERROR "nex ${NEX_ARGS}: standard error must be empty, it has:\n${error_text}")
    endif()
else()
    if(stderr_size EQUAL 0)
        message(FATAL_ERROR "nex ${NEX_ARGS}: standard error is empty, expected ${EXPECT_STDERR}")
    endif()
    file(READ "${stderr_file}" error_text)
    string(FIND "${error_text}" "${EXPECT_STDERR}" position)
    if(NOT position EQUAL 0)
        message(FATAL_ERROR
            "nex ${NEX_ARGS}: standard error does not start with ${EXPECT_STDERR}:\n${error_text}")
    endif()
endif()

message(STATUS "nex ${NEX_ARGS}: exit ${exit_status}, streams as expected")
