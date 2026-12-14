// SourceMap: file slots and revisions, FileId checks, spans and line and column lookup. Columns
// count code points, and a byte order mark at the start of a file is not a column.
#include "line_column.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using nex_test::at;

// Every lookup, and replace, with an id that names no current snapshot fails with invalid_id.
void expect_invalid_id(nex::SourceMap& map, nex::FileId bad) {
    EXPECT_EQ(map.path(bad), std::unexpected(nex::SourceError::invalid_id));
    EXPECT_EQ(map.text(bad), std::unexpected(nex::SourceError::invalid_id));
    EXPECT_EQ(map.line_count(bad), std::unexpected(nex::SourceError::invalid_id));
    EXPECT_EQ(map.line_text(bad, 1), std::unexpected(nex::SourceError::invalid_id));
    EXPECT_EQ(map.locate(bad, 0), std::unexpected(nex::SourceError::invalid_id));
    EXPECT_EQ(map.replace(bad, "x"), std::unexpected(nex::SourceError::invalid_id));
}

// The file added at position index (1 or more) answers its own path, text and lines.
void expect_numbered_file(const nex::SourceMap& map, nex::FileId id, std::size_t index) {
    SCOPED_TRACE(index);
    const auto body = std::format("line {}\n", index);
    EXPECT_EQ(map.path(id).value(), std::format("file-{}.nex", index));
    EXPECT_EQ(map.text(id).value(), body);
    EXPECT_EQ(map.locate(id, 5), at(1, 6));  // the first digit of the number
    EXPECT_EQ(map.locate(id, static_cast<std::uint32_t>(body.size())), at(2, 1));
}

// U+1F600 as UTF-8, a four-byte code point.
constexpr std::string_view kGrinning{"\xF0\x9F\x98\x80"};

[[nodiscard]] std::string repeated(std::string_view unit, std::size_t count) {
    std::string out;
    out.reserve(unit.size() * count);
    for (std::size_t index = 0; index < count; ++index) {
        out += unit;
    }
    return out;
}

// A line of 4100 bytes with its LF: 4094 'a', U+1F600 at bytes 4094 to 4097, so that byte 4096 is
// inside it, and 'b'. The code point is cell 4095 and the 'b' is cell 4096.
[[nodiscard]] std::string straddling_line() {
    return std::format("{}{}b\n", std::string(4094, 'a'), kGrinning);
}

void expect_straddling_line(const nex::SourceMap& map, nex::FileId file, std::uint32_t line) {
    constexpr std::uint32_t kLineBytes = 4100;
    const std::uint32_t start = (line - 1U) * kLineBytes;
    EXPECT_EQ(map.line_text(file, line).value().size(), kLineBytes - 1U);
    // The last 'a', all four bytes of U+1F600, 'b' and LF.
    constexpr std::array kColumns{4094U, 4095U, 4095U, 4095U, 4095U, 4096U, 4097U};
    std::uint32_t offset = start + 4093U;
    for (const auto column : kColumns) {
        EXPECT_EQ(map.locate(file, offset), at(line, column)) << offset;
        ++offset;
    }
    EXPECT_EQ(map.locate(file, start + kLineBytes), at(line + 1U, 1));
}

// Lines with every shape the index must handle: empty, with a CR inside, and ended by LF or CRLF.
struct MixedLines {
    std::vector<std::string> lines;
    std::vector<std::uint32_t> starts;
    std::string text;
};

[[nodiscard]] MixedLines make_mixed_lines(std::size_t count) {
    MixedLines mixed;
    for (std::size_t index = 0; index < count; ++index) {
        std::string content = index % 11 == 0 ? "" : std::format("line {}", index);
        if (index % 5 == 0 && !content.empty()) {
            content += "\rx";
        }
        mixed.starts.push_back(static_cast<std::uint32_t>(mixed.text.size()));
        mixed.text += content;
        if (index + 1 < count) {
            mixed.text += index % 3 == 0 ? "\r\n" : "\n";
        }
        mixed.lines.push_back(std::move(content));
    }
    return mixed;
}

