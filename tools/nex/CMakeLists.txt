# The checker's logic lives in nex_cli, so that the unit tests call it without a process. It reads a
# file or a package directory (package_root.cpp finds its sources and package_load.cpp loads them,
# with the manifest and module paths from nex_names; source_input.cpp reads each file), parses it
# with nex_frontend, resolves its names with nex_names and checks types and ownership with
# nex_analysis. For --emit=ir it lowers the bodies with nex_lower and prints them with nex_ir.
# main.cpp is the thin process boundary. The platform-specific files are picked here rather than by
# a macro in the sources: Windows sets binary mode on the standard streams and converts a path
# argument from the active code page, POSIX has no text mode and takes the bytes as the path. The
# path file is part of nex_cli because nex_cli calls it, and check_command_test links nex_cli.
if(WIN32)
    set(nex_stdio_mode stdio_mode_windows.cpp)
    set(nex_native_path native_path_windows.cpp)
else()
    set(nex_stdio_mode stdio_mode_posix.cpp)
    set(nex_native_path native_path_posix.cpp)
endif()

# The package loader reads files on threads (ADR 0016).
find_package(Threads REQUIRED)

add_library(nex_cli STATIC check.cpp package_load.cpp package_root.cpp source_input.cpp ${nex_native_path})
target_include_directories(nex_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_cli PUBLIC nex_support nex_options)
target_link_libraries(nex_cli PRIVATE nex_frontend nex_names nex_analysis nex_lower nex_ir
    Threads::Threads)

add_executable(nex main.cpp ${nex_stdio_mode})
target_link_libraries(nex PRIVATE nex_cli nex_options)
