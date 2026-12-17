// Long chains of type aliases (slice 4 spec, Constraints): they are followed by a loop. Slow.
#include "names/name_codes.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;

constexpr std::uint32_t kAliases = 100'000;

// "type A0 = A1" up to the last alias, which names `end`.
[[nodiscard]] std::string alias_chain(std::string_view end) {
    std::string text;
    for (std::uint32_t index = 0; index + 1 < kAliases; ++index) {
        text += std::format("type A{} = A{}\n", index, index + 1);
    }
    text += std::format("type A{} = {}\n", kAliases - 1, end);
    return text;
}

constexpr std::string_view kImplOfTheFirstAlias{"struct S {\n"
                                                "    fn f() -> u8 {\n"
                                                "        return 1\n"
                                                "    }\n"
                                                "}\n"
                                                "interface I {\n"
                                                "    fn f() -> u8\n"
                                                "}\n"
                                                "impl I for A0 {\n"
                                                "    fn f() -> u8 {\n"
                                                "        return 1\n"
                                                "    }\n"
                                                "}\n"};

}  // namespace

TEST(NamesSignatureDepth, ImplThroughAnAliasChainOfOneHundredThousandReachesTheType) {
    const Checked checked = check_one(alias_chain("S") + std::string{kImplOfTheFirstAlias});
    // The method of the impl is line 10 of what follows the aliases.
    EXPECT_EQ(reported(checked),
              (std::vector<Reported>{{.code = nex::names::kDuplicateDeclaration.text(),
                                      .module = "main",
                                      .line = kAliases + 10}}));
}

TEST(NamesSignatureDepth, CyclicAliasChainOfOneHundredThousandIsQuiet) {
    const Checked checked = check_one(alias_chain("A0") + std::string{kImplOfTheFirstAlias});
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
}