// The file's line at index (0 based) has the text and the start that mixed recorded for it.
void expect_indexed_line(const nex::SourceMap& map, nex::FileId id, std::size_t index,
                         const MixedLines& mixed) {
    SCOPED_TRACE(index);
    EXPECT_EQ(map.line_text(id, index + 1).value(), mixed.lines[index]);
    EXPECT_EQ(map.locate(id, mixed.starts[index]), at(index + 1, 1));
}

}  // namespace

TEST(SourceMap, TwoFilesKeepIndependentLines) {
    nex::SourceMap map;
    const auto first = map.add("a.nex", "one\ntwo\n").value();
    const auto second = map.add("b.nex", "x\r\ny").value();

    EXPECT_EQ(map.size(), 2U);
    EXPECT_EQ(map.path(first).value(), "a.nex");
    EXPECT_EQ(map.path(second).value(), "b.nex");
    EXPECT_EQ(map.line_count(first).value(), 3U);
    EXPECT_EQ(map.line_count(second).value(), 2U);
    EXPECT_EQ(map.line_text(first, 2).value(), "two");
    EXPECT_EQ(map.line_text(second, 1).value(), "x");
    EXPECT_EQ(map.locate(first, 4), at(2, 1));
    EXPECT_EQ(map.locate(second, 3), at(2, 1));
}

TEST(SourceMap, LineFeedEndsItsLine) {
    nex::SourceMap map;
    const auto file = map.add("lf.nex", "ab\ncd").value();

    EXPECT_EQ(map.line_count(file).value(), 2U);
    EXPECT_EQ(map.line_text(file, 1).value(), "ab");
    EXPECT_EQ(map.line_text(file, 2).value(), "cd");
    EXPECT_EQ(map.locate(file, 0), at(1, 1));
    EXPECT_EQ(map.locate(file, 2), at(1, 3));  // the LF belongs to the line it ends
    EXPECT_EQ(map.locate(file, 3), at(2, 1));  // the byte after the LF starts line 2
    EXPECT_EQ(map.locate(file, 5), at(2, 3));  // end of file
}

TEST(SourceMap, CarriageReturnLineFeedIsOneLineEnd) {
    nex::SourceMap map;
    const auto file = map.add("crlf.nex", "ab\r\ncd").value();

    EXPECT_EQ(map.line_count(file).value(), 2U);
    EXPECT_EQ(map.line_text(file, 1).value(), "ab");  // the CR is not part of the text
    EXPECT_EQ(map.line_text(file, 2).value(), "cd");
    EXPECT_EQ(map.locate(file, 2), at(1, 3));  // CR: after the two cells, the line end
    EXPECT_EQ(map.locate(file, 3), at(1, 3));  // LF: the same column as the CR
    EXPECT_EQ(map.locate(file, 4), at(2, 1));
}

TEST(SourceMap, BareCarriageReturnIsNotALineEnd) {
    nex::SourceMap map;
    const auto file = map.add("cr.nex", "ab\rcd\r").value();

    EXPECT_EQ(map.line_count(file).value(), 1U);
    EXPECT_EQ(map.line_text(file, 1).value(), "ab\rcd\r");
    EXPECT_EQ(map.locate(file, 2), at(1, 3));
    EXPECT_EQ(map.locate(file, 3), at(1, 4));
    EXPECT_EQ(map.locate(file, 6), at(1, 7));  // end of file after the trailing CR
}

TEST(SourceMap, FinalNewlineMakesAnEmptyLastLine) {
    nex::SourceMap map;
    const auto file = map.add("end.nex", "ab\n").value();

    EXPECT_EQ(map.line_count(file).value(), 2U);
    EXPECT_EQ(map.line_text(file, 2).value(), "");
    EXPECT_EQ(map.locate(file, 3), at(2, 1));
    EXPECT_EQ(map.locate(file, 4), std::unexpected(nex::SourceError::out_of_range));
}

