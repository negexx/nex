# Names and modules: the manifest and module paths of a package, and the resolution of its names.
# It depends on the front end, nex_support and nex_options only, and it never touches the file
# system. Headers are included as "names/<name>.hpp" from the include root compiler/.
add_library(nex_names STATIC
    builtins.cpp
    collect.cpp
    context.cpp
    cycles.cpp
    identifier.cpp
    imports.cpp
    lookup.cpp
    manifest.cpp
    package.cpp
    resolve.cpp
    signatures.cpp
    types.cpp)
target_include_directories(nex_names PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_names PUBLIC nex_frontend nex_support nex_options)
