// Diagnostic codes, severities and span resolution. The registry test reads
// docs/contracts/diagnostic-codes.md, so a registered code without a registry row fails.
#include "line_column.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

namespace fs = std::filesystem;

using nex_test::at;

// This file is tests/unit/diagnostic_test.cpp, so the repository root is three directories up.
[[nodiscard]] fs::path registry_path() {
    const fs::path here{std::source_location::current().file_name()};
    return here.parent_path().parent_path().parent_path() / "docs" / "contracts" /
           "diagnostic-codes.md";
}

// True when code<N>() is a valid call, which it is only for N up to 9999.
template <std::uint16_t N>
concept HasCode = requires { nex::DiagnosticCode::code<N>(); };

}  // namespace

// A number above 9999 names no code, and a code cannot be built without parse or code<N>().
static_assert(HasCode<9999>);
static_assert(!HasCode<10000>);
static_assert(!std::is_default_constructible_v<nex::DiagnosticCode>);
static_assert(!std::is_constructible_v<nex::DiagnosticCode, std::uint16_t>);

TEST(DiagnosticCode, ParseReadsTheNumberOfAWellFormedCode) {
    const auto parsed = nex::DiagnosticCode::parse("NX0101");

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->number(), 101U);
}

TEST(DiagnosticCode, ParseRejectsEveryOtherSpelling) {
    constexpr std::array kRejected{"nx0101", "NX101", "NX01011", "NX01a1",
                                   "AB0101", "",      " NX0101", "NX0101 "};

    for (const std::string_view text : kRejected) {
        EXPECT_FALSE(nex::DiagnosticCode::parse(text).has_value()) << text;
    }
}

TEST(DiagnosticCode, ParseReadsEveryDigitIncludingNine) {
    struct Case {
        std::string_view text;
        std::uint16_t number;
    };

    // NX0409 and NX9999 hold a 9, so a digit test that stops at 8 rejects them.
    constexpr auto kCases = std::to_array<Case>({
        {.text = "NX0301", .number = 301},
        {.text = "NX0409", .number = 409},
        {.text = "NX0507", .number = 507},
        {.text = "NX0608", .number = 608},
        {.text = "NX9999", .number = 9999},
    });

    for (const Case& test_case : kCases) {
        const auto parsed = nex::DiagnosticCode::parse(test_case.text);

        ASSERT_TRUE(parsed.has_value()) << test_case.text;
        EXPECT_EQ(parsed->number(), test_case.number) << test_case.text;
        EXPECT_EQ(parsed->text(), test_case.text);
    }
}

TEST(DiagnosticCode, TextIsZeroPaddedAndParsesBack) {
    EXPECT_EQ(nex::codes::kMalformedToken.text(), "NX0101");
    EXPECT_EQ(nex::DiagnosticCode::code<0>().text(), "NX0000");
    EXPECT_EQ(nex::DiagnosticCode::code<9999>().text(), "NX9999");

    for (const nex::DiagnosticCode code : nex::codes::registered_codes()) {
        const auto parsed = nex::DiagnosticCode::parse(code.text());

        ASSERT_TRUE(parsed.has_value()) << code.text();
        EXPECT_EQ(*parsed, code);
    }
}

TEST(DiagnosticCode, GroupIsTheHundredsOfTheNumber) {
    EXPECT_EQ(nex::codes::kMalformedToken.group(), 1U);
    EXPECT_EQ(nex::codes::kCannotReadFile.group(), 0U);
    EXPECT_EQ(nex::DiagnosticCode::code<9999>().group(), 99U);
}

TEST(DiagnosticCode, OrdersByNumber) {
    EXPECT_LT(nex::codes::kCannotReadFile, nex::codes::kSourceTooLarge);
    EXPECT_LT(nex::codes::kSourceTooLarge, nex::codes::kMalformedToken);
    EXPECT_EQ(nex::DiagnosticCode::code<101>(), nex::codes::kMalformedToken);
}

TEST(DiagnosticCode, RegisteredCodesAreTheThreeDefinedSoFar) {
    constexpr std::array kExpected{nex::codes::kCannotReadFile, nex::codes::kSourceTooLarge,
                                   nex::codes::kMalformedToken};

    EXPECT_TRUE(std::ranges::equal(nex::codes::registered_codes(), kExpected));
}

TEST(DiagnosticCode, EveryRegisteredCodeHasARegistryRow) {
    const fs::path registry = registry_path();
    const std::ifstream input{registry};
    ASSERT_TRUE(input.is_open()) << registry.string();

    std::ostringstream contents;
    contents << input.rdbuf();
    const std::string_view text = contents.view();
    for (const nex::DiagnosticCode code : nex::codes::registered_codes()) {
        // A row starts at the beginning of a line: the first line of the file, or after a line
        // feed.
        const std::string prefix = std::format("| {} |", code.text());
        const bool found = text.starts_with(prefix) || text.contains(std::format("\n{}", prefix));
        EXPECT_TRUE(found) << prefix;
    }
}