TEST(SourceMap, EmptyFileHasOneEmptyLine) {
    nex::SourceMap map;
    const auto file = map.add("empty.nex", "").value();

    EXPECT_EQ(map.line_count(file).value(), 1U);
    EXPECT_EQ(map.line_text(file, 1).value(), "");
    EXPECT_EQ(map.locate(file, 0), at(1, 1));
    EXPECT_EQ(map.locate(file, 1), std::unexpected(nex::SourceError::out_of_range));
}

TEST(SourceMap, LineTextForFirstEmptyAndLastLinesAndOutOfRangeLines) {
    nex::SourceMap map;
    const auto file = map.add("lines.nex", "first\r\n\r\nlast").value();

    EXPECT_EQ(map.line_count(file).value(), 3U);
    EXPECT_EQ(map.line_text(file, 1).value(), "first");
    EXPECT_EQ(map.line_text(file, 2).value(), "");
    EXPECT_EQ(map.line_text(file, 3).value(), "last");
    EXPECT_EQ(map.line_text(file, 0), std::unexpected(nex::SourceError::out_of_range));
    EXPECT_EQ(map.line_text(file, 4), std::unexpected(nex::SourceError::out_of_range));
}

TEST(SourceMap, TextThatStartsWithALineEndHasAnEmptyFirstLine) {
    nex::SourceMap map;
    const auto lf = map.add("lf.nex", "\nx").value();
    const auto crlf = map.add("crlf.nex", "\r\nx").value();

    EXPECT_EQ(map.line_count(lf).value(), 2U);
    EXPECT_EQ(map.line_text(lf, 1).value(), "");
    EXPECT_EQ(map.line_text(lf, 2).value(), "x");
    EXPECT_EQ(map.locate(lf, 0), at(1, 1));
    EXPECT_EQ(map.locate(lf, 1), at(2, 1));

    EXPECT_EQ(map.line_count(crlf).value(), 2U);
    EXPECT_EQ(map.line_text(crlf, 1).value(), "");
    EXPECT_EQ(map.line_text(crlf, 2).value(), "x");
}

TEST(SourceMap, LineTextStripsOneCarriageReturnBeforeTheLineFeedOnly) {
    nex::SourceMap map;
    const auto file = map.add("cr.nex", "a\r\r\nb\rc\nd").value();

    EXPECT_EQ(map.line_text(file, 1).value(), "a\r");   // the lone CR stays
    EXPECT_EQ(map.line_text(file, 2).value(), "b\rc");  // a CR inside a line stays
    EXPECT_EQ(map.line_text(file, 3).value(), "d");
}

TEST(SourceMap, LineTextKeepsTheByteOrderMarkThatLocateIgnores) {
    nex::SourceMap map;
    const auto file = map.add("bom.nex", "\xEF\xBB\xBF"
                                         "ab")
                          .value();

    // line_text is raw bytes, so a caller that prints it aligns a caret by locate's columns.
    EXPECT_EQ(map.line_text(file, 1).value(), "\xEF\xBB\xBF"
                                              "ab");
    EXPECT_EQ(map.locate(file, 3), at(1, 1));
}

TEST(SourceMap, ByteOrderMarkAtFileStartIsNoColumn) {
    nex::SourceMap map;
    // BOM, "ab", LF.
    const auto file = map.add("bom.nex", "\xEF\xBB\xBF"
                                         "ab\n")
                          .value();

    EXPECT_EQ(map.locate(file, 0), at(1, 1));  // inside the BOM
    EXPECT_EQ(map.locate(file, 1), at(1, 1));  // inside the BOM
    EXPECT_EQ(map.locate(file, 2), at(1, 1));  // inside the BOM
    EXPECT_EQ(map.locate(file, 3), at(1, 1));  // 'a' is the first column
    EXPECT_EQ(map.locate(file, 4), at(1, 2));  // 'b'
    EXPECT_EQ(map.locate(file, 5), at(1, 3));  // LF
    EXPECT_EQ(map.locate(file, 6), at(2, 1));
}

