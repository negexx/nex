// UTF-8 well-formedness (RFC 3629) and the byte order mark. The table holds one row per ill-formed
// class, the boundary code points of each sequence length, and truncation at the end of the text.
#include "support/utf8.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace {

struct Utf8Case {
    std::string_view name;
    std::string_view bytes;
    // Offset of the first ill-formed byte, or nullopt when the bytes are well-formed.
    std::optional<std::size_t> first_invalid;
};

constexpr std::array kUtf8Cases{
    // Well-formed.
    Utf8Case{.name = "empty", .bytes = "", .first_invalid = std::nullopt},
    Utf8Case{.name = "ascii", .bytes = "Nex 0.2\n", .first_invalid = std::nullopt},
    Utf8Case{.name = "two-byte U+00E9", .bytes = "\xC3\xA9", .first_invalid = std::nullopt},
    Utf8Case{.name = "two-byte lowest U+0080", .bytes = "\xC2\x80", .first_invalid = std::nullopt},
    Utf8Case{.name = "two-byte highest U+07FF", .bytes = "\xDF\xBF", .first_invalid = std::nullopt},
    Utf8Case{.name = "three-byte U+20AC", .bytes = "\xE2\x82\xAC", .first_invalid = std::nullopt},
    Utf8Case{
        .name = "three-byte lowest U+0800", .bytes = "\xE0\xA0\x80", .first_invalid = std::nullopt},
    Utf8Case{.name = "three-byte U+D7FF", .bytes = "\xED\x9F\xBF", .first_invalid = std::nullopt},
    Utf8Case{.name = "three-byte U+E000", .bytes = "\xEE\x80\x80", .first_invalid = std::nullopt},
    Utf8Case{.name = "three-byte highest U+FFFF",
             .bytes = "\xEF\xBF\xBF",
             .first_invalid = std::nullopt},
    Utf8Case{.name = "four-byte lowest U+10000",
             .bytes = "\xF0\x90\x80\x80",
             .first_invalid = std::nullopt},
    Utf8Case{
        .name = "four-byte U+1F600", .bytes = "\xF0\x9F\x98\x80", .first_invalid = std::nullopt},
    Utf8Case{.name = "four-byte highest U+10FFFF",
             .bytes = "\xF4\x8F\xBF\xBF",
             .first_invalid = std::nullopt},
    Utf8Case{.name = "byte order mark", .bytes = "\xEF\xBB\xBF", .first_invalid = std::nullopt},
    Utf8Case{.name = "byte order mark then text",
             .bytes = "\xEF\xBB\xBF"
                      "ab",
             .first_invalid = std::nullopt},
    // Ill-formed: the offset is the lead byte, or the stray byte itself.
    Utf8Case{.name = "stray continuation after ASCII", .bytes = "A\x80", .first_invalid = 1U},
    Utf8Case{.name = "lone continuation", .bytes = "\xBF", .first_invalid = 0U},
    Utf8Case{.name = "stray continuation after text", .bytes = "\xC3\xA9\x80", .first_invalid = 2U},
    Utf8Case{.name = "C0 overlong NUL", .bytes = "\xC0\x80", .first_invalid = 0U},
    Utf8Case{.name = "C1 overlong", .bytes = "\xC1\xBF", .first_invalid = 0U},
    Utf8Case{.name = "E0 overlong U+07FF", .bytes = "\xE0\x9F\xBF", .first_invalid = 0U},
    Utf8Case{.name = "E0 overlong NUL", .bytes = "\xE0\x80\x80", .first_invalid = 0U},
    Utf8Case{.name = "F0 overlong U+FFFF", .bytes = "\xF0\x8F\xBF\xBF", .first_invalid = 0U},
    Utf8Case{.name = "F0 overlong NUL", .bytes = "\xF0\x80\x80\x80", .first_invalid = 0U},
    Utf8Case{.name = "surrogate U+D800", .bytes = "\xED\xA0\x80", .first_invalid = 0U},
    Utf8Case{.name = "surrogate U+DFFF", .bytes = "\xED\xBF\xBF", .first_invalid = 0U},
    Utf8Case{.name = "F4 above U+10FFFF", .bytes = "\xF4\x90\x80\x80", .first_invalid = 0U},
    Utf8Case{.name = "lead F5", .bytes = "\xF5\x80\x80\x80", .first_invalid = 0U},
    Utf8Case{.name = "lead F8", .bytes = "\xF8\x88\x80\x80\x80", .first_invalid = 0U},
    Utf8Case{.name = "lead FE", .bytes = "\xFE", .first_invalid = 0U},
    Utf8Case{.name = "lead FF", .bytes = "\xFF", .first_invalid = 0U},
    Utf8Case{.name = "bad second byte", .bytes = "\xE2\x28\xA1", .first_invalid = 0U},
    Utf8Case{.name = "bad third byte", .bytes = "\xE2\x82\x28", .first_invalid = 0U},
    Utf8Case{.name = "bad fourth byte", .bytes = "\xF0\x9F\x98\x41", .first_invalid = 0U},
    Utf8Case{
        .name = "invalid byte after valid text", .bytes = "a\xC3\xA9\xFF", .first_invalid = 3U},
    Utf8Case{.name = "above U+10FFFF after valid text",
             .bytes = "\xE2\x82\xAC\xF4\x90\x80\x80",
             .first_invalid = 3U},
    Utf8Case{.name = "byte order mark then invalid byte",
             .bytes = "\xEF\xBB\xBF\xFF",
             .first_invalid = 3U},
    Utf8Case{.name = "first of two problems", .bytes = "\x80\xFF", .first_invalid = 0U},
    // Truncated at the end of the text: the offset is the lead byte.
    Utf8Case{.name = "truncated two-byte at end", .bytes = "\xC3", .first_invalid = 0U},
    Utf8Case{.name = "truncated three-byte at end", .bytes = "\xE2\x82", .first_invalid = 0U},
    Utf8Case{.name = "truncated four-byte at end", .bytes = "\xF0\x9F\x98", .first_invalid = 0U},
    Utf8Case{.name = "truncated after valid text", .bytes = "ok\xE2\x82", .first_invalid = 2U},
    Utf8Case{.name = "truncated then ASCII",
             .bytes = "\xE2\x82"
                      "A",
             .first_invalid = 0U},
};

