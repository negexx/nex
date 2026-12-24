#include "names/local_scopes.hpp"

#include "names/resolution.hpp"

#include <cstddef>
#include <optional>
#include <string_view>

namespace nex::names::detail {

void LocalScopes::open() { marks_.push_back(bindings_.size()); }

void LocalScopes::close() {
    while (bindings_.size() > marks_.back()) {
        innermost_[bindings_.back().name] = bindings_.back().hidden;
        bindings_.pop_back();
    }
    marks_.pop_back();
}

std::optional<SymbolId> LocalScopes::declare(std::string_view name, SymbolId symbol) {
    std::size_t& innermost = innermost_[name];
    if (innermost != 0 && bindings_[innermost - 1].depth == marks_.size()) {
        return bindings_[innermost - 1].symbol;
    }
    bindings_.push_back(
        {.name = name, .symbol = symbol, .depth = marks_.size(), .hidden = innermost});
    innermost = bindings_.size();
    return std::nullopt;
}

std::optional<SymbolId> LocalScopes::find(std::string_view name) const {
    const auto found = innermost_.find(name);
    if (found == innermost_.end() || found->second == 0) {
        return std::nullopt;
    }
    return bindings_[found->second - 1].symbol;
}

}  // namespace nex::names::detail
