// The rules of a chain of type aliases, shared by the resolver and the interface printer, each with
// its own storage: which symbol is a link, that a chain is followed once, and that a cycle has no
// end. Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <concepts>
#include <map>
#include <optional>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

// Where a type alias of the package is declared.
struct AliasDeclaration {
    ModuleId module;
    DeclId declaration;
};

// The declaration of a type alias; nullopt for every other symbol.
[[nodiscard]] inline std::optional<AliasDeclaration>
alias_declaration(const Symbol& symbol) noexcept {
    const auto* declaration = std::get_if<DeclId>(&symbol.site);
    if (symbol.kind != SymbolKind::type_alias || !symbol.module || declaration == nullptr) {
        return std::nullopt;
    }
    return AliasDeclaration{.module = *symbol.module, .declaration = *declaration};
}

// One link of a chain: the alias that it names, or else the end that it is.
template <typename End> struct ChainStep {
    std::optional<SymbolId> next;
    End end{};               // when there is no next
    bool takes_arguments{};  // the written type of this link has type arguments
};

// The links of one chain as they are followed: an alias and whether it takes arguments. Kept by the
// caller, so that its storage is used again for the next chain.
using ChainLinks = std::vector<std::pair<SymbolId, bool>>;

// Follows the chain of aliases from start, with a loop, and keeps in ends what every alias on it
// comes to. step gives the link of an alias; an alias that ends has in ends is not followed again,
// and one that is met again on its own chain is a cycle, which comes to End{}. fold adds to the end
// what a link says, from the end of the chain back.
template <typename End, std::invocable<SymbolId> Step, std::invocable<End&, bool> Fold>
[[nodiscard]] End follow_chain(std::map<SymbolId, End>& ends, ChainLinks& links, SymbolId start,
                               Step step, Fold fold) {
    links.clear();
    End end{};
    std::optional<SymbolId> at = start;
    while (at) {
        const auto [entry, added] = ends.try_emplace(*at);
        if (!added) {
            // Followed before, or on this chain: a cycle, whose entry is still End{}.
            end = entry->second;
            break;
        }
        const ChainStep<End> link = step(*at);
        links.emplace_back(*at, link.takes_arguments);
        end = link.end;
        at = link.next;
    }
    for (const auto& [followed, arguments] : links | std::views::reverse) {
        fold(end, arguments);
        ends.insert_or_assign(followed, end);
    }
    return end;
}

}  // namespace nex::names::detail
