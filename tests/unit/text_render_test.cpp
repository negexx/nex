// Text rendering of diagnostics: the exact layout, caret placement, display-safe source text and
// line number width. Each golden string is the whole output, character for character.
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"
#include "support/utf8.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

// Renders one diagnostic on its own.
[[nodiscard]] std::string render_one(const nex::SourceMap& map, const nex::Diagnostic& diagnostic) {
    return nex::render_text(map, std::span<const nex::Diagnostic>{&diagnostic, 1});
}

// count copies of the characters in unit.
[[nodiscard]] std::string repeated(std::string_view unit, std::size_t count) {
    std::string out;
    out.reserve(unit.size() * count);
    for (std::size_t index = 0; index < count; ++index) {
        out += unit;
    }
    return out;
}

// count copies of U+FFFD.
[[nodiscard]] std::string replacements(std::size_t count) {
    return repeated(nex::kReplacementCharacter, count);
}

// Encode a code point of two, three or four bytes without embedding it in source.
[[nodiscard]] std::string utf8_of(std::uint32_t code_point) {
    std::string out;
    if (code_point < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (code_point >> 6U)));
    } else if (code_point < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (code_point >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((code_point >> 6U) & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (code_point >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((code_point >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((code_point >> 6U) & 0x3FU)));
    }
    out.push_back(static_cast<char>(0x80U | (code_point & 0x3FU)));
    return out;
}

// A malformed-token diagnostic whose primary location is primary, with no related locations or
// help.
[[nodiscard]] nex::Diagnostic malformed_at(nex::Location primary) {
    return nex::Diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = std::move(primary),
        .related = {},
        .help = std::nullopt,
    };
}

// The whole output of malformed_at for a snippet on line 1 of w.nex: the arrow line at column, the
// code line and the caret line.
[[nodiscard]] std::string snippet_output(std::size_t column, std::string_view code,
                                         std::string_view carets_line) {
    return std::format("error[NX0101]: malformed token\n"
                       " --> w.nex:1:{}\n"
                       "  |\n"
                       "1 | {}\n"
                       "  | {}\n",
                       column, code, carets_line);
}

}  // namespace

TEST(RenderText, AnEmptyListRendersNothing) {
    const nex::SourceMap map;

    EXPECT_EQ(nex::render_text(map, {}), "");
}

TEST(RenderText, SingleLineCaretsCoverTheSpan) {
    nex::SourceMap map;
    const auto file = map.add("a.nex", "let value = 42\n").value();
    const nex::Span primary{.file = file, .begin = 4, .end = 9};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), R"text(error[NX0101]: malformed token
 --> a.nex:1:5
  |
1 | let value = 42
  |     ^^^^^
)text");
}

TEST(RenderText, ZeroLengthSpanAtEndOfFileGetsOneCaret) {
    nex::SourceMap map;
    const auto file = map.add("b.nex", "ab").value();
    const nex::Span primary{.file = file, .begin = 2, .end = 2};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), R"text(error[NX0101]: malformed token
 --> b.nex:1:3
  |
1 | ab
  |   ^
)text");
}

TEST(RenderText, MultiLineSpanCaretsStopAtTheEndOfItsFirstLine) {
    nex::SourceMap map;
    const auto file = map.add("c.nex", "one two\nthree\n").value();
    const nex::Span primary{.file = file, .begin = 4, .end = 11};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), R"text(error[NX0101]: malformed token
 --> c.nex:1:5
  |
1 | one two
  |     ^^^
)text");
}

TEST(RenderText, RelatedLocationInAnotherFileAndHelpLine) {
    nex::SourceMap map;
    // Line 2 is "let é = 1"; é is the two bytes at offset 10.
    const auto primary_file = map.add("a.nex", "first\nlet \xC3\xA9 = 1\n").value();
    const auto related_file = map.add("b.nex", "x\n").value();
    const nex::Span primary{.file = primary_file, .begin = 10, .end = 12};
    const nex::Span started{.file = related_file, .begin = 0, .end = 1};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {nex::RelatedLocation{.span = started, .message = "started here"}},
        .help = "replace the byte",
    };

    EXPECT_EQ(render_one(map, diagnostic), R"text(error[NX0101]: malformed token
 --> a.nex:2:5
  |
2 | let é = 1
  |     ^
note: started here
 --> b.nex:1:1
  |
1 | x
  | ^
  = help: replace the byte
)text");
}

TEST(RenderText, PathOnlyLocationHasNoSnippet) {
    const nex::SourceMap map;
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kCannotReadFile,
        .severity = nex::Severity::error,
        .message = "cannot read file",
        .primary = nex::PathOnly{.path = "missing.nex"},
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0001]: cannot read file\n"
                                           " --> missing.nex\n");
}

TEST(RenderText, PathOnlyLocationWithHelp) {
    const nex::SourceMap map;
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kCannotReadFile,
        .severity = nex::Severity::error,
        .message = "cannot read file",
        .primary = nex::PathOnly{.path = "missing.nex"},
        .related = {},
        .help = "check that the path exists",
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0001]: cannot read file\n"
                                           " --> missing.nex\n"
                                           "  = help: check that the path exists\n");
}

