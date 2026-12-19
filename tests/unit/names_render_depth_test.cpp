// The printed forms of long inputs (slice 4 spec, Constraints): the types at the deepest nesting
// that the parser allows, and chains, lists and fields of 100,000 elements, are written with loops,
// not with recursion. Slow.
#include "names/render.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Module;
using names_fixture::Reported;
using names_fixture::reported;

constexpr std::uint32_t kDepth = 100'000;
// The parser stops a type at 256 levels of nesting; this is as deep as one may be under a header.
constexpr std::uint32_t kNesting = 250;

[[nodiscard]] std::string interface_of(const Checked& checked) {
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
    return nex::names::render_interface(checked.map, checked.package, checked.resolution);
}

[[nodiscard]] std::string repeated(std::string_view text, std::uint32_t count) {
    std::string all;
    all.reserve(text.size() * count);
    for (std::uint32_t index = 0; index < count; ++index) {
        all += text;
    }
    return all;
}

}  // namespace

TEST(NamesRenderDepth, TypeNestedAsDeepAsTheParserAllowsIsWrittenInFull) {
    const std::string type = repeated("View<", kNesting) + "u8" + repeated(">", kNesting);
    const Checked checked = check_one(std::format("pub fn f() -> {} {{ }}\n", type));
    EXPECT_EQ(interface_of(checked), std::format("module main\n  pub fn f() -> {}\n", type));
}

TEST(NamesRenderDepth, ArrayNestedAsDeepAsTheParserAllowsIsWrittenInFull) {
    const std::string type = repeated("[", kNesting) + "u8" + repeated("; 2]", kNesting);
    const Checked checked = check_one(std::format("pub fn f() -> {} {{ }}\n", type));
    EXPECT_EQ(interface_of(checked), std::format("module main\n  pub fn f() -> {}\n", type));
}

// The chain is public, so each alias is listed, and the impl through the head of the chain is
// listed with the target that it names.
TEST(NamesRenderDepth, AliasChainOfOneHundredThousandAndAnImplThroughItsHead) {
    std::string text;
    for (std::uint32_t index = 0; index + 1 < kDepth; ++index) {
        text += std::format("pub type A{} = A{}\n", index, index + 1);
    }
    text += std::format("pub type A{} = S\n", kDepth - 1);
    text += "pub struct S {}\n"
            "pub interface I {}\n"
            "impl I for A0 {\n"
            "    pub fn m() {}\n"
            "}\n";
    std::string expected{"module main\n"};
    for (std::uint32_t index = 0; index + 1 < kDepth; ++index) {
        expected += std::format("  pub type A{} = main.A{}\n", index, index + 1);
    }
    expected += std::format("  pub type A{} = main.S\n", kDepth - 1);
    expected += "  pub struct S\n"
                "  pub interface I\n"
                "  impl main.I for main.A0\n"
                "    pub fn m() -> void\n";
    EXPECT_EQ(interface_of(check_one(std::move(text))), expected);
}

// A chain of imports, one module each, is written as one line for each module.
TEST(NamesRenderDepth, DependenciesOfOneHundredThousandModulesAreOneLineEach) {
    const auto name = [](std::uint32_t index) { return std::format("m{:06}", index); };
    std::vector<Module> modules;
    modules.reserve(kDepth);
    std::string expected;
    for (std::uint32_t index = 0; index + 1 < kDepth; ++index) {
        modules.push_back(
            {.path = name(index), .text = std::format("import {}\n", name(index + 1))});
        expected += std::format("{} -> {}\n", name(index), name(index + 1));
    }
    modules.push_back({.path = name(kDepth - 1), .text = ""});
    expected += std::format("{}\n", name(kDepth - 1));
    const Checked checked = check(std::move(modules));
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
    EXPECT_EQ(nex::names::render_dependencies(checked.package, checked.resolution), expected);
}

// One struct of 100,000 public fields and 100,000 generic parameters is one line for each field and
// one long header.
TEST(NamesRenderDepth, StructOfOneHundredThousandFieldsAndGenericsIsWrittenInFull) {
    std::string text{"pub struct S<"};
    std::string expected{"module main\n  pub struct S<"};
    for (std::uint32_t index = 0; index < kDepth; ++index) {
        const std::string generic = std::format("{}T{}", index == 0 ? "" : ", ", index);
        text += generic;
        expected += generic;
    }
    text += "> {\n";
    expected += ">\n";
    for (std::uint32_t index = 0; index < kDepth; ++index) {
        text += std::format("    pub f{}: T{}\n", index, index);
        expected += std::format("    pub f{}: T{}\n", index, index);
    }
    text += "}\n";
    EXPECT_EQ(interface_of(check_one(std::move(text))), expected);
}