TEST(SourceMap, ByteOrderMarkOnlyFileEndsInColumnOne) {
    nex::SourceMap map;
    const auto file = map.add("bom-only.nex", "\xEF\xBB\xBF").value();

    EXPECT_EQ(map.line_count(file).value(), 1U);
    EXPECT_EQ(map.locate(file, 2), at(1, 1));
    EXPECT_EQ(map.locate(file, 3), at(1, 1));
}

TEST(SourceMap, ByteOrderMarkElsewhereIsOneColumn) {
    nex::SourceMap map;
    // "a", BOM at offset 1, "b". The BOM is an ordinary code point here.
    const auto early = map.add("early.nex", "a\xEF\xBB\xBF"
                                            "b")
                           .value();
    EXPECT_EQ(map.locate(early, 1), at(1, 2));
    EXPECT_EQ(map.locate(early, 2), at(1, 2));  // inside the BOM: its code point
    EXPECT_EQ(map.locate(early, 4), at(1, 3));  // 'b'

    // "abc", BOM at offset 3, "d".
    const auto late = map.add("late.nex", "abc\xEF\xBB\xBF"
                                          "d")
                          .value();
    EXPECT_EQ(map.locate(late, 3), at(1, 4));
    EXPECT_EQ(map.locate(late, 6), at(1, 5));  // 'd'
}

TEST(SourceMap, MultibyteCodePointsCountOneColumnEach) {
    nex::SourceMap map;
    // e-acute (C3 A9) at 0, euro sign (E2 82 AC) at 2, U+1F600 (F0 9F 98 80) at 5, x at 9, LF
    // at 10.
    const auto file = map.add("text.nex", "\xC3\xA9"
                                          "\xE2\x82\xAC"
                                          "\xF0\x9F\x98\x80"
                                          "x\n")
                          .value();

    EXPECT_EQ(map.line_text(file, 1).value(), "\xC3\xA9"
                                              "\xE2\x82\xAC"
                                              "\xF0\x9F\x98\x80"
                                              "x");
    EXPECT_EQ(map.locate(file, 0), at(1, 1));
    EXPECT_EQ(map.locate(file, 2), at(1, 2));
    EXPECT_EQ(map.locate(file, 5), at(1, 3));
    EXPECT_EQ(map.locate(file, 9), at(1, 4));
    EXPECT_EQ(map.locate(file, 10), at(1, 5));
    EXPECT_EQ(map.locate(file, 11), at(2, 1));
}

TEST(SourceMap, OffsetInsideAMultibyteSequenceMapsToItsCodePoint) {
    nex::SourceMap map;
    const auto file = map.add("inside.nex", "\xC3\xA9"
                                            "\xE2\x82\xAC"
                                            "\xF0\x9F\x98\x80"
                                            "x\n")
                          .value();

    EXPECT_EQ(map.locate(file, 1), at(1, 1));  // second byte of e-acute
    EXPECT_EQ(map.locate(file, 3), at(1, 2));  // second byte of the euro sign
    EXPECT_EQ(map.locate(file, 4), at(1, 2));  // third byte of the euro sign
    EXPECT_EQ(map.locate(file, 7), at(1, 3));  // third byte of U+1F600
    EXPECT_EQ(map.locate(file, 8), at(1, 3));  // last byte of U+1F600
}

TEST(SourceMap, SpanOnALineEndAndAtEndOfFileGivesItsBounds) {
    nex::SourceMap map;
    const auto file = map.add("span.nex", "ab\ncd").value();
    // The LF is the last byte of line 1.
    const nex::Span line_end{.file = file, .begin = 2, .end = 3};
    // "cd" through the end of the file.
    const nex::Span tail{.file = file, .begin = 3, .end = 5};

    EXPECT_EQ(map.locate(line_end.file, line_end.begin), at(1, 3));
    EXPECT_EQ(map.locate(line_end.file, line_end.end), at(2, 1));
    EXPECT_EQ(map.locate(tail.file, tail.end), at(2, 3));
    EXPECT_EQ(map.text(tail.file).value().substr(tail.begin, tail.end - tail.begin), "cd");
}

