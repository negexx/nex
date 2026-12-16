// nex_syntax_dump <file>: prints the dump of the syntax tree of a file on standard output. A
// test-only tool: it exists so that two processes can be compared, and it has no contract. Exit
// status 0 when the file was read, 1 when it could not be read, 2 for a usage error.
#include "syntax_dump.hpp"

#include <cstddef>
#include <filesystem>
#include <iostream>
#include <print>
#include <span>

int main(int argc, char** argv) {
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    if (args.size() != 2) {
        std::println(std::cerr, "usage: nex_syntax_dump <file>");
        return 2;
    }
    return nex_test::dump_file(std::filesystem::path{args[1]}, std::cout, std::cerr);
}