TEST(RenderText, UnresolvableSpanDegradesToAnArrowLine) {
    nex::SourceMap map;
    const auto old_id = map.add("a.nex", "old").value();
    static_cast<void>(map.replace(old_id, "new").value());
    const nex::Span primary{.file = old_id, .begin = 0, .end = 1};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> (location unavailable: stale file id)\n");
}

TEST(RenderText, OutOfRangeSpanDegradesToAnArrowLine) {
    nex::SourceMap map;
    const auto file = map.add("o.nex", "ab\n").value();
    const nex::Span primary{.file = file, .begin = 2, .end = 1};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> (location unavailable: offset out of range)\n");
}

TEST(RenderText, TabBeforeTheSpanStaysInThePadding) {
    nex::SourceMap map;
    const auto file = map.add("t.nex", "\tfoo\n").value();
    const nex::Span primary{.file = file, .begin = 1, .end = 2};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> t.nex:1:2\n"
                                           "  |\n"
                                           "1 | \tfoo\n"
                                           "  | \t^\n");
}

TEST(RenderText, ByteOrderMarkOnLineOneIsNeitherShownNorCounted) {
    nex::SourceMap map;
    const auto file = map.add("bom.nex", "\xEF\xBB\xBF"
                                         "ab\n")
                          .value();
    const nex::Span primary{.file = file, .begin = 4, .end = 5};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> bom.nex:1:2\n"
                                           "  |\n"
                                           "1 | ab\n"
                                           "  |  ^\n");
}

TEST(RenderText, MultibyteCodePointBeforeTheSpanCountsOneColumn) {
    nex::SourceMap map;
    // e-acute (2 bytes), '=' and 'x' at offset 3.
    const auto file = map.add("u.nex", "\xC3\xA9=x\n").value();
    const nex::Span primary{.file = file, .begin = 3, .end = 4};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> u.nex:1:3\n"
                                           "  |\n"
                                           "1 | \xC3\xA9=x\n"
                                           "  |   ^\n");
}

TEST(RenderText, IllFormedByteIsShownAsReplacementAndCaretSitsUnderIt) {
    nex::SourceMap map;
    // E2 starts a sequence that the '(' after it breaks, so E2 is one ill-formed byte.
    const auto file = map.add("m.nex", "a\xE2(\n").value();
    const nex::Span primary{.file = file, .begin = 1, .end = 2};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> m.nex:1:2\n"
                                           "  |\n"
                                           "1 | a\xEF\xBF\xBD"
                                           "(\n"
                                           "  |  ^\n");
}

TEST(RenderText, ControlCharacterIsShownAsReplacement) {
    nex::SourceMap map;
    // The escape byte 1B sits between 'a' and 'b'.
    const auto file = map.add("e.nex", "a\x1B"
                                       "b\n")
                          .value();
    const nex::Span primary{.file = file, .begin = 2, .end = 3};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> e.nex:1:3\n"
                                           "  |\n"
                                           "1 | a\xEF\xBF\xBD"
                                           "b\n"
                                           "  |   ^\n");
}

TEST(RenderText, C1ControlCharacterIsShownAsReplacement) {
    nex::SourceMap map;
    // U+009B (CSI for some terminals) is the bytes C2 9B, between 'a' and 'b'. U+00A0 (C2 A0) and
    // U+0080 (C2 80) bracket the C1 range: the first is printable, the second is not.
    const auto file = map.add("c1.nex", "a\xC2\x9B"
                                        "b\xC2\xA0\xC2\x80\n")
                          .value();
    const nex::Span primary{.file = file, .begin = 3, .end = 4};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> c1.nex:1:3\n"
                                           "  |\n"
                                           "1 | a\xEF\xBF\xBD"
                                           "b\xC2\xA0\xEF\xBF\xBD\n"
                                           "  |   ^\n");
}

TEST(RenderText, LineNumberWidthFollowsTheLargestPrintedLine) {
    nex::SourceMap map;
    const auto file = map.add("n.nex", "l1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\nl10\n").value();
    const nex::Span primary{.file = file, .begin = 24, .end = 26};
    const nex::Span related{.file = file, .begin = 27, .end = 28};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {nex::RelatedLocation{.span = related, .message = "also here"}},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), R"text(error[NX0101]: malformed token
  --> n.nex:9:1
   |
 9 | l9
   | ^^
note: also here
  --> n.nex:10:1
   |
10 | l10
   | ^
)text");
}

TEST(RenderText, DiagnosticsAreSeparatedByOneBlankLine) {
    const nex::SourceMap map;
    const std::array<nex::Diagnostic, 2> diagnostics{
        nex::Diagnostic{
            .code = nex::codes::kCannotReadFile,
            .severity = nex::Severity::error,
            .message = "cannot read file",
            .primary = nex::PathOnly{.path = "missing.nex"},
            .related = {},
            .help = std::nullopt,
        },
        nex::Diagnostic{
            .code = nex::codes::kSourceTooLarge,
            .severity = nex::Severity::error,
            .message = "file too large",
            .primary = nex::PathOnly{.path = "big.nex"},
            .related = {},
            .help = std::nullopt,
        },
    };

    EXPECT_EQ(nex::render_text(map, diagnostics), R"text(error[NX0001]: cannot read file
 --> missing.nex

error[NX0002]: file too large
 --> big.nex
)text");
}

