// The manifest reader of nex_names (slice 4 spec, Package and manifest): the strict subset of TOML
// that nex.toml may use, and the one NX0003 diagnostic for everything else.
#include "names/manifest.hpp"
#include "names/name_codes.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace {

struct Read {
    nex::SourceMap map;
    nex::FileId file;
    std::expected<nex::names::Manifest, nex::Diagnostic> result;
};

// Adds text to a map as pkg/nex.toml and reads it.
[[nodiscard]] Read read(std::string_view text) {
    nex::SourceMap map;
    const nex::FileId file = map.add("pkg/nex.toml", std::string{text}).value_or(nex::FileId{});
    auto result = nex::names::read_manifest(map, file);
    return Read{.map = std::move(map), .file = file, .result = std::move(result)};
}

void expect_manifest(std::string_view text, std::string_view name, std::string_view source) {
    const Read outcome = read(text);
    ASSERT_TRUE(outcome.result.has_value()) << text << "\n" << outcome.result.error().message;
    EXPECT_EQ(outcome.result->name, name) << text;
    EXPECT_EQ(outcome.result->source, source) << text;
}

// The span of the NX0003 error that rejects the manifest; nullopt when it is accepted or the
// diagnostic has no span.
[[nodiscard]] std::optional<nex::Span> rejected_span(const Read& outcome) {
    if (outcome.result.has_value()) {
        return std::nullopt;
    }
    const nex::Diagnostic& diagnostic = outcome.result.error();
    EXPECT_EQ(diagnostic.code, nex::names::kBadPackage);
    EXPECT_EQ(diagnostic.severity, nex::Severity::error);
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    return span != nullptr ? std::optional{*span} : std::nullopt;
}

// The text is rejected with NX0003, and the primary span is the whole of that line without its
// ending.
void expect_rejected_at_line(std::string_view text, std::uint64_t line) {
    const Read outcome = read(text);
    const std::optional<nex::Span> span = rejected_span(outcome);
    ASSERT_TRUE(span.has_value()) << text;
    EXPECT_EQ(span->file, outcome.file) << text;
    // A failed lookup gives line 0 and an empty text, which no expectation below accepts.
    const nex::LineColumn begin =
        outcome.map.locate(outcome.file, span->begin).value_or(nex::LineColumn{});
    EXPECT_EQ(begin.line, line) << text;
    EXPECT_EQ(begin.column, 1U) << text;
    const std::string_view whole_line =
        outcome.map.line_text(outcome.file, line).value_or(std::string_view{});
    EXPECT_EQ(span->end - span->begin, whole_line.size()) << text;
}

struct Rejected {
    std::string_view text;
    std::uint64_t line{};
};

}  // namespace

TEST(Manifest, ReadsNameAndDefaultsSourceToSrc) {
    expect_manifest("[package]\nname = \"records\"\n", "records", "src");
}

TEST(Manifest, AcceptsCrLfTabsAndTrailingComments) {
    expect_manifest("# top\r\n\r\n[package]\r\nname=\"records\"\r\n  source =\t\"lib/src\"      "
                    "# optional\r\n",
                    "records", "lib/src");
}

TEST(Manifest, AcceptsACommentAfterTheTableHeader) {
    for (const std::string_view text : {"[package] # the package\nname = \"a\"\n",
                                        "\t[package]# the package\r\nname = \"a\"\r\n"}) {
        expect_manifest(text, "a", "src");
    }
}

TEST(Manifest, MissingNameIsNx0003AtThePath) {
    for (const std::string_view text : {"[package]\nsource = \"src\"\n", ""}) {
        const Read outcome = read(text);
        ASSERT_FALSE(outcome.result.has_value()) << text;
        EXPECT_EQ(outcome.result.error().code, nex::names::kBadPackage) << text;
        const auto* primary = std::get_if<nex::PathOnly>(&outcome.result.error().primary);
        ASSERT_NE(primary, nullptr) << text;
        EXPECT_EQ(primary->path, "pkg/nex.toml") << text;
    }
}

TEST(Manifest, EachRejectedLineIsNx0003AtThatLine) {
    constexpr std::array kCases{
        Rejected{.text = "[package]\nname = \"a\"\nversion = \"1\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nname = \"a\"\n", .line = 3},
        Rejected{.text = "[package]\nsource = \"a\"\nsource = \"a\"\n", .line = 3},
        Rejected{.text = "[package]\n[package]\n", .line = 2},
        Rejected{.text = "[dependencies]\n", .line = 1},
        Rejected{.text = "[package] x\n", .line = 1},
        Rejected{.text = "name = \"a\"\n", .line = 1},
        Rejected{.text = "[package]\nname = 'a'\n", .line = 2},
        Rejected{.text = "[package]\nname = a\n", .line = 2},
        Rejected{.text = "[package]\nname = \"a\n", .line = 2},
        Rejected{.text = "[package]\nname\n", .line = 2},
        Rejected{.text = "[package]\nname = \"a\\tb\"\n", .line = 2},
        Rejected{.text = "[package]\nname = \"1abc\"\n", .line = 2},
        Rejected{.text = "[package]\nname = \"fn\"\n", .line = 2},
        Rejected{.text = "[package]\nname = \"caf\xc3\xa9\"\n", .line = 2},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"../src\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"./src\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"/src\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"src/\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"a//b\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"C:/src\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\" x\n", .line = 2},
        Rejected{.text = "\xEF\xBB\xBF[package]\nname = \"a\"\n", .line = 1},
        Rejected{.text = "[package]\rname = \"a\"\n", .line = 1},
    };
    for (const auto& [text, line] : kCases) {
        expect_rejected_at_line(text, line);
    }
}

