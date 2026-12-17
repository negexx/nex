// What an NX0301 is about, so that a module reports each missing name once. Internal to nex_names.
#pragma once

#include "names/resolution.hpp"

#include <compare>
#include <cstdint>
#include <string_view>
#include <variant>

namespace nex::names::detail {

// Where a name is looked up when it is not the member of a module or a type: the bare name of an
// expression or a type position (the two share it), an attribute, or the path of a module.
enum class NameSpace : std::uint8_t { bare, attribute, module_path };

// A spelling and the place that lacks it: a NameSpace, or a module or a type. The name views the
// source map, or a module path that the context keeps (keep_module_path), so it is not a copy
// and it stays valid for as long as they do.
struct Missing {
    std::variant<NameSpace, SymbolId> place;
    std::string_view name;

    friend std::strong_ordering operator<=>(const Missing&, const Missing&) = default;
};

}  // namespace nex::names::detail