TEST(RenderText, SpanOnAnEmptyFileShowsAnEmptyCodeLine) {
    nex::SourceMap map;
    const auto file = map.add("e.nex", "").value();
    const nex::Span primary{.file = file, .begin = 0, .end = 0};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    // The code line is "1 |" with no trailing space.
    EXPECT_EQ(render_one(map, diagnostic), R"text(error[NX0101]: malformed token
 --> e.nex:1:1
  |
1 |
  | ^
)text");
}

TEST(RenderText, TrailingWhitespaceOfTheSourceLineIsNotPrinted) {
    nex::SourceMap map;
    const auto file = map.add("s.nex", "ab  \n").value();
    const nex::Span primary{.file = file, .begin = 0, .end = 1};
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = primary,
        .related = {},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> s.nex:1:1\n"
                                           "  |\n"
                                           "1 | ab\n"
                                           "  | ^\n");
}

TEST(RenderText, ArrowColumnAgreesWithCaretsAfterAnIllFormedByte) {
    nex::SourceMap map;
    const auto file = map.add("m.nex", "a\x80"
                                       "b\n")
                          .value();

    // The arrow column is one more than the padding before the caret, which is one space.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 1, .end = 2})),
              "error[NX0101]: malformed token\n"
              " --> m.nex:1:2\n"
              "  |\n"
              "1 | a" +
                  replacements(1) +
                  "b\n"
                  "  |  ^\n");
}

TEST(RenderText, ArrowColumnAgreesWithCaretsAtTheEndOfACrlfLine) {
    nex::SourceMap map;
    const auto file = map.add("crlf.nex", "ab\r\n").value();
    const std::string expected = "error[NX0101]: malformed token\n"
                                 " --> crlf.nex:1:3\n"
                                 "  |\n"
                                 "1 | ab\n"
                                 "  |   ^\n";

    // The CR and the LF both sit after the two cells of the line, so both are column 3.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 2, .end = 3})),
              expected);
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 3, .end = 4})),
              expected);
}

TEST(RenderText, MessageHelpRelatedAndPathsAreSanitised) {
    nex::SourceMap map;
    // Each path and text holds ESC, a line feed, an ill-formed byte and U+202E. Each becomes one
    // U+FFFD, so every block keeps its line count.
    const auto related_file =
        map.add(std::string("f\x1B\n\x80") + utf8_of(0x202EU) + "g.nex", "ok\n").value();
    const std::string primary_path = std::string("p\x1B\n\x80") + utf8_of(0x202EU) + "q.nex";
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = std::string("bad\x1B[31m\nx\x80") + utf8_of(0x202EU) + "y",
        .primary = nex::PathOnly{.path = primary_path},
        .related = {nex::RelatedLocation{
            .span = nex::Span{.file = related_file, .begin = 0, .end = 2},
            .message = std::string("r\r\n") + utf8_of(0x2066U),
        }},
        .help = std::string("h\t\x7F") + utf8_of(0x202EU) + "z",
    };

    EXPECT_EQ(render_one(map, diagnostic), std::format("error[NX0101]: bad{0}[31m{0}x{0}{0}y\n"
                                                       " --> p{0}{0}{0}{0}q.nex\n"
                                                       "note: r{0}{0}{0}\n"
                                                       " --> f{0}{0}{0}{0}g.nex:1:1\n"
                                                       "  |\n"
                                                       "1 | ok\n"
                                                       "  | ^^\n"
                                                       "  = help: h{0}{0}{0}z\n",
                                                       nex::kReplacementCharacter));
}

TEST(RenderText, BidiControlsInASourceLineAreShownAsReplacement) {
    nex::SourceMap map;
    // a, then U+061C, U+200E, U+200F, U+2028, U+2029, U+202A to U+202E and U+2066 to U+2069, then
    // U+202F (not a control), then z.
    std::string text = "a";
    for (const std::uint32_t value :
         {0x061CU, 0x200EU, 0x200FU, 0x2028U, 0x2029U, 0x202AU, 0x202BU, 0x202CU, 0x202DU, 0x202EU,
          0x2066U, 0x2067U, 0x2068U, 0x2069U}) {
        text += utf8_of(value);
    }
    text += utf8_of(0x202FU);
    text += "z\n";
    const auto file = map.add("bidi.nex", text).value();
    const auto last = static_cast<std::uint32_t>(text.size() - 2U);  // the z

    EXPECT_EQ(
        render_one(map, malformed_at(nex::Span{.file = file, .begin = last, .end = last + 1U})),
        "error[NX0101]: malformed token\n"
        " --> bidi.nex:1:17\n"
        "  |\n"
        "1 | a" +
            replacements(14) +
            "\xE2\x80\xAF"
            "z\n"
            "  | " +
            std::string(16, ' ') + "^\n");
}