TEST(SourceMap, LocateAcceptsEndOfFileAndRejectsPastIt) {
    nex::SourceMap map;
    const auto file = map.add("eof.nex", "ab").value();

    EXPECT_EQ(map.locate(file, 2), at(1, 3));
    EXPECT_EQ(map.locate(file, 3), std::unexpected(nex::SourceError::out_of_range));
    EXPECT_EQ(map.locate(file, std::numeric_limits<std::uint32_t>::max()),
              std::unexpected(nex::SourceError::out_of_range));
}

TEST(SourceMap, UnknownIndexAndBadRevisionAreInvalidIds) {
    nex::SourceMap map;
    const auto file = map.add("a.nex", "text").value();
    const std::array<nex::FileId, 3> bad_ids{
        nex::FileId{.index = 7, .revision = 1},           // no such file
        nex::FileId{.index = file.index, .revision = 0},  // revision 0 never exists
        nex::FileId{.index = file.index, .revision = 2},  // above the current revision
    };

    for (const auto bad : bad_ids) {
        expect_invalid_id(map, bad);
    }
    EXPECT_EQ(map.size(), 1U);
    EXPECT_EQ(map.text(file).value(), "text");
}

TEST(SourceMap, ReplaceMakesTheOldIdStaleAndKeepsItsTextReadable) {
    nex::SourceMap map;
    const auto old_id = map.add("a.nex", "old").value();
    const std::string_view old_text = map.text(old_id).value();

    const auto new_id = map.replace(old_id, "new\ntext").value();

    EXPECT_EQ(new_id.index, old_id.index);
    EXPECT_EQ(new_id.revision, 2U);
    EXPECT_EQ(map.size(), 1U);
    EXPECT_EQ(map.path(old_id), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.text(old_id), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.line_count(old_id), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.line_text(old_id, 1), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.locate(old_id, 0), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.replace(old_id, "again"), std::unexpected(nex::SourceError::stale_id));

    EXPECT_EQ(map.path(new_id).value(), "a.nex");
    EXPECT_EQ(map.text(new_id).value(), "new\ntext");
    EXPECT_EQ(map.line_count(new_id).value(), 2U);
    EXPECT_EQ(map.locate(new_id, 4), at(2, 1));

    // A view taken before the replace still reads the old bytes.
    EXPECT_EQ(old_text, "old");
}

TEST(SourceMap, EveryEarlierRevisionIsStaleAfterAnotherReplace) {
    nex::SourceMap map;
    const auto first = map.add("a.nex", "one").value();
    const auto second = map.replace(first, "two").value();
    const auto third = map.replace(second, "three").value();

    EXPECT_EQ(third.revision, 3U);
    EXPECT_EQ(map.text(first), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.text(second), std::unexpected(nex::SourceError::stale_id));
    EXPECT_EQ(map.text(third).value(), "three");
}

TEST(SourceMap, ReplacingOneFileLeavesAnotherCurrent) {
    nex::SourceMap map;
    const auto changed = map.add("a.nex", "a").value();
    const auto other = map.add("b.nex", "b\nb").value();
    const auto changed_again = map.replace(changed, "aa").value();

    EXPECT_EQ(map.text(other).value(), "b\nb");
    EXPECT_EQ(map.line_count(other).value(), 2U);
    EXPECT_EQ(map.locate(other, 2), at(2, 1));
    EXPECT_EQ(map.text(changed_again).value(), "aa");
}

TEST(SourceMap, FileIdComparesByIndexThenRevision) {
    static_assert(nex::FileId{.index = 1, .revision = 2} == nex::FileId{.index = 1, .revision = 2});
    static_assert(nex::FileId{.index = 0, .revision = 9} < nex::FileId{.index = 1, .revision = 0});
    static_assert(nex::FileId{.index = 1, .revision = 1} < nex::FileId{.index = 1, .revision = 2});
    SUCCEED();
}

