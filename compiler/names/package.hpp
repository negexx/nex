// A package as the resolver takes it: the parsed modules and whether it is one file on its own.
#pragma once

#include "frontend/syntax.hpp"

#include <string>
#include <vector>

namespace nex::names {

struct ParsedModule {
    std::string path;  // dotted module path
    SyntaxTree tree;   // a parse with no lexical or syntax diagnostic
};

struct Package {
    std::vector<ParsedModule> modules;  // sorted by path in byte order, paths unique
    bool standalone{};                  // one file: only std.fs paths can be imported
};

// Sorts the modules by path. The paths must be unique.
[[nodiscard]] Package make_package(std::vector<ParsedModule> modules, bool standalone);

}  // namespace nex::names
