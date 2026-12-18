#include "names/local_scopes.hpp"

#include "names/resolution.hpp"

#include <optional>
#include <string_view>

namespace nex::names::detail {

void LocalScopes::open() { marks_.push_back(declared_.size()); }

void LocalScopes::close() {
    while (declared_.size() > marks_.back()) {
        bindings_[declared_.back()].pop_back();
        declared_.pop_back();
    }
    marks_.pop_back();
}

std::optional<SymbolId> LocalScopes::declare(std::string_view name, SymbolId symbol) {
    auto& bound = bindings_[name];
    if (!bound.empty() && bound.back().depth == marks_.size()) {
        return bound.back().symbol;
    }
    bound.push_back(Binding{.symbol = symbol, .depth = marks_.size()});
    declared_.push_back(name);
    return std::nullopt;
}

std::optional<SymbolId> LocalScopes::find(std::string_view name) const {
    const auto found = bindings_.find(name);
    if (found == bindings_.end() || found->second.empty()) {
        return std::nullopt;
    }
    return found->second.back().symbol;
}

}  // namespace nex::names::detail
