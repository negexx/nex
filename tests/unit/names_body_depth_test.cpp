// Long and wide bodies (slice 4 spec, Constraints): they are walked with an explicit stack. Slow.
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;
using Diagnostics = std::vector<Reported>;

constexpr std::uint32_t kElements = 100'000;

[[nodiscard]] std::string repeated(std::string_view piece, std::uint32_t times) {
    std::string text;
    text.reserve(piece.size() * times);
    for (std::uint32_t index = 0; index < times; ++index) {
        text += piece;
    }
    return text;
}

// The uses of the first module that resolved to a symbol of that name.
[[nodiscard]] std::size_t resolved_to(const Checked& checked, std::string_view name) {
    return static_cast<std::size_t>(std::ranges::count_if(
        checked.resolution.modules.front().uses, [&checked, name](const nex::names::NameUse& use) {
            const auto* outcome = std::get_if<nex::names::Resolved>(&use.outcome);
            return outcome != nullptr &&
                   nex::names::symbol(checked.resolution, outcome->symbol).name == name;
        }));
}

}  // namespace

TEST(NamesBodyDepth, BinaryChainOfOneHundredThousand) {
    const Checked checked =
        check_one("fn f(x: u8) -> u8 {\n    return " + repeated("x + ", kElements) + "y\n}\n");
    EXPECT_EQ(
        reported(checked),
        (Diagnostics{{.code = nex::names::kUnresolvedName.text(), .module = "main", .line = 2}}));
    EXPECT_EQ(resolved_to(checked, "x"), kElements);
}

TEST(NamesBodyDepth, ElseIfChainOfOneHundredThousand) {
    const Checked checked = check_one("fn f(c: bool) {\n    if c {\n    }" +
                                      repeated(" else if c {\n    }", kElements) + "\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved_to(checked, "c"), kElements + 1);
}

TEST(NamesBodyDepth, BlockOfOneHundredThousandBindings) {
    std::string text{"fn f() {\n    let a0 = 1\n"};
    for (std::uint32_t index = 1; index < kElements; ++index) {
        text += std::format("    let a{} = a{}\n", index, index - 1);
    }
    text += "}\n";
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(checked.resolution.modules.front().uses.size(), kElements - 1);
}

TEST(NamesBodyDepth, CatchChainOfOneHundredThousand) {
    const Checked checked = check_one("fn g() -> u8 {\n    return 1\n}\nfn f() {\n    let x = g()" +
                                      repeated(" catch g()", kElements) + "\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved_to(checked, "g"), kElements + 1);
}

TEST(NamesBodyDepth, MemberChainOnAnUnknownBase) {
    const Checked checked =
        check_one("fn f(x: View<u8>) {\n    print(x[0]" + repeated(".a", kElements) + ")\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(checked.resolution.deferred.size(), kElements);
    EXPECT_TRUE(std::ranges::all_of(
        checked.resolution.deferred, [](const nex::names::DeferredLookup& lookup) {
            return lookup.reason == nex::names::DeferReason::unknown_receiver;
        }));
}