// Bytes that follow a run of ASCII in a test text, and where in them the first ill-formed byte is.
struct Tail {
    std::string_view bytes;
    // Offset inside bytes of the first ill-formed byte, or nullopt when bytes are well-formed.
    std::optional<std::size_t> invalid_at;
};

constexpr std::array kTails{
    Tail{.bytes = "", .invalid_at = std::nullopt},
    Tail{.bytes = "\xC3\xA9", .invalid_at = std::nullopt},
    Tail{.bytes = "\xE2\x82\xAC", .invalid_at = std::nullopt},
    Tail{.bytes = "\xF0\x9F\x98\x80", .invalid_at = std::nullopt},
    Tail{.bytes = "\x80", .invalid_at = 0U},
    Tail{.bytes = "\xFF", .invalid_at = 0U},
    Tail{.bytes = "\xC3", .invalid_at = 0U},
    Tail{.bytes = "\xE2\x82", .invalid_at = 0U},
    Tail{.bytes = "\xF0\x9F\x98", .invalid_at = 0U},
    Tail{.bytes = "\xC0\x80", .invalid_at = 0U},
    Tail{.bytes = "\xE0\x80\x80", .invalid_at = 0U},
    Tail{.bytes = "\xED\xA0\x80", .invalid_at = 0U},
    Tail{.bytes = "\xF4\x90\x80\x80", .invalid_at = 0U},
};

constexpr std::size_t kLongestAsciiRun = 20;

// A run of ASCII then the tail gives the offset first_invalid_utf8 should report. The same text
// followed by one more bad byte gives the same offset when the tail is ill-formed, and the offset
// of that byte when the tail is well-formed. The run lengths move every tail through a range of
// offsets, so that a scan which steps over runs of ASCII is checked at each position.
constexpr bool finds_the_first_invalid_byte_after_ascii(std::size_t run, const Tail& tail) {
    const std::string text = std::string(run, 'a').append(tail.bytes);
    const std::optional<std::size_t> expected =
        tail.invalid_at ? std::optional{run + *tail.invalid_at} : std::nullopt;
    const std::size_t after_tail = run + tail.invalid_at.value_or(tail.bytes.size());
    return nex::first_invalid_utf8(text) == expected &&
           nex::first_invalid_utf8(text + '\xFF') == after_tail;
}

