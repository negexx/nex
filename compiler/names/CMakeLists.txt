# Names and modules: the manifest and module paths of a package. It depends on the front end,
# nex_support and nex_options only, and it never touches the file system. Headers are included as
# "names/<name>.hpp" from the include root compiler/.
add_library(nex_names STATIC identifier.cpp manifest.cpp)
target_include_directories(nex_names PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_names PUBLIC nex_frontend nex_support nex_options)
