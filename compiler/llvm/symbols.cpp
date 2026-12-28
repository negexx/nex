#include "llvm/symbols.hpp"

#include "ir/ir.hpp"

#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::native {
namespace {

constexpr bool is_identifier_byte(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

}  // namespace

std::string symbol_of(std::string_view qualified) {
    std::string symbol = "nex$";
    for (const char c : qualified) {
        if (c == '.') {
            symbol.push_back('$');
        } else if (is_identifier_byte(c)) {
            symbol.push_back(c);
        } else {
            std::format_to(std::back_inserter(symbol), "$${:02x}", static_cast<unsigned char>(c));
        }
    }
    return symbol;
}

std::vector<std::string> symbols_of(std::span<const ir::Function> functions) {
    std::vector<std::string> symbols;
    symbols.reserve(functions.size());
    std::set<std::string> taken;
    std::map<std::string, std::uint32_t> last_numbers;  // by plain symbol
    for (const ir::Function& function : functions) {
        const std::string plain = symbol_of(function.name);
        std::string symbol = plain;
        // Goes on from the last number, so that many functions of one name take one step each.
        std::uint32_t& last = last_numbers.try_emplace(plain, 1U).first->second;
        while (!taken.insert(symbol).second) {
            symbol = std::format("{}${}", plain, ++last);
        }
        symbols.push_back(std::move(symbol));
    }
    return symbols;
}

}  // namespace nex::native