TEST(RenderText, StaleIdInARelatedSpanDegradesItsNoteArrow) {
    nex::SourceMap map;
    const auto old_file = map.add("old.nex", "x\n").value();
    const auto file = map.add("b.nex", "ok\n").value();
    ASSERT_TRUE(map.replace(old_file, "y\n").has_value());
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = nex::Span{.file = file, .begin = 0, .end = 2},
        .related = {nex::RelatedLocation{
            .span = nex::Span{.file = old_file, .begin = 0, .end = 1},
            .message = "elsewhere",
        }},
        .help = std::nullopt,
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           " --> b.nex:1:1\n"
                                           "  |\n"
                                           "1 | ok\n"
                                           "  | ^^\n"
                                           "note: elsewhere\n"
                                           " --> (location unavailable: stale file id)\n");
}

TEST(RenderText, SpanStartingOnBomLineOneEndsOnALaterLine) {
    nex::SourceMap map;
    // The BOM is not shown and takes no column, so the span begins at 1:1 on "ab".
    const auto file = map.add("b.nex", "\xEF\xBB\xBF"
                                       "ab\ncd\n")
                          .value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 3, .end = 7})),
              "error[NX0101]: malformed token\n"
              " --> b.nex:1:1\n"
              "  |\n"
              "1 | ab\n"
              "  | ^^\n");
}

TEST(RenderText, LongLineShowsAWindowAroundASpanAtTheStart) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(100000, 'a') + "\n").value();

    // The window is the first 240 cells: no dots before it, and dots after.
    const std::string out =
        render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = 1}));
    EXPECT_EQ(out, "error[NX0101]: malformed token\n"
                   " --> w.nex:1:1\n"
                   "  |\n"
                   "1 | " +
                       std::string(240, 'a') +
                       "...\n"
                       "  | ^\n");
    EXPECT_LT(out.size(), 1024U);
}

TEST(RenderText, LongLineShowsAWindowAroundASpanInTheMiddle) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(100000, 'a') + "\n").value();

    // The window starts 80 cells before the span, so the span's cell is the 81st shown. Three
    // dots come before the window, so the carets are padded by 83 columns.
    const std::string out =
        render_one(map, malformed_at(nex::Span{.file = file, .begin = 50000, .end = 50001}));
    EXPECT_EQ(out, "error[NX0101]: malformed token\n"
                   " --> w.nex:1:50001\n"
                   "  |\n"
                   "1 | ..." +
                       std::string(240, 'a') +
                       "...\n"
                       "  | " +
                       std::string(83, ' ') + "^\n");
    EXPECT_LT(out.size(), 1024U);
}

TEST(RenderText, LongLineShowsAWindowAroundASpanAtTheEnd) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(100000, 'a') + "\n").value();

    // The window ends at the last cell, so there are dots before it and none after.
    const std::string out =
        render_one(map, malformed_at(nex::Span{.file = file, .begin = 99999, .end = 100000}));
    EXPECT_EQ(out, "error[NX0101]: malformed token\n"
                   " --> w.nex:1:100000\n"
                   "  |\n"
                   "1 | ..." +
                       std::string(81, 'a') +
                       "\n"
                       "  | " +
                       std::string(83, ' ') + "^\n");
    EXPECT_LT(out.size(), 1024U);
}

TEST(RenderText, LongLineOfTwoByteCharactersShowsTheWindowInCellsNotBytes) {
    nex::SourceMap map;
    constexpr std::string_view kEAcute{"\xC3\xA9"};
    // 400 two-byte cells, an x, then 400 more. The x is cell 401 and starts at byte offset 800.
    const auto file =
        map.add("w.nex", repeated(kEAcute, 400) + "x" + repeated(kEAcute, 400) + "\n").value();

    // The window starts 80 cells before the x, at cell 320, which is byte 640, and holds 240 cells:
    // 80, the x, and 159. Using the cell number 320 as a byte offset would start it at cell 160.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 800, .end = 801})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:1:401\n"
              "  |\n"
              "1 | ..." +
                  repeated(kEAcute, 80) + "x" + repeated(kEAcute, 159) +
                  "...\n"
                  "  | " +
                  std::string(83, ' ') + "^\n");
}

TEST(RenderText, LongLineOfThreeByteCharactersShowsTheWindowInCellsNotBytes) {
    nex::SourceMap map;
    constexpr std::string_view kEuro{"\xE2\x82\xAC"};
    // 300 three-byte cells, then an x at byte offset 900. It is the last cell.
    const auto file = map.add("w.nex", repeated(kEuro, 300) + "x\n").value();

    // The window starts 80 cells before the x, at cell 220, which is byte 660, and runs to the end
    // of the line, so there are dots before it and none after. Using the cell number 220 as a byte
    // offset would start it inside a character.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 900, .end = 901})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:1:301\n"
              "  |\n"
              "1 | ..." +
                  repeated(kEuro, 80) +
                  "x\n"
                  "  | " +
                  std::string(83, ' ') + "^\n");
}

