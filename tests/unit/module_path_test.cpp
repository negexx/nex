// Identifiers and module paths of nex_names (slice 4 spec, Package and manifest): which names the
// lexer reads as one identifier, how a file path under the source root becomes a module path, and
// the NX0306 diagnostic for a path that is none.
#include "names/identifier.hpp"
#include "names/name_codes.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace {

struct Mapping {
    std::string_view file;
    std::string_view expected;
};

}  // namespace

TEST(ModulePath, MapsRelativePathsToDottedNames) {
    constexpr std::array kMappings{
        Mapping{.file = "a.nex", .expected = "a"},
        Mapping{.file = "network/http.nex", .expected = "network.http"},
        Mapping{.file = "x/y/z.nex", .expected = "x.y.z"},
    };
    for (const auto& [file, expected] : kMappings) {
        EXPECT_EQ(nex::names::module_path_of(file), std::optional<std::string>{expected}) << file;
    }
}

TEST(ModulePath, RejectsSegmentsThatAreNotIdentifiers) {
    constexpr std::array<std::string_view, 13> kPaths{
        "type.nex", "my-file.nex", "1a.nex",    "caf\xc3\xa9.nex", "a.b.nex",
        "_.nex",    "sizeof.nex",  "a/.nex",    "a.txt",           "a.NEX",
        ".nex",     "a//b.nex",    "if/ok.nex",
    };
    for (const std::string_view path : kPaths) {
        EXPECT_EQ(nex::names::module_path_of(path), std::nullopt) << path;
    }
}

TEST(Identifier, AcceptsAsciiNamesAndRejectsWords) {
    for (const std::string_view text : {"_x", "x1", "Header"}) {
        EXPECT_TRUE(nex::names::is_identifier(text)) << text;
    }
    constexpr std::array<std::string_view, 10> kRejected{
        "_",
        "fn",
        "where",
        "",
        "a b",
        "\xc3\xa9",
        " a",
        "a\n",
        "a # b",
        "\xef\xbb\xbf"
        "a",
    };
    for (const std::string_view text : kRejected) {
        EXPECT_FALSE(nex::names::is_identifier(text)) << text;
    }
}

TEST(ModulePath, NotAModulePathIsNx0306AtThePathWithNoRange) {
    const nex::Diagnostic diagnostic = nex::names::not_a_module_path("pkg/src/my-file.nex");

    EXPECT_EQ(diagnostic.code, nex::names::kNotAModulePath);
    EXPECT_EQ(diagnostic.code.text(), "NX0306");
    EXPECT_EQ(diagnostic.severity, nex::Severity::error);
    const auto* primary = std::get_if<nex::PathOnly>(&diagnostic.primary);
    ASSERT_NE(primary, nullptr);
    EXPECT_EQ(primary->path, "pkg/src/my-file.nex");
}

// A keyword is the likely reason for a name that looks like an identifier, so the message says so.
TEST(ModulePath, TheMessageOfNx0306MentionsKeywords) {
    const nex::Diagnostic diagnostic = nex::names::not_a_module_path("pkg/src/type.nex");

    EXPECT_NE(diagnostic.message.find("keyword"), std::string::npos) << diagnostic.message;
}
