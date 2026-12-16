# Starts the nex binary with the arguments in NEX_ARGS (separated by "|") and checks what it does.
#   EXPECT_STATUS  the exit status it must return
#   EXPECT_STDOUT  "json": standard output must be one JSON document that validates against SCHEMA,
#                  with no carriage return and exactly one final LF; "empty": it must be empty
#   EXPECT_STDERR  "": standard error must be empty; otherwise it must start with this text
#   EXPECT_CODE    optional, with "json" only: the document must hold exactly one diagnostic and its
#                  code must be this text exactly. Without it the document must hold none.
#   EXPECT_LINE    optional, with EXPECT_CODE: the line of the start of that diagnostic's range
#   COPY_FROM      optional, with COPY_TO: a file that is copied to COPY_TO before nex runs, so that a
#   COPY_TO        test can use a path that is not in the source tree (for example one with an accent)
# NEX and VALIDATOR are the built executables, SCHEMA is the checked-in schema, and OUT_PREFIX
# names the two files that hold the captured streams. CTest runs it with cmake -P, see CMakeLists.
# A script run with cmake -P has no policy version of its own, so the minimum is set here: without
# it CMake 3.28 reads if(... IN_LIST ...) with the old CMP0057 behaviour and rejects it.
cmake_minimum_required(VERSION 3.28)

foreach(name NEX VALIDATOR SCHEMA NEX_ARGS EXPECT_STATUS EXPECT_STDOUT EXPECT_STDERR OUT_PREFIX)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "run_nex_check.cmake: ${name} is not defined")
    endif()
endforeach()

if(DEFINED COPY_FROM AND NOT "${COPY_FROM}" STREQUAL "")
    if(NOT DEFINED COPY_TO OR "${COPY_TO}" STREQUAL "")
        message(FATAL_ERROR "run_nex_check.cmake: COPY_FROM needs COPY_TO")
    endif()
    file(COPY_FILE "${COPY_FROM}" "${COPY_TO}" RESULT copy_result)
    if(NOT copy_result STREQUAL "0")
        message(FATAL_ERROR "run_nex_check.cmake: cannot copy ${COPY_FROM} to ${COPY_TO}: "
            "${copy_result}")
    endif()
endif()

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
    # The code is read from the parsed document, so a text such as a file name that holds a code
    # cannot satisfy it. The document is valid JSON here, the validator has accepted it.
    file(READ "${stdout_file}" stdout_text)
    string(JSON diagnostic_count LENGTH "${stdout_text}" diagnostics)
    if(DEFINED EXPECT_CODE AND NOT "${EXPECT_CODE}" STREQUAL "")
        if(NOT diagnostic_count EQUAL 1)
            message(FATAL_ERROR
                "nex ${NEX_ARGS}: the document holds ${diagnostic_count} diagnostics, expected 1")
        endif()
        string(JSON first_code GET "${stdout_text}" diagnostics 0 code)
        if(NOT first_code STREQUAL EXPECT_CODE)
            message(FATAL_ERROR "nex ${NEX_ARGS}: the diagnostic code is ${first_code}, "
                "expected ${EXPECT_CODE}")
        endif()
        if(DEFINED EXPECT_LINE AND NOT "${EXPECT_LINE}" STREQUAL "")
            string(JSON first_line GET "${stdout_text}" diagnostics 0 location range start line)
            if(NOT first_line STREQUAL EXPECT_LINE)
                message(FATAL_ERROR "nex ${NEX_ARGS}: the diagnostic is on line ${first_line}, "
                    "expected ${EXPECT_LINE}")
            endif()
        endif()
    elseif(NOT diagnostic_count EQUAL 0)
        message(FATAL_ERROR
            "nex ${NEX_ARGS}: the document holds ${diagnostic_count} diagnostics, expected 0")
    endif()
else()
    message(FATAL_ERROR "run_nex_check.cmake: EXPECT_STDOUT must be json or empty")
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