TEST(RenderText, LongSpanShowsOneCaretPerCellOfTheWindow) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(100000, 'a') + "\n").value();

    // The span covers 1000 cells, but only the 240 shown cells get carets.
    const std::string out =
        render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = 1000}));
    EXPECT_EQ(out, "error[NX0101]: malformed token\n"
                   " --> w.nex:1:1\n"
                   "  |\n"
                   "1 | " +
                       std::string(240, 'a') +
                       "...\n"
                       "  | " +
                       std::string(240, '^') + "\n");
    EXPECT_LT(out.size(), 1024U);
}

TEST(RenderText, LineOfExactlyTheWindowSizeShowsNoDots) {
    nex::SourceMap map;
    const auto file = map.add("e.nex", std::string(240, 'a') + "\n").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = 1})),
              "error[NX0101]: malformed token\n"
              " --> e.nex:1:1\n"
              "  |\n"
              "1 | " +
                  std::string(240, 'a') +
                  "\n"
                  "  | ^\n");
}

TEST(RenderText, LineOneCellLongerThanTheWindowEndsWithDots) {
    nex::SourceMap map;
    const auto file = map.add("e.nex", std::string(241, 'a') + "\n").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = 1})),
              "error[NX0101]: malformed token\n"
              " --> e.nex:1:1\n"
              "  |\n"
              "1 | " +
                  std::string(240, 'a') +
                  "...\n"
                  "  | ^\n");
}

TEST(RenderText, DeleteIsShownAsReplacement) {
    nex::SourceMap map;
    const auto file = map.add("d.nex", "a\x7F"
                                       "b\n")
                          .value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 2, .end = 3})),
              "error[NX0101]: malformed token\n"
              " --> d.nex:1:3\n"
              "  |\n"
              "1 | a" +
                  replacements(1) +
                  "b\n"
                  "  | " +
                  std::string(2, ' ') + "^\n");
}

TEST(RenderText, C1UpperBoundIsShownAndNoBreakSpaceIsKept) {
    nex::SourceMap map;
    // a, U+009F (a control), b, U+00A0 (printable), then c.
    const auto file = map.add("c.nex", "a\xC2\x9F"
                                       "b\xC2\xA0"
                                       "c\n")
                          .value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 6, .end = 7})),
              "error[NX0101]: malformed token\n"
              " --> c.nex:1:5\n"
              "  |\n"
              "1 | a" +
                  replacements(1) +
                  "b\xC2\xA0"
                  "c\n"
                  "  | " +
                  std::string(4, ' ') + "^\n");
}

TEST(RenderText, NulAndLoneCarriageReturnMidLineAreShownAsReplacement) {
    nex::SourceMap map;
    const auto file = map.add("n.nex", std::string{'a', '\0', 'b', '\r', 'c', '\n'}).value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 4, .end = 5})),
              "error[NX0101]: malformed token\n"
              " --> n.nex:1:5\n"
              "  |\n"
              "1 | a" +
                  replacements(1) + "b" + replacements(1) +
                  "c\n"
                  "  | " +
                  std::string(4, ' ') + "^\n");
}

TEST(RenderText, TruncatedSequenceGivesOneReplacementPerByte) {
    nex::SourceMap map;
    const auto file = map.add("t.nex", "\xE2\x82(\n").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 2, .end = 3})),
              "error[NX0101]: malformed token\n"
              " --> t.nex:1:3\n"
              "  |\n"
              "1 | " +
                  replacements(2) +
                  "(\n"
                  "  | " +
                  std::string(2, ' ') + "^\n");
}

TEST(RenderText, SpanBeginningInsideAMultibyteCodePointPointsAtIt) {
    nex::SourceMap map;
    // a, e-acute (C3 A9), b. The span begins on the second byte of e-acute.
    const auto file = map.add("m.nex", "a\xC3\xA9"
                                       "b\n")
                          .value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 2, .end = 3})),
              "error[NX0101]: malformed token\n"
              " --> m.nex:1:2\n"
              "  |\n"
              "1 | a\xC3\xA9"
              "b\n"
              "  | " +
                  std::string(1, ' ') + "^\n");
}

TEST(RenderText, IllFormedBytesBeforeTheSpanKeepTheCaretAligned) {
    nex::SourceMap map;
    const auto file = map.add("i.nex", "a\x80\xFF"
                                       "b\n")
                          .value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 3, .end = 4})),
              "error[NX0101]: malformed token\n"
              " --> i.nex:1:4\n"
              "  |\n"
              "1 | a" +
                  replacements(2) +
                  "b\n"
                  "  | " +
                  std::string(3, ' ') + "^\n");
}

TEST(RenderText, BomOnlyFileRendersAnEmptyCodeLine) {
    nex::SourceMap map;
    const auto file = map.add("b.nex", "\xEF\xBB\xBF").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 3, .end = 3})),
              "error[NX0101]: malformed token\n"
              " --> b.nex:1:1\n"
              "  |\n"
              "1 |\n"
              "  | ^\n");
}