TEST(SourceMap, OffsetLimitIsUint32Max) {
    static_assert(sizeof(std::size_t) > sizeof(std::uint32_t),
                  "the limit test needs 64-bit size_t");
    constexpr auto kLimit = static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max());

    EXPECT_TRUE(nex::fits_in_offsets(0));
    EXPECT_TRUE(nex::fits_in_offsets(kLimit));
    EXPECT_FALSE(nex::fits_in_offsets(kLimit + 1));
}

TEST(SourceMap, LineAndColumnAreSixtyFourBitsWide) {
    // A file of 4294967295 bytes can have a column or a line number of 4294967296 (the end column
    // of a file of that many ASCII bytes and one ill-formed byte, or the empty last line after that
    // many LFs), so 32 bits would wrap it to 0. Offsets stay 32 bits.
    static_assert(std::same_as<decltype(nex::LineColumn::line), std::uint64_t>);
    static_assert(std::same_as<decltype(nex::LineColumn::column), std::uint64_t>);
    static_assert(std::same_as<decltype(nex::Span::begin), std::uint32_t>);
    nex::SourceMap map;
    const auto file = map.add("a.nex", "ab\ncd").value();

    const auto position = map.locate(file, 4);

    ASSERT_TRUE(position.has_value());
    static_assert(std::same_as<std::remove_cvref_t<decltype(position->line)>, std::uint64_t>);
    static_assert(std::same_as<std::remove_cvref_t<decltype(position->column)>, std::uint64_t>);
    EXPECT_EQ(*position, at(2, 2));
}

TEST(SourceMap, LineNumbersAbove32BitsAreOutOfRangeAndDoNotWrap) {
    nex::SourceMap map;
    const auto file = map.add("a.nex", "one\ntwo\n").value();
    constexpr std::uint64_t kFirstBeyond32Bits = std::uint64_t{1} << 32U;

    // Line 4294967297 would be line 1 if it were cut to 32 bits.
    EXPECT_EQ(map.line_text(file, kFirstBeyond32Bits),
              std::unexpected(nex::SourceError::out_of_range));
    EXPECT_EQ(map.line_text(file, kFirstBeyond32Bits + 1U),
              std::unexpected(nex::SourceError::out_of_range));
}

TEST(SourceMap, ErrorNamesAreTheDiagnosticWording) {
    EXPECT_EQ(nex::to_string(nex::SourceError::invalid_id), "invalid file id");
    EXPECT_EQ(nex::to_string(nex::SourceError::stale_id), "stale file id");
    EXPECT_EQ(nex::to_string(nex::SourceError::too_large), "file too large");
    EXPECT_EQ(nex::to_string(nex::SourceError::out_of_range), "offset out of range");
}

TEST(SourceMap, AddAcceptsSmallFilesIncludingEmptyOnes) {
    nex::SourceMap map;

    EXPECT_TRUE(map.add("empty.nex", "").has_value());
    EXPECT_TRUE(map.add("big.nex", std::string(4096, 'x')).has_value());
    EXPECT_EQ(map.size(), 2U);
}

TEST(SourceMap, EarlierViewsSurviveTenThousandAdds) {
    constexpr std::size_t kFileCount = 10000;
    nex::SourceMap map;
    // Short text, so std::string keeps it inside its own object. A moved snapshot would change
    // the address of this view.
    const auto first = map.add("file-0.nex", "a\nb").value();
    const std::string_view first_text = map.text(first).value();
    const auto* const first_data = first_text.data();

    std::vector<nex::FileId> ids{first};
    ids.reserve(kFileCount);
    for (std::size_t index = 1; index < kFileCount; ++index) {
        ids.push_back(
            map.add(std::format("file-{}.nex", index), std::format("line {}\n", index)).value());
    }

    EXPECT_EQ(map.size(), kFileCount);
    EXPECT_EQ(first_text, "a\nb");
    EXPECT_EQ(map.text(first).value().data(), first_data);
    for (const auto [index, id] : std::views::enumerate(ids) | std::views::drop(1)) {
        expect_numbered_file(map, id, static_cast<std::size_t>(index));
    }
}

