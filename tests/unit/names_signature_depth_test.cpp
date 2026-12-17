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
constexpr std::uint32_t kImpls = 10'000;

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

// kImpls impls of I for that alias, each three lines long, with the methods m0, m1 and so on.
[[nodiscard]] std::string impls_of(std::string_view alias) {
    std::string text;
    for (std::uint32_t index = 0; index < kImpls; ++index) {
        text += std::format("impl I for {} {{\n    fn m{}() {{ }}\n}}\n", alias, index);
    }
    return text;
}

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

TEST(NamesSignatureDepth, ManyImplsOfTheHeadOfALongChainFollowItOnce) {
    const Checked checked = check_one(alias_chain("S") +
                                      "struct S {\n    fn m0() { }\n    fn m9999() { }\n}\n"
                                      "interface I { }\n" +
                                      impls_of("A0"));
    // The first and the last impl repeat a method of S, so each of them reached it. The impls start
    // on line 6 of what follows the aliases.
    const std::string code = nex::names::kDuplicateDeclaration.text();
    EXPECT_EQ(reported(checked),
              (std::vector<Reported>{
                  {.code = code, .module = "main", .line = kAliases + 7},
                  {.code = code, .module = "main", .line = kAliases + 7 + (3 * (kImpls - 1))}}));
}

TEST(NamesSignatureDepth, ManyImplsOfACycleAndOfATailIntoItAreQuiet) {
    // A0 to the last alias is a cycle, and T leads into it.
    const Checked checked = check_one(alias_chain("A0") + "type T = A5\ninterface I { }\n" +
                                      impls_of("A0") + impls_of("T"));
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
}
