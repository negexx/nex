// Long chains of declared types (slice 4 spec, Constraints): a type is carried through 100,000
// fields, calls, constants and locals. Slow.
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;
using names_fixture::resolved;
using names_fixture::use_of;
using nex::names::SymbolKind;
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

TEST(NamesDeclaredTypeDepth, FieldPathOfOneHundredThousand) {
    const Checked checked = check_one("struct S {\n    next: S,\n    n: u8,\n}\n"
                                      "fn f(s: S) {\n    print(s" +
                                      repeated(".next", kElements) + ".n)\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_TRUE(checked.resolution.deferred.empty());
    // Every segment, and the type of the field itself.
    EXPECT_EQ(resolved_to(checked, "next"), kElements);
    EXPECT_EQ(resolved_to(checked, "n"), 1U);
}

TEST(NamesDeclaredTypeDepth, MethodChainOfOneHundredThousand) {
    const Checked checked =
        check_one("struct S {\n    n: u8,\n    fn me() -> S {\n        return self\n    }\n}\n"
                  "fn f(s: S) {\n    print(s" +
                  repeated(".me()", kElements) + ".n)\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_TRUE(checked.resolution.deferred.empty());
    EXPECT_EQ(resolved_to(checked, "me"), kElements);
    EXPECT_EQ(resolved_to(checked, "n"), 1U);
}

// Each constant is written before the one that gives it its type.
TEST(NamesDeclaredTypeDepth, ConstantChainOfOneHundredThousand) {
    std::string text{"struct S {\n    n: u8,\n}\n"};
    for (std::uint32_t index = 0; index + 1 < kElements; ++index) {
        text += std::format("const c{} = c{}\n", index, index + 1);
    }
    text += std::format("const c{} = S {{ n: 1 }}\n", kElements - 1);
    text += "fn f() {\n    print(c0.n)\n}\n";
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_TRUE(checked.resolution.deferred.empty());
    // The field of the literal and the member of c0.
    EXPECT_EQ(resolved_to(checked, "n"), 2U);
}

TEST(NamesDeclaredTypeDepth, LocalChainOfOneHundredThousand) {
    std::string text{"struct S {\n    n: u8,\n}\nfn f(a0: S) {\n"};
    for (std::uint32_t index = 1; index < kElements; ++index) {
        text += std::format("    let a{} = a{}\n", index, index - 1);
    }
    text += std::format("    print(a{}.n)\n}}\n", kElements - 1);
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_TRUE(checked.resolution.deferred.empty());
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "n", 1)).kind, SymbolKind::field);
}

// The operand is walked before the chain it names, so the types of the whole chain are found
// first.
TEST(NamesDeclaredTypeDepth, OperandUseOfAConstantAtTheHeadOfAChainOfOneHundredThousand) {
    std::string text{"struct S {\n    next: S,\n    n: u8,\n}\nconst first = 1 + c0.nope\n"};
    for (std::uint32_t index = 0; index + 1 < kElements; ++index) {
        text += std::format("const c{} = c{}.next\n", index, index + 1);
    }
    text += std::format("const c{} = S {{ n: 1 }}\n", kElements - 1);
    const Checked checked = check_one(std::move(text));
    ASSERT_EQ(reported(checked).size(), 1U);
    EXPECT_EQ(reported(checked).front().line, 5U);
}

// The type chain of one initializer, as deep as the parser allows a chain of members to be.
TEST(NamesDeclaredTypeDepth, OperandUseOfAConstantWithAMemberChainOfOneHundredThousand) {
    const Checked checked =
        check_one("struct S {\n    next: S,\n    n: u8,\n}\n"
                  "const first = 1 + deep.nope\n"
                  "const deep = start" +
                  repeated(".next", kElements) + "\nconst start = S { n: 1 }\n");
    ASSERT_EQ(reported(checked).size(), 1U);
    EXPECT_EQ(reported(checked).front().line, 5U);
}
