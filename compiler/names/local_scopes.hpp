// The locals and parameters in scope while a body is walked. Internal to nex_names.
#pragma once

#include "names/resolution.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nex::names::detail {

// A stack of blocks. The names are views of the source text, which outlives the walk. There is no
// block until one is opened.
class LocalScopes {
public:
    void open();
    // Ends the innermost open block and the scope of its names.
    void close();
    // Binds the name in the innermost block. When that block binds it already, it gives the symbol
    // that has it and changes nothing.
    [[nodiscard]] std::optional<SymbolId> declare(std::string_view name, SymbolId symbol);
    // The innermost binding of the name.
    [[nodiscard]] std::optional<SymbolId> find(std::string_view name) const;

private:
    struct Binding {
        std::string_view name;
        SymbolId symbol;
        std::size_t depth{};
        std::size_t hidden{};  // one more than the number of the binding it hides, or 0
    };

    // Of a name, one more than the number of its innermost binding, or 0. It is never iterated.
    std::unordered_map<std::string_view, std::size_t> innermost_;
    std::vector<Binding> bindings_;   // those in scope, in the order bound
    std::vector<std::size_t> marks_;  // the size of bindings_ at each open
};

}  // namespace nex::names::detail
