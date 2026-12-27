# nex_rt, the library that every native Nex program links (nex_rt.hpp). Built only with
# NEX_ENABLE_LLVM=ON. /Zl leaves out the names of the C runtime, so that a C host may link it with
# either one.
add_library(nex_rt STATIC nex_rt.cpp)
target_include_directories(nex_rt PUBLIC "${PROJECT_SOURCE_DIR}")
target_compile_options(nex_rt PRIVATE /Zl)
# The Windows headers that the source includes for what it uses do not compile without windows.h, of
# which it uses nothing itself.
target_compile_options(nex_rt PRIVATE /FIwindows.h)
target_compile_definitions(nex_rt PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(nex_rt PRIVATE nex_options)
# nex build looks for the library beside nex.exe.
set_target_properties(nex_rt PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:nex>")
