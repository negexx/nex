// The declarations whose types need an array length that is evaluated: which ones they are, the
// order in which they are declared, and the cycles that run through their lengths (R12). Internal
// to nex_analysis.
#pragma once

#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <cstdint>
#include <set>
#include <span>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// A declaration of a module, and whether a length that is evaluated is in it, or an alias that has
// one is named in it.
struct Item {
    names::ModuleId module;
    DeclId id;
    LocalSpan span;
    bool late{};
};

// Whether an array length is an integer literal, in parentheses or not: what needs no evaluation.
[[nodiscard]] bool is_literal_length(const SyntaxTree& syntax, ExprId length) noexcept;

// Every declaration of the package in diagnostic order. late_aliases are the aliases that are
// typed once the lengths can be.
[[nodiscard]] std::vector<Item> package_items(const Context& context,
                                              const std::set<names::SymbolId>& late_aliases);

// The places of the late items, each after the ones that typing its lengths needs.
[[nodiscard]] std::vector<std::uint32_t>
needed_order(const Context& context, std::span<const Item> items,
             const std::set<names::SymbolId>& late_aliases);

// One NX0701 for each cycle that runs through a length of Context::signature_lengths.
void report_length_cycles(Context& context, std::span<const Item> items,
                          const std::set<names::SymbolId>& late_aliases);

}  // namespace nex::analysis::detail
