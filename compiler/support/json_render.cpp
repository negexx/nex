#include "support/json_render.hpp"

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace nex {

namespace {

// U+FFFD REPLACEMENT CHARACTER, written for each ill-formed byte.
constexpr std::string_view kReplacement{"\xEF\xBF\xBD"};

// Appends one line: two spaces per depth, the text, a comma when one follows, and the LF.
void append_line(std::string& out, std::size_t depth, std::string_view text, bool comma = false) {
    out.append(2U * depth, ' ');
    out += text;
    if (comma) {
        out.push_back(',');
    }
    out.push_back('\n');
}

// Appends one well-formed code point, escaped where JSON needs it. A code point of more than one
// byte is written as it is, so a C1 control or a bidi control stays data.
void append_sequence(std::string& out, std::string_view sequence) {
    if (sequence.size() > 1U) {
        out += sequence;
        return;
    }
    const char byte = sequence.front();
    switch (byte) {
        case '"':
            out += R"(\")";
            return;
        case '\\':
            out += R"(\\)";
            return;
        case '\b':
            out += R"(\b)";
            return;
        case '\f':
            out += R"(\f)";
            return;
        case '\n':
            out += R"(\n)";
            return;
        case '\r':
            out += R"(\r)";
            return;
        case '\t':
            out += R"(\t)";
            return;
        default:
            break;
    }
    if (byte < 0x20 || byte == 0x7F) {
        out += std::format(R"(\u{:04x})", static_cast<std::uint32_t>(byte));
    } else {
        out.push_back(byte);
    }
}

// Appends text as a JSON string, with its quotes. An ill-formed byte is written as U+FFFD, one per
// byte, so the result is valid UTF-8 and valid JSON whatever the bytes are.
void append_string(std::string& out, std::string_view text) {
    out.push_back('"');
    std::size_t at = 0;
    while (at < text.size()) {
        const std::optional<std::size_t> size = utf8_sequence_size(text, at);
        if (size) {
            append_sequence(out, text.substr(at, *size));
            at += *size;
        } else {
            out += kReplacement;
            at += 1U;
        }
    }
    out.push_back('"');
}

// The text of a member, "key": value, where the value is a string or null. The caller adds the
// comma.
[[nodiscard]] std::string member(std::string_view key, std::optional<std::string_view> value) {
    std::string text = std::format(R"("{}": )", key);
    if (value) {
        append_string(text, *value);
    } else {
        text += "null";
    }
    return text;
}

// The text of a position object on one line: "key": { "offset": n, "line": n, "column": n }.
[[nodiscard]] std::string position_member(std::string_view key, std::uint32_t offset,
                                          LineColumn at) {
    return std::format(R"("{}": {{ "offset": {}, "line": {}, "column": {} }})", key, offset,
                       at.line, at.column);
}

// What a location prints: its path, and its range when it has one. A span that does not resolve
// has neither.
struct Place {
    std::optional<std::string_view> path;
    std::optional<ResolvedSpan> range;
};

[[nodiscard]] Place place_of_span(const SourceMap& map, Span span) noexcept {
    const std::expected<ResolvedSpan, SourceError> resolved = resolve(map, span);
    if (!resolved) {
        return Place{};
    }
    return Place{.path = resolved->path, .range = *resolved};
}

[[nodiscard]] Place place_of(const SourceMap& map, const Location& location) {
    return std::visit(
        [&map](const auto& target) -> Place {
            if constexpr (std::same_as<std::remove_cvref_t<decltype(target)>, Span>) {
                return place_of_span(map, target);
            } else {
                return Place{.path = target.path, .range = std::nullopt};
            }
        },
        location);
}

// Appends a "location" member at depth: its path, then its range or null. The closing brace takes
// the comma when comma is set.
void append_location(std::string& out, std::size_t depth, const Place& place, bool comma) {
    append_line(out, depth, R"("location": {)");
    append_line(out, depth + 1, member("path", place.path), true);
    if (place.range) {
        const ResolvedSpan& range = *place.range;
        append_line(out, depth + 1, R"("range": {)");
        append_line(out, depth + 2, position_member("start", range.begin_offset, range.begin),
                    true);
        append_line(out, depth + 2, position_member("end", range.end_offset, range.end));
        append_line(out, depth + 1, "}");
    } else {
        append_line(out, depth + 1, member("range", std::nullopt));
    }
    append_line(out, depth, "}", comma);
}

// Appends one related entry at depth: an object with its message and its location.
void append_related_entry(std::string& out, const SourceMap& map, const RelatedLocation& related,
                          std::size_t depth, bool comma) {
    append_line(out, depth, "{");
    append_line(out, depth + 1, member("message", related.message), true);
    append_location(out, depth + 1, place_of_span(map, related.span), false);
    append_line(out, depth, "}", comma);
}

// Appends the related member at depth. An empty list is written "[]". Help always follows it, so
// the member always has a comma.
void append_related(std::string& out, const SourceMap& map,
                    std::span<const RelatedLocation> related, std::size_t depth) {
    if (related.empty()) {
        append_line(out, depth, R"("related": [])", true);
        return;
    }
    append_line(out, depth, R"("related": [)");
    for (const RelatedLocation& entry : related.first(related.size() - 1U)) {
        append_related_entry(out, map, entry, depth + 1, true);
    }
    append_related_entry(out, map, related.back(), depth + 1, false);
    append_line(out, depth, "]", true);
}

// Appends one diagnostic at depth: an object with its members in the order of the schema.
void append_diagnostic(std::string& out, const SourceMap& map, const Diagnostic& diagnostic,
                       std::size_t depth, bool comma) {
    append_line(out, depth, "{");
    append_line(out, depth + 1, member("code", diagnostic.code.text()), true);
    append_line(out, depth + 1, member("severity", to_string(diagnostic.severity)), true);
    append_line(out, depth + 1, member("message", diagnostic.message), true);
    append_location(out, depth + 1, place_of(map, diagnostic.primary), true);
    append_related(out, map, diagnostic.related, depth + 1);
    append_line(out, depth + 1, member("help", diagnostic.help));
    append_line(out, depth, "}", comma);
}

}  // namespace

std::string render_json(const SourceMap& map, std::span<const Diagnostic> diagnostics) {
    std::string out;
    append_line(out, 0, "{");
    append_line(out, 1, R"("schema_version": 1)", true);
    if (diagnostics.empty()) {
        append_line(out, 1, R"("diagnostics": [])");
    } else {
        append_line(out, 1, R"("diagnostics": [)");
        for (const Diagnostic& diagnostic : diagnostics.first(diagnostics.size() - 1U)) {
            append_diagnostic(out, map, diagnostic, 2, true);
        }
        append_diagnostic(out, map, diagnostics.back(), 2, false);
        append_line(out, 1, "]");
    }
    append_line(out, 0, "}");
    return out;
}

}  // namespace nex
