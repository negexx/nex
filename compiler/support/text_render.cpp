#include "support/text_render.hpp"

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex {

namespace {

// Marks the cells that a window leaves out: three ASCII dots, one column each.
constexpr std::string_view kDots{"..."};

// A window of a long line shows the cells from kContextCells before the span's first cell, and
// kWindowCells cells in all.
constexpr std::size_t kContextCells = 80;
constexpr std::size_t kWindowCells = 240;

// A cell is at most four bytes. So this many bytes before a span's begin hold the kContextCells
// cells before its cell, even after a cut inside a character drops up to three bytes and the
// span's own cell takes up to three more. The bytes after it hold the kWindowCells cells of a
// window the same way.
constexpr std::size_t kMaxCellBytes = 4;
constexpr std::size_t kBytesBefore = (kContextCells + 2U) * kMaxCellBytes;
constexpr std::size_t kBytesAfter = (kWindowCells + 2U) * kMaxCellBytes;

// What looking up a span gives: its resolution, or the reason it has none.
using Resolution = std::expected<ResolvedSpan, SourceError>;

// The code points that are controls or that can hide or reorder the text around them.
constexpr std::uint32_t kTab = 0x09U;
constexpr std::uint32_t kFirstPrintableAscii = 0x20U;
constexpr std::uint32_t kDelete = 0x7FU;
constexpr std::uint32_t kLastC1Control = 0x9FU;
constexpr std::uint32_t kArabicLetterMark = 0x061CU;
constexpr std::uint32_t kLeftToRightMark = 0x200EU;
constexpr std::uint32_t kRightToLeftMark = 0x200FU;
constexpr std::uint32_t kLineSeparator = 0x2028U;
constexpr std::uint32_t kRightToLeftOverride = 0x202EU;
constexpr std::uint32_t kLeftToRightIsolate = 0x2066U;
constexpr std::uint32_t kPopDirectionalIsolate = 0x2069U;

// A code point that can hide or reorder the text around it when it is shown: the Arabic letter
// mark, the directional marks, the line and paragraph separators, the embeddings and overrides, and
// the isolates.
[[nodiscard]] constexpr bool is_bidi_control(std::uint32_t value) noexcept {
    return value == kArabicLetterMark || value == kLeftToRightMark || value == kRightToLeftMark ||
           (value >= kLineSeparator && value <= kRightToLeftOverride) ||
           (value >= kLeftToRightIsolate && value <= kPopDirectionalIsolate);
}

// A C0 control, DEL or a C1 control (U+0080 to U+009F).
[[nodiscard]] constexpr bool is_control(std::uint32_t value) noexcept {
    return value < kFirstPrintableAscii || (value >= kDelete && value <= kLastC1Control);
}

// True when the code point value is shown as U+FFFD, so the output cannot carry it to a terminal:
// a control and a bidi control. A tab stays a tab only where keep_tab is set.
[[nodiscard]] constexpr bool is_replaced(std::uint32_t value, bool keep_tab) noexcept {
    if (value == kTab && keep_tab) {
        return false;
    }
    return is_control(value) || is_bidi_control(value);
}

// Appends the cell that starts at text[at], which is before the end of text, as it is shown: its
// own bytes, or U+FFFD for a control, a bidi control or an ill-formed byte. Returns the cell's size
// in bytes.
[[nodiscard]] std::size_t append_cell(std::string& out, std::string_view text, std::size_t at,
                                      bool keep_tab) {
    const std::optional<std::size_t> size = utf8_sequence_size(text, at);
    if (!size) {
        out += kReplacementCharacter;
        return 1U;
    }
    const std::string_view cell = text.substr(at, *size);
    if (is_replaced(code_point_value(cell), keep_tab)) {
        out += kReplacementCharacter;
    } else {
        out += cell;
    }
    return *size;
}

// Appends the text of a message, help or path as it is printed: each cell is shown as itself,
// except a control, a bidi control or an ill-formed byte, which is U+FFFD. A tab is not kept, so a
// line feed in the text stays on one line.
void append_sanitised(std::string& out, std::string_view text) {
    std::size_t at = 0;
    while (at < text.size()) {
        at += append_cell(out, text, at, false);
    }
}

// The number of decimal digits of number, and at least one.
[[nodiscard]] constexpr std::size_t digit_count(std::uint64_t number) noexcept {
    std::size_t digits = 1;
    for (std::uint64_t rest = number; rest >= 10U; rest /= 10U) {
        ++digits;
    }
    return digits;
}

// The line a span's begin is on, as a byte range of the file's text: its first byte, and the end of
// its text, which is before the LF and before a CR that comes right before that LF.
struct LineBounds {
    std::size_t start{};
    std::size_t end{};
};

// Clip around begin before searching for terminators. Leave enough whole cells to fill
// the window, even if a cut splits a scalar. Only the actual file start can have a BOM.
// Requires begin <= text.size().
[[nodiscard]] constexpr LineBounds bounded_line(std::string_view text, std::size_t begin) noexcept {
    const std::size_t cut = begin - std::min(begin, kBytesBefore);
    const std::size_t lf_before = text.substr(cut, begin - cut).rfind('\n');
    std::size_t start = cut;
    if (lf_before != std::string_view::npos) {
        start = cut + lf_before + 1U;
    } else if (cut == 0U) {
        start = text.starts_with(kByteOrderMark) ? kByteOrderMark.size() : 0U;
    } else {
        // The cut may be inside a character. A byte that is not a continuation byte starts a cell,
        // and so does the fourth byte of a run of them, because a sequence has three continuation
        // bytes at most. So at most three bytes are dropped.
        for (std::size_t dropped = 0;
             dropped < kMaxCellBytes - 1U && is_continuation_byte(text[start]); ++dropped) {
            ++start;
        }
    }
    const std::size_t reach = std::min(text.size(), begin + kBytesAfter);
    const std::size_t lf_after = text.substr(begin, reach - begin).find('\n');
    std::size_t end = reach;
    if (lf_after != std::string_view::npos) {
        end = begin + lf_after;
        if (end > start && text[end - 1U] == '\r') {
            --end;
        }
    }
    return LineBounds{.start = start, .end = end};
}

// The line number of a resolved span, or 1 for one that did not resolve.
[[nodiscard]] constexpr std::uint64_t line_of(const Resolution& resolution) noexcept {
    return resolution ? resolution->begin.line : 1U;
}

// Ends the line that is being appended: trailing spaces and tabs are dropped, so no line ends in
// whitespace, and an LF is added. The text before the line ends in an LF, so this never reaches
// into it.
void end_line(std::string& out) {
    while (out.ends_with(' ') || out.ends_with('\t')) {
        out.pop_back();
    }
    out.push_back('\n');
}

// Carets mark every cell intersecting the span, with one caret even at an empty range.
// The padding repeats source tabs so the terminal applies the same tab stops.
void append_snippet(std::string& out, std::string_view text, const ResolvedSpan& span,
                    std::size_t width) {
    const std::size_t begin = span.begin_offset;
    const std::size_t end = span.end_offset;
    const auto [line_start, line_end] = bounded_line(text, begin);
    // Cells are read from line, so that none reaches past the end of the line.
    const std::string_view line = text.substr(0, line_end);

    // Walk the cells before the one that holds begin. first trails the walk by kContextCells
    // cells: it is the first cell of the window.
    std::size_t cells_before = 0;
    std::size_t first = line_start;
    std::size_t at = line_start;
    while (at < line_end) {
        const std::size_t size = cell_size(line.substr(at));
        if (at + size > begin) {
            break;
        }
        at += size;
        if (++cells_before > kContextCells) {
            first += cell_size(line.substr(first));
        }
    }
    const std::size_t begin_cell = at;
    const bool dots_before = span.begin.column > kContextCells + 1U;

    std::format_to(std::back_inserter(out), "{:>{}} | ", span.begin.line, width);
    if (dots_before) {
        out += kDots;
    }
    std::size_t carets = 0;
    std::size_t shown = 0;
    std::size_t cell = first;
    while (shown < kWindowCells && cell < line_end) {
        const std::size_t size = append_cell(out, line, cell, true);
        if (cell < end && cell + size > begin) {
            ++carets;
        }
        cell += size;
        ++shown;
    }
    if (cell < line_end) {
        out += kDots;
    }
    end_line(out);

    out.append(width + 1U, ' ');
    out += "| ";
    if (dots_before) {
        out.append(kDots.size(), ' ');
    }
    for (std::size_t padded = first; padded < begin_cell;
         padded += cell_size(line.substr(padded))) {
        out.push_back(line[padded] == '\t' ? '\t' : ' ');
    }
    out.append(std::max(carets, std::size_t{1U}), '^');
    end_line(out);
}

// Appends the arrow line of a span that cannot be shown, with the reason.
void append_unavailable(std::string& out, SourceError error, std::size_t width) {
    out.append(width, ' ');
    out += "--> (location unavailable: ";
    out += to_string(error);
    out.push_back(')');
    end_line(out);
}

// Appends the arrow line of a path with no span.
void append_path(std::string& out, std::string_view path, std::size_t width) {
    out.append(width, ' ');
    out += "--> ";
    append_sanitised(out, path);
    end_line(out);
}

// Appends the lines of a span: the arrow line, the gutter, and the code and caret lines. A span
// that did not resolve gets only an arrow line that says why.
void append_span(std::string& out, const SourceMap& map, Span span, const Resolution& resolution,
                 std::size_t width) {
    if (!resolution) {
        append_unavailable(out, resolution.error(), width);
        return;
    }
    const auto text = map.text(span.file);
    if (!text) {
        append_unavailable(out, text.error(), width);
        return;
    }
    out.append(width, ' ');
    out += "--> ";
    append_sanitised(out, resolution->path);
    std::format_to(std::back_inserter(out), ":{}:{}", resolution->begin.line,
                   resolution->begin.column);
    end_line(out);
    out.append(width + 1U, ' ');
    out.push_back('|');
    end_line(out);
    append_snippet(out, *text, *resolution, width);
}

// Appends one diagnostic: the headline and location of the primary, then of each related span as a
// note, then the help line. The line numbers share a width, so every span is resolved first.
void append_diagnostic(std::string& out, const SourceMap& map, const Diagnostic& diagnostic) {
    const auto* primary_span = std::get_if<Span>(&diagnostic.primary);
    const std::optional<Resolution> primary =
        primary_span != nullptr ? std::optional<Resolution>{resolve(map, *primary_span)}
                                : std::nullopt;
    const std::vector<Resolution> related =
        diagnostic.related | std::views::transform([&map](const RelatedLocation& location) {
            return resolve(map, location.span);
        }) |
        std::ranges::to<std::vector>();

    std::uint64_t widest = primary ? line_of(*primary) : 1U;
    for (const Resolution& resolution : related) {
        widest = std::max(widest, line_of(resolution));
    }
    const std::size_t width = digit_count(widest);

    std::format_to(std::back_inserter(out), "{}[{}]: ", to_string(diagnostic.severity),
                   diagnostic.code.text());
    append_sanitised(out, diagnostic.message);
    end_line(out);
    if (primary) {
        append_span(out, map, std::get<Span>(diagnostic.primary), *primary, width);
    } else {
        append_path(out, std::get<PathOnly>(diagnostic.primary).path, width);
    }
    for (const auto& [location, resolution] : std::views::zip(diagnostic.related, related)) {
        out += "note: ";
        append_sanitised(out, location.message);
        end_line(out);
        append_span(out, map, location.span, resolution, width);
    }
    if (diagnostic.help) {
        out.append(width + 1U, ' ');
        out += "= help: ";
        append_sanitised(out, *diagnostic.help);
        end_line(out);
    }
}

}  // namespace

std::string render_text(const SourceMap& map, std::span<const Diagnostic> diagnostics) {
    std::string out;
    for (const Diagnostic& diagnostic : diagnostics) {
        if (!out.empty()) {
            out.push_back('\n');
        }
        append_diagnostic(out, map, diagnostic);
    }
    return out;
}

}  // namespace nex
