// UTF-8 helpers for the front end: well-formedness (RFC 3629), continuation bytes and the byte
// order mark. Pure functions of their bytes, so they are constexpr and never throw.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace nex {

// The byte order mark U+FEFF as UTF-8: EF BB BF.
inline constexpr std::string_view kByteOrderMark{"\xEF\xBB\xBF"};

// A continuation byte is 10xxxxxx (80 to BF). It can only follow a lead byte.
[[nodiscard]] constexpr bool is_continuation_byte(char byte) noexcept {
    return (static_cast<std::uint8_t>(byte) & 0xC0U) == 0x80U;
}

// In well-formed UTF-8, every byte that is not a continuation byte starts a code point.
[[nodiscard]] constexpr bool is_code_point_start(char byte) noexcept {
    return !is_continuation_byte(byte);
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

}  // namespace nex
