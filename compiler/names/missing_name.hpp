// What an NX0301 is about, so that a module reports each missing name once. Internal to nex_names.
#pragma once

#include "names/resolution.hpp"
#include "support/diagnostic.hpp"

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace nex::names::detail {

// Where a name is looked up when it is not the member of a module or a type: the bare name of an
// expression or a type position (the two share it), an attribute, or the path of a module.
enum class NameSpace : std::uint8_t { bare, attribute, module_path };

// A spelling and the place that lacks it: a NameSpace, or a module or a type.
struct Missing {
    std::variant<NameSpace, SymbolId> place;
    std::string name;

    friend std::strong_ordering operator<=>(const Missing&, const Missing&) = default;
};

// Why a lookup failed: the diagnostic, and for a name that does not exist, what it is about. Of the
// diagnostics with one Missing in one module, finish keeps the first in diagnostic order.
struct Rejection {
    Diagnostic diagnostic;
    std::optional<Missing> missing;
};

}  // namespace nex::names::detail