constexpr bool finds_it_after_every_run_and_tail() {
    for (std::size_t run = 0; run <= kLongestAsciiRun; ++run) {
        for (const Tail& tail : kTails) {
            if (!finds_the_first_invalid_byte_after_ascii(run, tail)) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

TEST(Utf8, ReportsTheOffsetAfterAsciiRunsOfEveryLength) {
    for (std::size_t run = 0; run <= kLongestAsciiRun; ++run) {
        for (const Tail& tail : kTails) {
            SCOPED_TRACE(run);
            SCOPED_TRACE(tail.bytes);
            EXPECT_TRUE(finds_the_first_invalid_byte_after_ascii(run, tail));
        }
    }
    static_assert(finds_it_after_every_run_and_tail());
}

TEST(Utf8, ReplacementCharacterIsU_FFFDAsUtf8) {
    EXPECT_EQ(nex::kReplacementCharacter, "\xEF\xBF\xBD");
}

TEST(Utf8, ReportsTheOffsetOfTheFirstIllFormedByte) {
    for (const auto& test_case : kUtf8Cases) {
        SCOPED_TRACE(test_case.name);
        EXPECT_EQ(nex::first_invalid_utf8(test_case.bytes), test_case.first_invalid);
    }
}

TEST(Utf8, NulByteIsWellFormedAscii) {
    const std::string bytes{'a', '\0', 'b'};
    EXPECT_EQ(nex::first_invalid_utf8(bytes), std::nullopt);
}

TEST(Utf8, ContinuationBytesAreTheRangeEightyToBF) {
    EXPECT_FALSE(nex::is_continuation_byte(static_cast<char>(0x7F)));
    EXPECT_TRUE(nex::is_continuation_byte(static_cast<char>(0x80)));
    EXPECT_TRUE(nex::is_continuation_byte(static_cast<char>(0xBF)));
    EXPECT_FALSE(nex::is_continuation_byte(static_cast<char>(0xC0)));
}

TEST(Utf8, CheckedAtCompileTime) {
    static_assert(nex::is_continuation_byte(static_cast<char>(0x80)));
    static_assert(!nex::is_continuation_byte(static_cast<char>(0x7F)));
    static_assert(!nex::first_invalid_utf8("\xE2\x82\xAC"));
    static_assert(nex::first_invalid_utf8("a\xFF") == 1U);
    static_assert(nex::first_invalid_utf8("\xE2\x82") == 0U);
    static_assert(noexcept(nex::first_invalid_utf8(std::string_view{})));
    SUCCEED();
}

TEST(Utf8, CellSizeIsTheWellFormedSequenceOrOneByte) {
    EXPECT_EQ(nex::cell_size("a"), 1U);
    EXPECT_EQ(nex::cell_size("\xC3\xA9x"), 2U);
    EXPECT_EQ(nex::cell_size("\xE2\x82\xAC"), 3U);
    EXPECT_EQ(nex::cell_size("\xF0\x9F\x98\x80"), 4U);
    EXPECT_EQ(nex::cell_size("\x80"), 1U);       // a stray continuation byte
    EXPECT_EQ(nex::cell_size("\xE2\x82("), 1U);  // truncated by '('
    EXPECT_EQ(nex::cell_size("\xE2\x82"), 1U);   // truncated at the end
    EXPECT_EQ(nex::cell_size("\xC0\x80"), 1U);   // overlong
    EXPECT_EQ(nex::cell_size(""), 0U);           // no cell at all
}

TEST(Utf8, CellIndexCountsTheCellsBeforeAnOffset) {
    // e-acute (two bytes), a stray 80, then 'x': three cells in four bytes.
    constexpr std::string_view kText{"\xC3\xA9\x80x"};
    EXPECT_EQ(nex::cell_index_of(kText, 0), 0U);
    EXPECT_EQ(nex::cell_index_of(kText, 1), 0U);  // inside e-acute: its cell
    EXPECT_EQ(nex::cell_index_of(kText, 2), 1U);
    EXPECT_EQ(nex::cell_index_of(kText, 3), 2U);
    EXPECT_EQ(nex::cell_index_of(kText, 4), 3U);  // the end of the text
    EXPECT_EQ(nex::cell_index_of(kText, 99), 3U);
}

TEST(Utf8, CellOffsetIsTheFirstByteOfTheCell) {
    constexpr std::string_view kText{"\xC3\xA9\x80x"};
    EXPECT_EQ(nex::cell_offset(kText, 0), 0U);
    EXPECT_EQ(nex::cell_offset(kText, 1), 2U);
    EXPECT_EQ(nex::cell_offset(kText, 2), 3U);
    EXPECT_EQ(nex::cell_offset(kText, 3), 4U);  // past the last cell: the end of the text
    EXPECT_EQ(nex::cell_offset(kText, 9), 4U);
}

TEST(Utf8, CodePointValueDecodesAWellFormedSequence) {
    EXPECT_EQ(nex::code_point_value("a"), 0x61U);
    EXPECT_EQ(nex::code_point_value("\xC2\x9F"), 0x9FU);
    EXPECT_EQ(nex::code_point_value("\xD8\x9C"), 0x061CU);
    EXPECT_EQ(nex::code_point_value("\xE2\x82\xAC"), 0x20ACU);  // euro sign
    EXPECT_EQ(nex::code_point_value("\xF0\x9F\x98\x80"), 0x1F600U);
}

TEST(Utf8, CellHelpersAreConstexprAndNoexcept) {
    static_assert(nex::cell_size("\xE2\x82\xAC") == 3U);
    static_assert(nex::cell_index_of("ab", 2) == 2U);
    static_assert(nex::cell_offset("ab", 1) == 1U);
    static_assert(nex::code_point_value("a") == 0x61U);
    static_assert(noexcept(nex::cell_size(std::string_view{})));
    static_assert(noexcept(nex::cell_index_of(std::string_view{}, 0)));
    static_assert(noexcept(nex::cell_offset(std::string_view{}, 0)));
    static_assert(noexcept(nex::code_point_value(std::string_view{"a"})));
    SUCCEED();
}
