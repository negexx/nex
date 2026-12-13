// Text rendering of diagnostics: the exact layout, caret placement, display-safe source text and
// line number width. Each golden string is the whole output, character for character.
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/text_render.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace {

// Renders one diagnostic on its own.
[[nodiscard]] std::string render_one(const nex::SourceMap& map, const nex::Diagnostic& diagnostic) {
    return nex::render_text(map, std::vector<nex::Diagnostic>{diagnostic});
}

}  // namespace

TEST(RenderText, AnEmptyListRendersNothing) {
    const nex::SourceMap map;

    EXPECT_EQ(nex::render_text(map, std::vector<nex::Diagnostic>{}), "");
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
    const std::vector<nex::Diagnostic> diagnostics{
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
