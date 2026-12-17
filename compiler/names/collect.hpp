// Stage 3: the declarations of every module and the members written in type bodies.
#pragma once

#include "names/context.hpp"

namespace nex::names::detail {

// Makes a symbol for every declaration and member, binds it in its namespace and reports a second
// binding of a name (NX0303). A duplicate has a symbol but is not the one its namespace holds, so
// a later stage tells it apart with module_binding or member_of.
void collect_declarations(Context& context);

}  // namespace nex::names::detail