TEST(SourceMap, CarriageReturnOfCrlfIsTheLineEndColumnOnEveryLine) {
    nex::SourceMap map;
    const auto file = map.add("crlf.nex", "ab\r\ncd\r\n").value();

    EXPECT_EQ(map.locate(file, 6), at(2, 3));  // CR of the second line
    EXPECT_EQ(map.locate(file, 7), at(2, 3));  // its LF
    EXPECT_EQ(map.locate(file, 8), at(3, 1));  // end of file, after the final line feed
}

TEST(SourceMap, LoneCarriageReturnMidLineIsOneColumn) {
    nex::SourceMap map;
    const auto file = map.add("cr.nex", "ab\rcd\n").value();

    EXPECT_EQ(map.line_count(file).value(), 2U);
    EXPECT_EQ(map.line_text(file, 1).value(), "ab\rcd");  // not before an LF, so kept
    EXPECT_EQ(map.locate(file, 2), at(1, 3));             // the CR is a cell of its own
    EXPECT_EQ(map.locate(file, 3), at(1, 4));             // c
    EXPECT_EQ(map.locate(file, 5), at(1, 6));             // LF: after the five cells
}

TEST(SourceMap, StrayContinuationByteIsOneColumn) {
    nex::SourceMap map;
    const auto file = map.add("cont.nex", "a\x80"
                                          "b\n")
                          .value();

    EXPECT_EQ(map.locate(file, 1), at(1, 2));  // the stray byte is a cell of its own
    EXPECT_EQ(map.locate(file, 2), at(1, 3));  // b
    EXPECT_EQ(map.locate(file, 3), at(1, 4));  // LF
}

TEST(SourceMap, TruncatedSequenceBeforeParenIsTwoColumns) {
    nex::SourceMap map;
    const auto file = map.add("trunc.nex", "\xE2\x82(\n").value();

    EXPECT_EQ(map.locate(file, 1), at(1, 2));  // the 82 byte is a cell of its own
    EXPECT_EQ(map.locate(file, 2), at(1, 3));  // (
    EXPECT_EQ(map.locate(file, 3), at(1, 4));  // LF
}

TEST(SourceMap, IllFormedBytesBeforeTheOffsetCountOneColumnEach) {
    nex::SourceMap map;
    const auto file = map.add("bad.nex", "\xFF\xFE"
                                         "ab\n")
                          .value();

    EXPECT_EQ(map.locate(file, 2), at(1, 3));  // a: two cells before it
    EXPECT_EQ(map.locate(file, 3), at(1, 4));  // b
    EXPECT_EQ(map.locate(file, 4), at(1, 5));  // LF
}

TEST(SourceMap, BomOnlyFileHasOneColumnAtEveryOffset) {
    nex::SourceMap map;
    const auto file = map.add("bom.nex", "\xEF\xBB\xBF").value();

    EXPECT_EQ(map.line_count(file).value(), 1U);
    EXPECT_EQ(map.locate(file, 0), at(1, 1));
    EXPECT_EQ(map.locate(file, 2), at(1, 1));
    EXPECT_EQ(map.locate(file, 3), at(1, 1));  // end of file, after the BOM: no cell
}

TEST(SourceMap, FourByteCodePointAcrossByte4096OnEachOfSeveralLongLines) {
    nex::SourceMap map;
    const auto file = map.add("long.nex", repeated(straddling_line(), 3)).value();

    EXPECT_EQ(map.line_count(file).value(), 4U);
    for (std::uint32_t line = 1; line <= 3; ++line) {
        SCOPED_TRACE(line);
        expect_straddling_line(map, file, line);
    }
}

