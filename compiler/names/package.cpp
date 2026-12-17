#include "names/package.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace nex::names {

Package make_package(std::vector<ParsedModule> modules, bool standalone) {
    // std::string compares its characters as unsigned bytes.
    std::ranges::sort(modules, {}, &ParsedModule::path);
    return Package{.modules = std::move(modules), .standalone = standalone};
}

}  // namespace nex::names