TEST(RenderText, TabsInAMixedWidthWindowStayTabsInTheCodeLineAndThePadding) {
    nex::SourceMap map;
    constexpr std::string_view kEAcute{"\xC3\xA9"};
    constexpr std::string_view kEuro{"\xE2\x82\xAC"};
    // Cells 0 to 119 are euro signs (360 bytes), cell 120 is a tab, cells 121 to 198 are e-acutes,
    // cell 199 is a tab, cell 200 is the x at byte 518, and 200 e-acutes follow.
    const auto file = map.add("w.nex", repeated(kEuro, 120) + "\t" + repeated(kEAcute, 78) + "\tx" +
                                           repeated(kEAcute, 200) + "\n")
                          .value();

    // The window is cells 120 to 359: it starts on the tab, which is the cell 80 before the x, at
    // the edge between the three-byte and the two-byte characters, and ends inside the e-acutes.
    // The carets are padded by the three dots, the first tab, 78 spaces and the second tab.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 518, .end = 519})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:1:201\n"
              "  |\n"
              "1 | ...\t" +
                  repeated(kEAcute, 78) + "\tx" + repeated(kEAcute, 159) +
                  "...\n"
                  "  |    \t" +
                  std::string(78, ' ') + "\t^\n");
}

TEST(RenderText, SpanEndingInsideAScalarCoversThatCharacter) {
    nex::SourceMap map;
    // e-acute at 0 and 1, euro sign at 2 to 4, z. The span begins inside the e-acute and ends
    // inside the euro sign, so both characters get a caret.
    const auto file = map.add("s.nex", "\xC3\xA9\xE2\x82\xACz\n").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 1, .end = 3})),
              "error[NX0101]: malformed token\n"
              " --> s.nex:1:1\n"
              "  |\n"
              "1 | \xC3\xA9\xE2\x82\xACz\n"
              "  | ^^\n");
}

TEST(RenderText, SpanEndingInsideOrJustPastTheLastWindowCellGetsCaretsOnlyUnderTheWindow) {
    nex::SourceMap map;
    constexpr std::string_view kEuro{"\xE2\x82\xAC"};
    // 400 euro signs of three bytes. A span from cell 100, at byte 300, shows cells 20 to 259.
    const auto file = map.add("w.nex", repeated(kEuro, 400) + "\n").value();
    const std::string expected = "error[NX0101]: malformed token\n"
                                 " --> w.nex:1:101\n"
                                 "  |\n"
                                 "1 | ..." +
                                 repeated(kEuro, 240) +
                                 "...\n"
                                 "  | " +
                                 std::string(83, ' ') + std::string(160, '^') + "\n";

    // Byte 778 is inside cell 259, the last cell of the window, and byte 781 is inside cell 260,
    // the first cell after it.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 300, .end = 778})),
              expected);
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 300, .end = 781})),
              expected);
}

TEST(RenderText, TrailingSpacesOfMessageHelpAndPathAreNotPrinted) {
    const nex::SourceMap map;
    // A tab in text that is not source is shown as U+FFFD, so it is not trailing whitespace.
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "msg \t  ",
        .primary = nex::PathOnly{.path = "p.nex  "},
        .related = {},
        .help = "h \t ",
    };

    EXPECT_EQ(render_one(map, diagnostic), std::format("error[NX0101]: msg {0}\n"
                                                       " --> p.nex\n"
                                                       "  = help: h {0}\n",
                                                       nex::kReplacementCharacter));
}

TEST(RenderText, EmptyHelpIsAHelpLineWithNoTrailingSpace) {
    const nex::SourceMap map;
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kCannotReadFile,
        .severity = nex::Severity::error,
        .message = "cannot read file",
        .primary = nex::PathOnly{.path = "missing.nex"},
        .related = {},
        .help = "",
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0001]: cannot read file\n"
                                           " --> missing.nex\n"
                                           "  = help:\n");
}

TEST(RenderText, BlankAtTheWindowEndIsKeptBeforeDotsAndTrimmedWithout) {
    nex::SourceMap map;
    // 239 letters, a space, then a letter that is the 241st cell. The window of 240 cells ends in
    // the space, and the dots follow it, so the space stays. Without the dots the line would end in
    // it.
    const auto kept = map.add("w.nex", std::string(239, 'a') + " b\n").value();
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = kept, .begin = 0, .end = 1})),
              snippet_output(1, std::string(239, 'a') + " ...", "^"));

    const auto trimmed = map.add("w.nex", std::string(239, 'a') + " \n").value();
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = trimmed, .begin = 0, .end = 1})),
              snippet_output(1, std::string(239, 'a'), "^"));
}

TEST(RenderText, ByteOrderMarkBeforeALongLineMovesNeitherTheWindowNorTheColumn) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", "\xEF\xBB\xBF" + std::string(1000, 'a') + "\n").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 3, .end = 4})),
              snippet_output(1, std::string(240, 'a') + "...", "^"));
    EXPECT_EQ(
        render_one(map, malformed_at(nex::Span{.file = file, .begin = 503, .end = 504})),
        snippet_output(501, "..." + std::string(240, 'a') + "...", std::string(83, ' ') + "^"));
}

