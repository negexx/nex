# The checker's logic lives in nex_cli, so that the unit tests call it without a process. It parses
# the file with nex_frontend. main.cpp is the thin process boundary around it. The one
# platform-specific file is picked here rather than by a macro in the sources: Windows sets binary
# mode on the standard streams, POSIX has no text mode.
add_library(nex_cli STATIC check.cpp)
target_include_directories(nex_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_cli PUBLIC nex_support nex_options)
target_link_libraries(nex_cli PRIVATE nex_frontend)

if(WIN32)
    set(nex_stdio_mode stdio_mode_windows.cpp)
else()
    set(nex_stdio_mode stdio_mode_posix.cpp)
endif()

add_executable(nex main.cpp ${nex_stdio_mode})
target_link_libraries(nex PRIVATE nex_cli nex_options)
