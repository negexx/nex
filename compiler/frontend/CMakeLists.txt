# The front end: tokens and the lexer, and later the syntax tree and the parser. It depends on
# nex_support and nex_options only, never on LLVM. Headers are included as "frontend/<name>.hpp"
# from the include root compiler/.
add_library(nex_frontend STATIC lexer.cpp parser.cpp parser_recovery.cpp)
target_include_directories(nex_frontend PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(nex_frontend PUBLIC nex_support nex_options)