TEST(SourceMap, CheckpointsExcludeTheInitialBomAndTheCrLfTerminator) {
    nex::SourceMap map;
    // The second line starts with two stray continuation bytes. Its columns start over at 1.
    const std::string line = repeated("\xC3\xA9", 4096);
    const auto file = map.add("mixed.nex", "\xEF\xBB\xBF" + line + "\r\n\x80\x80" + line).value();
    EXPECT_EQ(map.locate(file, 4099), at(1, 2049));
    EXPECT_EQ(map.locate(file, 4100), at(1, 2049));
    EXPECT_EQ(map.locate(file, 8195), at(1, 4097));
    EXPECT_EQ(map.locate(file, 8196), at(1, 4097));
    EXPECT_EQ(map.locate(file, 8197), at(2, 1));
    EXPECT_EQ(map.locate(file, 8199), at(2, 3));
    EXPECT_EQ(map.locate(file, 16391), at(2, 4099));
}

TEST(SourceMap, FarApartLookupsOnOneLongMixedWidthLine) {
    constexpr std::size_t kCells = 20000;
    nex::SourceMap map;
    const auto file = map.add("long.nex", repeated("\xC3\xA9", kCells) + "\n").value();

    for (std::size_t step = 0; step < 100; ++step) {
        const std::size_t cell = (step * 7919U) % kCells;
        // Either byte of the e-acute that is cell number cell.
        const auto offset = static_cast<std::uint32_t>((2U * cell) + (step % 2U));
        SCOPED_TRACE(offset);
        EXPECT_EQ(map.locate(file, offset), at(1, cell + 1U));
    }
    EXPECT_EQ(map.locate(file, static_cast<std::uint32_t>(2U * kCells)), at(1, kCells + 1U));
}

TEST(SourceMap, TextOfOnlyLineFeedsHasOneMoreLineThanItHasLineFeeds) {
    nex::SourceMap map;
    const auto one = map.add("one.nex", "\n").value();
    const auto two = map.add("two.nex", "\n\n").value();

    EXPECT_EQ(map.line_count(one).value(), 2U);
    EXPECT_EQ(map.line_text(one, 1).value(), "");
    EXPECT_EQ(map.line_text(one, 2).value(), "");
    EXPECT_EQ(map.locate(one, 0), at(1, 1));
    EXPECT_EQ(map.locate(one, 1), at(2, 1));

    EXPECT_EQ(map.line_count(two).value(), 3U);
    EXPECT_EQ(map.line_text(two, 2).value(), "");
    EXPECT_EQ(map.line_text(two, 3).value(), "");
    EXPECT_EQ(map.locate(two, 1), at(2, 1));
    EXPECT_EQ(map.locate(two, 2), at(3, 1));
}

TEST(SourceMap, LoneCarriageReturnsAloneDoNotSplitTheText) {
    nex::SourceMap map;
    const auto file = map.add("cr.nex", "\r\r").value();

    EXPECT_EQ(map.line_count(file).value(), 1U);
    EXPECT_EQ(map.line_text(file, 1).value(), "\r\r");
    EXPECT_EQ(map.locate(file, 2), at(1, 3));
}

TEST(SourceMap, EveryLineOfAFileOfThousandsOfMixedLinesIsIndexed) {
    constexpr std::size_t kLineCount = 5000;
    const MixedLines mixed = make_mixed_lines(kLineCount);
    nex::SourceMap map;
    const auto plain = map.add("mixed.nex", mixed.text).value();
    const auto terminated = map.add("terminated.nex", mixed.text + "\n").value();

    EXPECT_EQ(map.line_count(plain).value(), kLineCount);
    EXPECT_EQ(map.line_count(terminated).value(), kLineCount + 1);
    for (std::size_t index = 0; index < kLineCount; ++index) {
        expect_indexed_line(map, plain, index, mixed);
        expect_indexed_line(map, terminated, index, mixed);
    }
    EXPECT_EQ(map.line_text(terminated, kLineCount + 1).value(), "");
    EXPECT_EQ(map.locate(terminated, static_cast<std::uint32_t>(mixed.text.size() + 1)),
              at(kLineCount + 1, 1));
}
