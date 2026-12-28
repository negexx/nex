// What the structs and enums hold: the cycles of containment (slice 5 spec, R8), and which of them
// hold views. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// A type that a struct or enum holds by value, and where it is written.
struct Held {
    TypeRef type;
    Span at;
};

// A struct or enum, the type that it is in its own declaration, and where the types of its fields
// or payloads are among the members of all.
struct Nominal {
    names::ModuleId module;
    names::SymbolId symbol;
    TypeRef self;
    std::size_t first_member{};
    std::size_t member_count{};
};

// The structs and enums, and the types of the fields or payloads of each one in source order.
struct Nominals {
    std::vector<Nominal> declarations;
    std::vector<Held> members;
};

// Puts the declarations in diagnostic order, reports each cycle of containment, and records what
// holds storage and views.
void check_containment(Context& context, Nominals& nominals);

}  // namespace nex::analysis::detail