TEST(Severity, NamesAreLowerCaseWords) {
    EXPECT_EQ(nex::to_string(nex::Severity::error), "error");
    EXPECT_EQ(nex::to_string(nex::Severity::warning), "warning");
    EXPECT_EQ(nex::to_string(nex::Severity::note), "note");
}

TEST(Resolve, SingleLineSpanGivesBothEnds) {
    nex::SourceMap map;
    const auto file = map.add("r.nex", "one\ntwo\n").value();
    const nex::Span span{.file = file, .begin = 4, .end = 7};
    const nex::ResolvedSpan expected_span{
        .path = "r.nex", .begin_offset = 4, .end_offset = 7, .begin = at(2, 1), .end = at(2, 4)};

    EXPECT_EQ(nex::resolve(map, span), expected_span);
}

TEST(Resolve, ZeroLengthSpanHasOnePosition) {
    nex::SourceMap map;
    const auto file = map.add("r.nex", "one\ntwo\n").value();
    const nex::Span span{.file = file, .begin = 5, .end = 5};
    const nex::ResolvedSpan expected_span{
        .path = "r.nex", .begin_offset = 5, .end_offset = 5, .begin = at(2, 2), .end = at(2, 2)};

    EXPECT_EQ(nex::resolve(map, span), expected_span);
}

TEST(Resolve, MultiLineSpanEndsOnItsLastLine) {
    nex::SourceMap map;
    const auto file = map.add("r.nex", "one\ntwo\n").value();
    const nex::Span span{.file = file, .begin = 2, .end = 5};
    const nex::ResolvedSpan expected_span{
        .path = "r.nex", .begin_offset = 2, .end_offset = 5, .begin = at(1, 3), .end = at(2, 2)};

    EXPECT_EQ(nex::resolve(map, span), expected_span);
}

TEST(Resolve, SpanEndingAtTheFirstByteOfTheNextLineIsOnThatLine) {
    nex::SourceMap map;
    const auto file = map.add("r.nex", "one\ntwo\n").value();
    const nex::Span span{.file = file, .begin = 0, .end = 4};
    const nex::ResolvedSpan expected_span{
        .path = "r.nex", .begin_offset = 0, .end_offset = 4, .begin = at(1, 1), .end = at(2, 1)};

    EXPECT_EQ(nex::resolve(map, span), expected_span);
}

TEST(Resolve, EndOfFileAfterAFinalLineFeedIsTheEmptyLastLine) {
    nex::SourceMap map;
    const auto file = map.add("r.nex", "one\n").value();
    const nex::Span span{.file = file, .begin = 4, .end = 4};
    const nex::ResolvedSpan expected_span{
        .path = "r.nex", .begin_offset = 4, .end_offset = 4, .begin = at(2, 1), .end = at(2, 1)};

    EXPECT_EQ(nex::resolve(map, span), expected_span);
}

TEST(Resolve, EndOfFileWithoutAFinalLineFeedIsTheLastColumn) {
    nex::SourceMap map;
    const auto file = map.add("r.nex", "one").value();
    const nex::Span span{.file = file, .begin = 0, .end = 3};
    const nex::ResolvedSpan expected_span{
        .path = "r.nex", .begin_offset = 0, .end_offset = 3, .begin = at(1, 1), .end = at(1, 4)};

    EXPECT_EQ(nex::resolve(map, span), expected_span);
}

TEST(Resolve, StaleIdIsAnError) {
    nex::SourceMap map;
    const auto old_id = map.add("a.nex", "old").value();
    const auto new_id = map.replace(old_id, "new").value();
    const nex::Span span{.file = old_id, .begin = 0, .end = 1};

    EXPECT_EQ(nex::resolve(map, span), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.text(new_id).value(), "new");
}

TEST(Resolve, UnknownIdIsAnError) {
    nex::SourceMap map;
    static_cast<void>(map.add("a.nex", "text").value());
    const nex::Span span{.file = nex::FileId{.index = 9, .revision = 1}, .begin = 0, .end = 0};

    EXPECT_EQ(nex::resolve(map, span), std::unexpected(nex::SourceError::invalid_id));
}

TEST(Resolve, BeginAfterEndIsOutOfRange) {
    nex::SourceMap map;
    const auto file = map.add("a.nex", "text").value();
    const nex::Span span{.file = file, .begin = 3, .end = 2};

    EXPECT_EQ(nex::resolve(map, span), std::unexpected(nex::SourceError::out_of_range));
}

TEST(Resolve, EndPastTheTextIsOutOfRange) {
    nex::SourceMap map;
    const auto file = map.add("a.nex", "text").value();
    const nex::Span span{.file = file, .begin = 0, .end = 5};

    EXPECT_EQ(nex::resolve(map, span), std::unexpected(nex::SourceError::out_of_range));
}
