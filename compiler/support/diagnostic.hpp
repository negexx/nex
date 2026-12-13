// Diagnostics: codes, severities, the locations a diagnostic points at, and the resolved form of a
// span. Values and lookups only. Nothing here throws, prints or reads a file.
#pragma once

#include "support/source_map.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

// A diagnostic code, NX followed by a number from 0 to 9999. The constructor is private, so a code
// comes from parse or from code<N>(), and an invalid code cannot be built.
class DiagnosticCode {
public:
    static constexpr std::uint16_t kMaxNumber = 9999;

    // Exactly "NX" and four ASCII digits. Anything else, including lower case and spaces, is
    // nullopt.
    [[nodiscard]] static constexpr std::optional<DiagnosticCode>
    parse(std::string_view text) noexcept {
        constexpr std::string_view kPrefix{"NX"};
        constexpr std::size_t kDigitCount = 4;
        if (text.size() != kPrefix.size() + kDigitCount || !text.starts_with(kPrefix)) {
            return std::nullopt;
        }
        std::uint16_t value = 0;
        for (const char digit : text.substr(kPrefix.size())) {
            if (!is_digit(digit)) {
                return std::nullopt;
            }
            const auto digit_value = static_cast<std::uint16_t>(digit - '0');
            value = static_cast<std::uint16_t>((value * 10U) + digit_value);
        }
        return DiagnosticCode{value};
    }

    // The code with number N, for a compile-time constant.
    template <std::uint16_t N>
        requires(N <= kMaxNumber)
    [[nodiscard]] static constexpr DiagnosticCode code() noexcept {
        return DiagnosticCode{N};
    }

    [[nodiscard]] constexpr std::uint16_t number() const noexcept { return number_; }

    // The phase group: the hundreds of the number, as in the registry.
    [[nodiscard]] constexpr std::uint16_t group() const noexcept {
        return static_cast<std::uint16_t>(number_ / 100U);
    }

    // "NX" and the number in four digits, for example "NX0101".
    [[nodiscard]] std::string text() const;

    friend constexpr bool operator==(const DiagnosticCode&, const DiagnosticCode&) = default;
    friend constexpr std::strong_ordering operator<=>(const DiagnosticCode&,
                                                      const DiagnosticCode&) = default;

private:
    [[nodiscard]] static constexpr bool is_digit(char character) noexcept {
        return character >= '0' && character <= '9';
    }

    constexpr explicit DiagnosticCode(std::uint16_t code_number) noexcept : number_{code_number} {}

    std::uint16_t number_{};
};

// The registered codes. Each has a row in docs/contracts/diagnostic-codes.md.
namespace codes {

inline constexpr DiagnosticCode kCannotReadFile = DiagnosticCode::code<1>();
inline constexpr DiagnosticCode kSourceTooLarge = DiagnosticCode::code<2>();
inline constexpr DiagnosticCode kMalformedToken = DiagnosticCode::code<101>();

inline constexpr std::array<DiagnosticCode, 3> kRegistered{kCannotReadFile, kSourceTooLarge,
                                                           kMalformedToken};

// Every registered code, in code order.
[[nodiscard]] constexpr std::span<const DiagnosticCode> registered_codes() noexcept {
    return kRegistered;
}

}  // namespace codes

enum class Severity { error, warning, note };

[[nodiscard]] constexpr std::string_view to_string(Severity severity) noexcept {
    switch (severity) {
        case Severity::error:
            return "error";
        case Severity::warning:
            return "warning";
        case Severity::note:
            return "note";
    }
    std::unreachable();
}

// A file that the source map does not hold, such as one that cannot be read.
struct PathOnly {
    std::string path;
};

// Where a diagnostic points: a span of a file in the map, or a path with no span.
using Location = std::variant<Span, PathOnly>;

struct RelatedLocation {
    Span span{};
    std::string message;
};

struct Diagnostic {
    DiagnosticCode code;
    Severity severity;
    std::string message;
    Location primary;
    std::vector<RelatedLocation> related;
    std::optional<std::string> help;
};

// A span with its path and both ends as line and column. The path views the text of one revision
// in the map, so it stays valid for as long as the map holds that revision.
struct ResolvedSpan {
    std::string_view path;
    std::uint32_t begin_offset{};
    std::uint32_t end_offset{};
    LineColumn begin{};
    LineColumn end{};

    friend bool operator==(const ResolvedSpan&, const ResolvedSpan&) = default;
};

// Looks up both ends of a span. An id that names no current snapshot gives its error. A span whose
// begin is after its end, or whose end is past the text, is out_of_range. The end is the position
// of end_offset, so a span that ends on a line break is on that line.
[[nodiscard]] std::expected<ResolvedSpan, SourceError> resolve(const SourceMap& map,
                                                               Span span) noexcept;

}  // namespace nex