TEST(RenderText, CrlfLongLineWindowEndsBeforeTheCarriageReturn) {
    nex::SourceMap map;
    const auto exact = map.add("w.nex", std::string(240, 'a') + "\r\n").value();
    const auto longer = map.add("w.nex", std::string(241, 'a') + "\r\n").value();

    // The CR is not a cell of the line: a line of 240 cells has no dots, and the span on its CR is
    // one column past the last cell, so its window is the last 80 cells.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = exact, .begin = 240, .end = 241})),
              snippet_output(241, "..." + std::string(80, 'a'), std::string(83, ' ') + "^"));
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = exact, .begin = 0, .end = 1})),
              snippet_output(1, std::string(240, 'a'), "^"));
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = longer, .begin = 0, .end = 1})),
              snippet_output(1, std::string(240, 'a') + "...", "^"));
}

TEST(RenderText, EmptyMessageHelpAndAPathEndingInABlankAreTrimmed) {
    const nex::SourceMap map;
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "",
        .primary = nex::PathOnly{.path = "p.nex  "},
        .related = {},
        .help = "",
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]:\n"
                                           " --> p.nex\n"
                                           "  = help:\n");
}

TEST(RenderText, LongLineAfterOtherLinesIsWindowedFromItsOwnStart) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", "head\r\n" + std::string(1000, 'a') + "\ntail\n").value();
    const std::string window_at_middle = "..." + std::string(240, 'a') + "...";

    // Line 2 starts at byte 6. The span is its cell 500.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 506, .end = 507})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:2:501\n"
              "  |\n"
              "2 | " +
                  window_at_middle +
                  "\n"
                  "  | " +
                  std::string(83, ' ') + "^\n");
    // A span from the last cell into line 3 gets one caret, because only line 2's cell is under it.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 1005, .end = 1009})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:2:1000\n"
              "  |\n"
              "2 | ..." +
                  std::string(81, 'a') +
                  "\n"
                  "  | " +
                  std::string(83, ' ') + "^\n");
}

TEST(RenderText, NoLineEndsInABlankAfterTrimmingTabsAndSpaces) {
    nex::SourceMap map;
    // Line 1 ends in a tab and a space. Line 2, which starts at byte 5, is two tabs.
    const auto file = map.add("x.nex", "ab\t \n\t\t\n").value();
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "bad ",
        .primary = nex::Span{.file = file, .begin = 0, .end = 1},
        .related = {nex::RelatedLocation{.span = nex::Span{.file = file, .begin = 5, .end = 6},
                                         .message = "see "}},
        .help = "fix ",
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: bad\n"
                                           " --> x.nex:1:1\n"
                                           "  |\n"
                                           "1 | ab\n"
                                           "  | ^\n"
                                           "note: see\n"
                                           " --> x.nex:2:1\n"
                                           "  |\n"
                                           "2 |\n"
                                           "  | ^\n"
                                           "  = help: fix\n");
}

TEST(RenderText, RelatedLocationOnAWiderLineNumberWidensEveryBlockAndTheHelp) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", repeated("x\n", 99) + "y\n").value();
    const nex::Diagnostic diagnostic{
        .code = nex::codes::kMalformedToken,
        .severity = nex::Severity::error,
        .message = "malformed token",
        .primary = nex::Span{.file = file, .begin = 0, .end = 1},
        .related = {nex::RelatedLocation{.span = nex::Span{.file = file, .begin = 198, .end = 199},
                                         .message = "also here"}},
        .help = "h",
    };

    EXPECT_EQ(render_one(map, diagnostic), "error[NX0101]: malformed token\n"
                                           "   --> w.nex:1:1\n"
                                           "    |\n"
                                           "  1 | x\n"
                                           "    | ^\n"
                                           "note: also here\n"
                                           "   --> w.nex:100:1\n"
                                           "    |\n"
                                           "100 | y\n"
                                           "    | ^\n"
                                           "    = help: h\n");
}

TEST(RenderText, WindowStartsAtTheFirstCellUpToCell80AndMovesFromCell81) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(1000, 'a') + "\n").value();

    // Span cell 79 and 80 keep the window at the line's first cell. Cell 81 moves it one cell on,
    // so dots come before and the span is 80 cells into the window, after 3 columns of dots.
    for (const std::uint32_t cell : {79U, 80U}) {
        EXPECT_EQ(
            render_one(map, malformed_at(nex::Span{.file = file, .begin = cell, .end = cell + 1U})),
            snippet_output(cell + 1U, std::string(240, 'a') + "...", std::string(cell, ' ') + "^"));
    }
    EXPECT_EQ(
        render_one(map, malformed_at(nex::Span{.file = file, .begin = 81, .end = 82})),
        snippet_output(82, "..." + std::string(240, 'a') + "...", std::string(83, ' ') + "^"));
}

