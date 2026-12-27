// The names of Nex functions in object files. They are internal and may change. Each is a valid C
// identifier for a compiler that takes `$` in one, so a C test host can call it.
#pragma once

#include "ir/ir.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nex::native {

// "nex$" and the qualified name, with each '.' as '$' and any other byte that no identifier has as
// "$$" and two lowercase hexadecimal digits.
[[nodiscard]] std::string symbol_of(std::string_view qualified);

// The symbol of each function, in order, no two the same. Two functions may have one qualified
// name, as a.b.c is both the function c of the module a.b and the method c of the struct b of the
// module a. The first keeps the plain symbol, and a later one takes "$2", "$3" and so on: the
// first of these that no function before it has.
[[nodiscard]] std::vector<std::string> symbols_of(std::span<const ir::Function> functions);

}  // namespace nex::native
