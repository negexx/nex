// The syntax diagnostic codes of the front end (frontend/syntax_codes.hpp): each has a row in the
// registry docs/contracts/diagnostic-codes.md, in code order, in the lexical and syntax group.
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "repo_root.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

struct Expected {
    nex::DiagnosticCode code;
    std::uint16_t number{};
};

constexpr std::array kSyntaxCodes{
    Expected{.code = nex::kUnexpectedToken, .number = 102},
    Expected{.code = nex::kExpressionStatement, .number = 103},
    Expected{.code = nex::kNestingTooDeep, .number = 104},
    Expected{.code = nex::kErrorsNotReported, .number = 105},
};

[[nodiscard]] std::string read_registry() {
    const auto path = nex_test::repo_root() / "docs" / "contracts" / "diagnostic-codes.md";
    const std::ifstream input{path};
    EXPECT_TRUE(input.is_open()) << path.string();
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

}  // namespace

TEST(SyntaxCodes, EachCodeHasItsNumberAndIsInGroupOne) {
    for (const Expected& row : kSyntaxCodes) {
        EXPECT_EQ(row.code.number(), row.number);
        EXPECT_EQ(row.code.group(), 1U);
    }
}

TEST(SyntaxCodes, EachCodeHasARowInTheRegistry) {
    const std::string registry = read_registry();
    const std::string_view text = registry;
    for (const Expected& row : kSyntaxCodes) {
        // A row starts at the beginning of a line: the first line of the file, or after a line
        // feed.
        const std::string prefix = std::format("| {} |", row.code.text());
        const bool found = text.starts_with(prefix) || text.contains(std::format("\n{}", prefix));
        EXPECT_TRUE(found) << prefix;
    }
}

TEST(SyntaxCodes, TheRowOfTheNestingLimitSaysItIsALimitOfTheCompiler) {
    const std::string registry = read_registry();
    const std::string_view text = registry;
    const std::size_t row = text.find("| NX0104 |");
    ASSERT_NE(row, std::string_view::npos);
    const std::string_view line = text.substr(row, text.find('\n', row) - row);
    EXPECT_TRUE(line.contains("Nesting too deep")) << line;
    EXPECT_TRUE(line.contains("not a rule of the language")) << line;
    EXPECT_TRUE(line.contains("architecture.md#syntax-tree-and-recovery")) << line;
}