TEST(RenderText, SpanOfAboutTheWindowSizeGetsCaretsUpToTheWindowEnd) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(1000, 'a') + "\n").value();

    // The span's cells from the first one: 239 and 240 fit, 241 is cut to the 240 of the window.
    for (const std::uint32_t cells : {239U, 240U, 241U}) {
        EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = cells})),
                  snippet_output(1, std::string(240, 'a') + "...",
                                 std::string(std::min(cells, 240U), '^')));
    }
}

TEST(RenderText, WindowOfThreeByteCellsAtTheStartEndsExactlyOrNeedsDots) {
    nex::SourceMap map;
    constexpr std::string_view kEuro{"\xE2\x82\xAC"};

    for (const std::size_t total : {239U, 240U, 241U}) {
        const auto file = map.add("w.nex", repeated(kEuro, total) + "\n").value();
        EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = 3})),
                  snippet_output(1,
                                 repeated(kEuro, std::min<std::size_t>(240U, total)) +
                                     (total > 240U ? "..." : ""),
                                 "^"));
    }
}

TEST(RenderText, WindowOfTwoByteCellsEndingAtTheLineEndHasNoDotsAfter) {
    nex::SourceMap map;
    constexpr std::string_view kEAcute{"\xC3\xA9"};

    // The span is cell 100 (byte 200), so the window starts at cell 20 and would end at cell 260.
    // A line of 259 or 260 cells ends the window with no dots, one of 261 cells needs them.
    for (const std::size_t total : {259U, 260U, 261U}) {
        const auto file = map.add("w.nex", repeated(kEAcute, total) + "\n").value();
        EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 200, .end = 202})),
                  snippet_output(101,
                                 "..." +
                                     repeated(kEAcute, std::min<std::size_t>(240U, total - 20U)) +
                                     (total > 260U ? "..." : ""),
                                 std::string(83, ' ') + "^"));
    }
}

TEST(RenderText, ZeroLengthSpanAtTheEndOfALongLineShowsTheLastCells) {
    nex::SourceMap map;
    const auto file = map.add("w.nex", std::string(1000, 'a') + "\n").value();

    // The window starts 80 cells before the end, so it holds the last 80 cells and no dots follow.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 1000, .end = 1000})),
              snippet_output(1001, "..." + std::string(80, 'a'), std::string(83, ' ') + "^"));
}

TEST(RenderText, SpanOnALaterLineAfterA500ByteLineStartsAtItsOwnFirstByte) {
    nex::SourceMap map;
    // Line 1 is 500 bytes and ends in an LF. Line 2 is 300 bytes, from byte 501 to byte 800.
    const auto file =
        map.add("w.nex", std::string(500, 'a') + "\n" + std::string(300, 'b') + "\n").value();

    // Byte 511 is cell 10 of line 2. The cut is 328 bytes before it, inside line 1, so the search
    // finds the LF there and that LF starts the line.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 511, .end = 512})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:2:11\n"
              "  |\n"
              "2 | " +
                  std::string(240, 'b') +
                  "...\n"
                  "  | " +
                  std::string(10, ' ') + "^\n");

    // Byte 600 is cell 99 of line 2. Its window starts 80 cells before it, at byte 520.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 600, .end = 601})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:2:100\n"
              "  |\n"
              "2 | ..." +
                  std::string(240, 'b') +
                  "...\n"
                  "  | " +
                  std::string(83, ' ') + "^\n");
}

TEST(RenderText, FileStartingWithLineFeedAndSpanAtOffsetZeroShowsAnEmptyCodeLine) {
    nex::SourceMap map;
    // The first line is empty and its end is found at byte 0. The end is not moved back over a CR
    // in front of it, because there is no byte before the line to read.
    const auto file = map.add("l.nex", "\nab\n").value();

    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 0, .end = 1})),
              "error[NX0101]: malformed token\n"
              " --> l.nex:1:1\n"
              "  |\n"
              "1 |\n"
              "  | ^\n");
}

TEST(RenderText, WindowThroughFourByteCharactersKeepsEveryCellWhole) {
    nex::SourceMap map;
    const std::string emoji = utf8_of(0x1F600U);
    // 100 emoji of four bytes each, an x at byte 400, then 200 more emoji and an LF.
    const auto file =
        map.add("w.nex", repeated(emoji, 100) + "x" + repeated(emoji, 200) + "\n").value();

    // The span is the first emoji after the x, at byte 401 and column 102. The window starts 80
    // cells before the span, at the emoji at byte 84. The search starts at byte 73, one byte into
    // an emoji, and skips the bytes that finish it. The output is the same either way, so this test
    // pins the four-byte cell budget (kBytesBefore and kBytesAfter with kMaxCellBytes = 4), which
    // kMaxCellBytes = 3 changes. The skip loop's lower bound has no observable effect and is not
    // tested.
    EXPECT_EQ(render_one(map, malformed_at(nex::Span{.file = file, .begin = 401, .end = 402})),
              "error[NX0101]: malformed token\n"
              " --> w.nex:1:102\n"
              "  |\n"
              "1 | ..." +
                  repeated(emoji, 79) + "x" + repeated(emoji, 160) +
                  "...\n"
                  "  | " +
                  std::string(83, ' ') + "^\n");
}