TEST(Manifest, RejectedLineSpanIsTheLineWithoutItsEnding) {
    const Read outcome = read("[package]\nname = \"a\"\nversion = \"1\"\r\n");

    const std::optional<nex::Span> span = rejected_span(outcome);
    ASSERT_TRUE(span.has_value());
    EXPECT_EQ(span->begin, 21U);
    EXPECT_EQ(span->end, 34U);
}

TEST(Manifest, InvalidUtf8AndControlCharactersAreNx0003AtTheirLine) {
    constexpr std::array kCases{
        Rejected{.text = "# \x01\n[package]\nname = \"a\"\n", .line = 1},
        Rejected{.text = "# \x7f\n[package]\nname = \"a\"\n", .line = 1},
        Rejected{.text = "# \xff\n[package]\nname = \"a\"\n", .line = 1},
        Rejected{.text = "[package] # \x01\nname = \"a\"\n", .line = 1},
        Rejected{.text = "[package] # \xff\nname = \"a\"\n", .line = 1},
        Rejected{.text = "[package]\nname = \"a\" # \x0c\n", .line = 2},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"a\x7f"
                         "b\"\n",
                 .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"\xc3\x28\"\n", .line = 3},
        Rejected{.text = "[package]\nname = \"a\"\nsource = \"a\tb\"\n", .line = 3},
    };
    for (const auto& [text, line] : kCases) {
        expect_rejected_at_line(text, line);
    }
}

TEST(Manifest, NonAsciiAndTabInACommentAreAccepted) {
    expect_manifest("# caf\xc3\xa9\tx\n[package]\nname = \"a\"\n", "a", "src");
}

TEST(Manifest, AByteOrderMarkHasItsOwnMessage) {
    const Read outcome = read("\xEF\xBB\xBF[package]\nname = \"a\"\n");

    ASSERT_FALSE(outcome.result.has_value());
    EXPECT_NE(outcome.result.error().message.find("byte order mark"), std::string::npos)
        << outcome.result.error().message;
}

// One diagnostic, at the first line that is wrong: the lines after it are not read.
TEST(Manifest, SeveralBadLinesGiveTheFirstOneOnly) {
    constexpr std::array kCases{
        Rejected{.text = "[package]\nname = 'a'\nversion = \"1\"\nbogus\n", .line = 2},
        Rejected{.text = "[package]\nname = \"a\"\nbogus\nsource = \"../x\"\nname = \"b\"\n",
                 .line = 3},
        Rejected{.text = "[dependencies]\n[package]\nname = 1\n", .line = 1},
        Rejected{.text = "# ok\n\n[package]\nsource = \"../x\"\nname = \"fn\"\n", .line = 4},
        // A line that is wrong comes before the missing name that it would have given.
        Rejected{.text = "[package]\nsource = \"../x\"\n", .line = 2},
    };
    for (const auto& [text, line] : kCases) {
        expect_rejected_at_line(text, line);
        const Read outcome = read(text);
        ASSERT_FALSE(outcome.result.has_value()) << text;
        EXPECT_NE(std::get_if<nex::Span>(&outcome.result.error().primary), nullptr) << text;
    }
}

TEST(Manifest, ManifestWithoutAFinalNewlineIsAcceptedWhateverItsLastLine) {
    expect_manifest("[package]\nname = \"a\"", "a", "src");
    expect_manifest("[package]\nname = \"a\"\nsource = \"lib\"", "a", "lib");
    expect_manifest("[package]\r\nname = \"a\"", "a", "src");
    expect_manifest("[package]\nname = \"a\" # last", "a", "src");
    expect_manifest("[package]\nname = \"a\"\n# last", "a", "src");
}

TEST(Manifest, BadLastLineWithoutANewlineIsRejectedAtItsLine) {
    const Read outcome = read("[package]\nname = \"a\"\nbogus");

    const std::optional<nex::Span> span = rejected_span(outcome);
    ASSERT_TRUE(span.has_value());
    EXPECT_EQ(span->begin, 21U);
    EXPECT_EQ(span->end, 26U);
    EXPECT_EQ(outcome.map.locate(outcome.file, span->begin).value_or(nex::LineColumn{}).line, 3U);
}

// A CR is a line ending only before an LF, so one at the end of the text is a control character in
// its line, and the line is still the last one.
TEST(Manifest, FinalCarriageReturnWithoutALineFeedIsNx0003AtItsLine) {
    const Read named = read("[package]\nname = \"a\"\r");
    const std::optional<nex::Span> span = rejected_span(named);
    ASSERT_TRUE(span.has_value());
    EXPECT_EQ(span->begin, 10U);
    // The CR is part of the line that it spoils.
    EXPECT_EQ(span->end, 21U);
    EXPECT_NE(named.result.error().message.find("control character"), std::string::npos)
        << named.result.error().message;

    expect_rejected_at_line("[package]\r", 1);
    expect_rejected_at_line("[package]\nname = \"a\"\n\r", 3);
    // The same text with the LF is a CR LF ending and is accepted.
    expect_manifest("[package]\nname = \"a\"\r\n", "a", "src");
}
