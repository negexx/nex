// UTF-8 helpers for the front end: well-formedness (RFC 3629), continuation bytes, the byte order
// mark, and cells (one well-formed code point, or one ill-formed byte, is one cell). Pure functions
// of their bytes, so they are constexpr and never throw.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace nex {

// The byte order mark U+FEFF as UTF-8: EF BB BF.
inline constexpr std::string_view kByteOrderMark{"\xEF\xBB\xBF"};

// UTF-8 encoding of U+FFFD, used by both diagnostic renderers.
inline constexpr std::string_view kReplacementCharacter{"\xEF\xBF\xBD"};

// A continuation byte is 10xxxxxx (80 to BF). It can only follow a lead byte.
[[nodiscard]] constexpr bool is_continuation_byte(char byte) noexcept {
    return (static_cast<std::uint8_t>(byte) & 0xC0U) == 0x80U;
}

// Byte length of the well-formed sequence that starts at text[at], or nullopt when the bytes
// there are ill-formed: no valid lead byte, a truncated sequence, an overlong form, a surrogate
// or a value above U+10FFFF. Requires at < text.size().
[[nodiscard]] constexpr std::optional<std::size_t> utf8_sequence_size(std::string_view text,
                                                                      std::size_t at) noexcept {
    const auto lead = static_cast<std::uint8_t>(text[at]);
    if (lead < 0x80) {
        return std::size_t{1};
    }
    std::size_t length = 0;
    std::uint8_t second_min = 0x80;
    std::uint8_t second_max = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        if (lead == 0xE0) {
            second_min = 0xA0;  // no overlong form below U+0800
        }
        if (lead == 0xED) {
            second_max = 0x9F;  // no surrogates U+D800 to U+DFFF
        }
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        if (lead == 0xF0) {
            second_min = 0x90;  // no overlong form below U+10000
        }
        if (lead == 0xF4) {
            second_max = 0x8F;  // nothing above U+10FFFF
        }
    } else {
        // A stray continuation byte, C0 or C1 (always overlong), or F5 to FF.
        return std::nullopt;
    }
    if (text.size() - at < length) {
        return std::nullopt;  // truncated at the end of the text
    }
    const auto second = static_cast<std::uint8_t>(text[at + 1]);
    if (second < second_min || second > second_max) {
        return std::nullopt;
    }
    for (std::size_t offset = 2; offset < length; ++offset) {
        if (!is_continuation_byte(text[at + offset])) {
            return std::nullopt;
        }
    }
    return length;
}

// Offset of the first byte of the first ill-formed sequence (RFC 3629), or nullopt when the
// text is well-formed. The empty text and a byte order mark are well-formed.
[[nodiscard]] constexpr std::optional<std::size_t>
first_invalid_utf8(std::string_view text) noexcept {
    std::size_t at = 0;
    while (at < text.size()) {
        const std::optional<std::size_t> length = utf8_sequence_size(text, at);
        if (!length) {
            return at;
        }
        at += *length;
    }
    return std::nullopt;
}

// A cell is one well-formed code point or one ill-formed byte. cell_size is the byte length of the
// cell that starts at text[0]: the well-formed sequence there, or 1 for an ill-formed byte. The
// empty text has no cell, so its size is 0.
[[nodiscard]] constexpr std::size_t cell_size(std::string_view text) noexcept {
    if (text.empty()) {
        return 0U;
    }
    return utf8_sequence_size(text, 0).value_or(std::size_t{1});
}

// The number of cells that start before the cell that holds offset, which is the column of offset
// less one. An offset inside a code point is in that code point's cell. An offset at or past the
// end of text gives the cell count of the whole text.
[[nodiscard]] constexpr std::size_t cell_index_of(std::string_view text,
                                                  std::size_t offset) noexcept {
    std::size_t index = 0;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t size = cell_size(text.substr(at));
        if (offset < at + size) {
            break;
        }
        at += size;
        ++index;
    }
    return index;
}

// The byte offset at which cell number index starts. It is the size of text when index is at or
// past the last cell.
[[nodiscard]] constexpr std::size_t cell_offset(std::string_view text, std::size_t index) noexcept {
    std::size_t at = 0;
    for (std::size_t seen = 0; seen < index && at < text.size(); ++seen) {
        at += cell_size(text.substr(at));
    }
    return at;
}

// The code point of a well-formed sequence, of the length cell_size gives it. A one-byte sequence
// is its byte.
[[nodiscard]] constexpr std::uint32_t code_point_value(std::string_view sequence) noexcept {
    std::uint32_t value = static_cast<std::uint8_t>(sequence.front());
    if (sequence.size() > 1U) {
        // The lead byte keeps the bits after its length marker: 5 bits in a 2-byte sequence, and so
        // on.
        value &= 0xFFU >> (sequence.size() + 1U);
    }
    for (const char byte : sequence.substr(1U)) {
        value = (value << 6U) | (static_cast<std::uint8_t>(byte) & 0x3FU);
    }
    return value;
}

}  // namespace nex
