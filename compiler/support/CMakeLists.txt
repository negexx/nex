# Source map, spans, diagnostics and text rendering. Its only dependency is nex_options, which every
# Nex target links. Headers are included as "support/<name>.hpp" from the include root compiler/.
add_library(nex_support STATIC source_map.cpp diagnostic.cpp text_render.cpp json_render.cpp)
target_include_directories(nex_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_support PUBLIC nex_options)
