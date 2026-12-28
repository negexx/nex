// The names of functions in object files.
#include "ir/ir.hpp"
#include "llvm/symbols.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace nex::native {
namespace {

using Strings = std::vector<std::string>;

// The symbols of a module that has functions of these names, in this order.
[[nodiscard]] Strings symbols(std::initializer_list<std::string_view> names) {
    std::vector<ir::Function> functions;
    for (const std::string_view name : names) {
        functions.push_back(
            {.name = std::string(name), .slots = {}, .parameters = {}, .blocks = {}});
    }
    return symbols_of(functions);
}

TEST(NativeSymbols, ADotIsADollar) {
    EXPECT_EQ(symbol_of("main.f"), "nex$main$f");
    EXPECT_EQ(symbol_of("a.b_1.Cell.twice"), "nex$a$b_1$Cell$twice");
}

// The bytes of UTF-8 are past 0x7F, where a signed char is negative.
TEST(NativeSymbols, AnyOtherByteIsEscaped) {
    EXPECT_EQ(symbol_of("\"x y\""), "nex$$$22x$$20y$$22");
    EXPECT_EQ(symbol_of("m.a$b"), "nex$m$a$$24b");
    EXPECT_EQ(symbol_of("m.\xC3\xA9"), "nex$m$$$c3$$a9");
    EXPECT_EQ(symbol_of("m.\n"), "nex$m$$$0a");
}

// The function c of the module a.b, and the method c of the struct b of the module a.
TEST(NativeSymbols, ARepeatedNameTakesANumber) {
    EXPECT_EQ(symbols({"a.b.c", "a.b.d", "a.b.c"}),
              (Strings{"nex$a$b$c", "nex$a$b$d", "nex$a$b$c$2"}));
    EXPECT_EQ(symbols({"m.f", "m.f", "m.f"}), (Strings{"nex$m$f", "nex$m$f$2", "nex$m$f$3"}));
}

TEST(NativeSymbols, ANumberIsNeverTheNameOfAnother) {
    EXPECT_EQ(symbols({"m.f", "m.f.2", "m.f"}), (Strings{"nex$m$f", "nex$m$f$2", "nex$m$f$3"}));
    EXPECT_EQ(symbols({"m.f", "m.f", "m.f.2"}), (Strings{"nex$m$f", "nex$m$f$2", "nex$m$f$2$2"}));
}

}  // namespace
}  // namespace nex::native
