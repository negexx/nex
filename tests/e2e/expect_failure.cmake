# A negative control: runs a command that must fail, and for the reason that the control names.
# A control that only expected "some failure" would pass for any unrelated one (a missing tool, a
# typo in an argument), so this one requires the exit status to be exactly 1, which is the status
# of a CMake script that stops with FATAL_ERROR, and its message to hold the given text.
#   CMD             the executable and its arguments, separated by "|"
#   EXPECT_MESSAGE  text that standard error must contain
# The command inherits the environment of the script. The script itself fails, and prints what
# the command wrote, when the command succeeds, fails with another status or fails with another
# message.
cmake_minimum_required(VERSION 3.28)

foreach(name CMD EXPECT_MESSAGE)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "expect_failure.cmake: ${name} is not defined")
    endif()
endforeach()

string(REPLACE "|" ";" command_line "${CMD}")
list(POP_FRONT command_line command)
execute_process(COMMAND "${command}" ${command_line}
    RESULT_VARIABLE exit_status
    OUTPUT_VARIABLE standard_output
    ERROR_VARIABLE standard_error)
set(streams "\nstdout:\n${standard_output}\nstderr:\n${standard_error}")
if(exit_status STREQUAL "0")
    message(FATAL_ERROR "the command succeeded, but it must fail${streams}")
endif()
if(NOT exit_status STREQUAL "1")
    message(FATAL_ERROR "the command exits ${exit_status}, expected 1 (a script that stops with an "
        "error)${streams}")
endif()
# CMake wraps the lines of a message at a space, so each run of white space counts as one space.
string(REGEX REPLACE "[ \t\r\n]+" " " flat_error "${standard_error}")
string(FIND "${flat_error}" "${EXPECT_MESSAGE}" position)
if(position EQUAL -1)
    message(FATAL_ERROR "the command fails, but standard error does not contain "
        "'${EXPECT_MESSAGE}'${streams}")
endif()

message(STATUS "the command fails as expected: '${EXPECT_MESSAGE}'")
