#include "support/text_render.hpp"

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace nex {

namespace {

// U+FFFD REPLACEMENT CHARACTER, shown for a control character or an ill-formed byte.
constexpr std::string_view kReplacement{"\xEF\xBF\xBD"};

// One displayed code point of a source line. start and stop are its file offsets, stop after its
// last byte. shown is the text printed for it.
struct Cell {
    std::size_t start{};
    std::size_t stop{};
    std::string shown;
    bool is_tab{};
};

// A span ready to print: its resolution, and the cells of the line where it begins.
struct Snippet {
    ResolvedSpan resolved{};
    std::vector<Cell> cells;
};

// What the arrow line of a location shows: a path, a snippet, or the reason there is no snippet.
using Where = std::variant<PathOnly, Snippet, SourceError>;

// One block of a diagnostic: its headline, then its location.
struct Block {
    std::string headline;
    Where where;
};

// A control character that must not reach a terminal: C0 controls other than tab, and DEL.
[[nodiscard]] constexpr bool is_control_byte(char byte) noexcept {
    const auto value = static_cast<std::uint8_t>(byte);
    return (value < 0x20U && byte != '\t') || value == 0x7FU;
}

// A control character that must not reach a terminal: a C0 control other than tab, DEL, or a C1
// control (U+0080 to U+009F, bytes C2 80 to C2 9F), because some terminals read U+009B as CSI.
[[nodiscard]] constexpr bool is_control_code_point(std::string_view code_point) noexcept {
    if (code_point.size() == 1U) {
        return is_control_byte(code_point.front());
    }
    if (code_point.size() == 2U && static_cast<std::uint8_t>(code_point[0]) == 0xC2U) {
        const auto second = static_cast<std::uint8_t>(code_point[1]);
        return second >= 0x80U && second <= 0x9FU;
    }
    return false;
}

// The number of decimal digits of number, and at least one.
[[nodiscard]] constexpr std::size_t digit_count(std::uint32_t number) noexcept {
    std::size_t digits = 1;
    for (std::uint32_t rest = number; rest >= 10U; rest /= 10U) {
        ++digits;
    }
    return digits;
}

// Offset of the first byte of the line that holds offset. An LF ends its line, so the byte after
// the last LF before offset starts the line.
[[nodiscard]] std::size_t line_start_of(std::string_view text, std::size_t offset) noexcept {
    const std::size_t lf = text.substr(0, offset).rfind('\n');
    return lf == std::string_view::npos ? 0U : lf + 1U;
}

// The cell of one well-formed code point at file offset start. A tab stays a tab, and a control
// character (C0, DEL or C1) shows as U+FFFD.
[[nodiscard]] Cell code_point_cell(std::string_view code_point, std::size_t start) {
    const std::size_t stop = start + code_point.size();
    if (code_point == "\t") {
        return Cell{.start = start, .stop = stop, .shown = "\t", .is_tab = true};
    }
    const bool printable = !is_control_code_point(code_point);
    return Cell{.start = start,
                .stop = stop,
                .shown = std::string(printable ? code_point : kReplacement),
                .is_tab = false};
}

// The cell of one ill-formed byte at file offset start, shown as U+FFFD.
[[nodiscard]] Cell replacement_cell(std::size_t start) {
    return Cell{
        .start = start, .stop = start + 1U, .shown = std::string(kReplacement), .is_tab = false};
}

// Appends one cell per code point of run, which is well-formed and starts at file offset base. A
// code point is a lead byte and the continuation bytes after it.
void append_code_points(std::vector<Cell>& cells, std::string_view run, std::size_t base) {
    std::size_t at = 0;
    while (at < run.size()) {
        std::size_t stop = at + 1U;
        while (stop < run.size() && is_continuation_byte(run[stop])) {
            ++stop;
        }
        cells.push_back(code_point_cell(run.substr(at, stop - at), base + at));
        at = stop;
    }
}

// The cells of a line's bytes, which start at file offset base. first_invalid_utf8 finds each
// ill-formed byte in turn, and each one becomes one U+FFFD.
[[nodiscard]] std::vector<Cell> display_cells(std::string_view bytes, std::size_t base) {
    std::vector<Cell> cells;
    std::size_t at = 0;
    while (at < bytes.size()) {
        const std::string_view rest = bytes.substr(at);
        const std::size_t well_formed = first_invalid_utf8(rest).value_or(rest.size());
        append_code_points(cells, rest.substr(0, well_formed), base + at);
        at += well_formed;
        if (at < bytes.size()) {
            cells.push_back(replacement_cell(base + at));
            ++at;
        }
    }
    return cells;
}

// Looks up a span for display: its resolution, and the cells of the line where it begins. A byte
// order mark at the start of line 1 is not shown.
[[nodiscard]] std::expected<Snippet, SourceError> make_snippet(const SourceMap& map, Span span) {
    const auto resolved = resolve(map, span);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const auto text = map.text(span.file);
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto line = map.line_text(span.file, resolved->begin.line);
    if (!line) {
        return std::unexpected(line.error());
    }
    const bool skip_mark = resolved->begin.line == 1 && line->starts_with(kByteOrderMark);
    const std::size_t skip = skip_mark ? kByteOrderMark.size() : 0U;
    const std::size_t line_start = line_start_of(*text, resolved->begin_offset);
    return Snippet{.resolved = *resolved,
                   .cells = display_cells(line->substr(skip), line_start + skip)};
}

[[nodiscard]] Where lookup_span(const SourceMap& map, Span span) {
    const auto snippet = make_snippet(map, span);
    if (!snippet) {
        return snippet.error();
    }
    return *snippet;
}

[[nodiscard]] Where lookup_location(const SourceMap& map, const Location& location) {
    return std::visit(
        [&map](const auto& target) -> Where {
            if constexpr (std::same_as<std::remove_cvref_t<decltype(target)>, Span>) {
                return lookup_span(map, target);
            } else {
                return target;
            }
        },
        location);
}

[[nodiscard]] std::vector<Block> lookup_blocks(const SourceMap& map, const Diagnostic& diagnostic) {
    std::vector<Block> blocks;
    blocks.push_back(Block{
        .headline = std::format("{}[{}]: {}", to_string(diagnostic.severity),
                                diagnostic.code.text(), diagnostic.message),
        .where = lookup_location(map, diagnostic.primary),
    });
    for (const RelatedLocation& related : diagnostic.related) {
        blocks.push_back(Block{.headline = std::format("note: {}", related.message),
                               .where = lookup_span(map, related.span)});
    }
    return blocks;
}

// The digits of the widest line number that the blocks print. A block prints its line only when its
// span resolved, so when none does the width is one.
[[nodiscard]] std::size_t number_width(const std::vector<Block>& blocks) noexcept {
    std::uint32_t widest = 1U;
    for (const Block& block : blocks) {
        if (const auto* snippet = std::get_if<Snippet>(&block.where)) {
            widest = std::max(widest, snippet->resolved.begin.line);
        }
    }
    return digit_count(widest);
}

[[nodiscard]] std::string pad(std::size_t count) { return std::format("{:{}}", "", count); }

// Appends a line and its LF. Trailing spaces and tabs are dropped, so no line ends in whitespace.
void append_line(std::string& out, std::string_view line) {
    const std::size_t last = line.find_last_not_of(" \t");
    const std::size_t kept = last == std::string_view::npos ? 0U : last + 1U;
    out.append(line.substr(0, kept));
    out.push_back('\n');
}

[[nodiscard]] std::string shown_text(const std::vector<Cell>& cells) {
    std::string text;
    for (const Cell& cell : cells) {
        text += cell.shown;
    }
    return text;
}

// The padding before a span: one character per cell that ends at or before begin. A tab is kept as
// a tab, so the carets stay under their code points whatever the tab stops are.
[[nodiscard]] std::string padding_before(const std::vector<Cell>& cells, std::size_t begin) {
    std::string padding;
    for (const Cell& cell : cells) {
        if (cell.stop <= begin) {
            padding.push_back(cell.is_tab ? '\t' : ' ');
        }
    }
    return padding;
}

// One caret per cell that the span [begin, end) covers on this line, and at least one. A
// zero-length span, or one at the end of the line, still gets a caret. A span that goes past the
// line gets carets only up to its end.
[[nodiscard]] std::size_t caret_count(const std::vector<Cell>& cells, std::size_t begin,
                                      std::size_t end) {
    const auto covered = std::ranges::count_if(
        cells, [begin, end](const Cell& cell) { return cell.start < end && cell.stop > begin; });
    return std::max(static_cast<std::size_t>(covered), std::size_t{1U});
}

// Appends the code line, which shows the first line of the span, and its caret line.
void append_code_and_carets(std::string& out, const Snippet& snippet, std::size_t width) {
    const ResolvedSpan& span = snippet.resolved;
    append_line(out, std::format("{:>{}} | {}", span.begin.line, width, shown_text(snippet.cells)));
    const std::string carets(caret_count(snippet.cells, span.begin_offset, span.end_offset), '^');
    append_line(out, std::format("{}| {}{}", pad(width + 1U),
                                 padding_before(snippet.cells, span.begin_offset), carets));
}

// Appends the arrow line, the gutter, and the code and caret lines of a resolved span.
void append_snippet(std::string& out, const Snippet& snippet, std::size_t width) {
    const ResolvedSpan& span = snippet.resolved;
    append_line(out, std::format("{}--> {}:{}:{}", pad(width), span.path, span.begin.line,
                                 span.begin.column));
    append_line(out, pad(width + 1U) + "|");
    append_code_and_carets(out, snippet, width);
}

// Appends the arrow line of a location, and its snippet when it has one.
void append_location(std::string& out, const Where& where, std::size_t width) {
    if (const auto* path = std::get_if<PathOnly>(&where)) {
        append_line(out, std::format("{}--> {}", pad(width), path->path));
    } else if (const auto* snippet = std::get_if<Snippet>(&where)) {
        append_snippet(out, *snippet, width);
    } else if (const auto* error = std::get_if<SourceError>(&where)) {
        append_line(out,
                    std::format("{}--> (location unavailable: {})", pad(width), to_string(*error)));
    }
}

// Renders one diagnostic: each block in order, then the help line.
[[nodiscard]] std::string render_one(const SourceMap& map, const Diagnostic& diagnostic) {
    const std::vector<Block> blocks = lookup_blocks(map, diagnostic);
    const std::size_t width = number_width(blocks);
    std::string out;
    for (const Block& block : blocks) {
        append_line(out, block.headline);
        append_location(out, block.where, width);
    }
    if (diagnostic.help) {
        append_line(out, std::format("{}= help: {}", pad(width + 1U), *diagnostic.help));
    }
    return out;
}

}  // namespace

std::string render_text(const SourceMap& map, std::span<const Diagnostic> diagnostics) {
    std::string out;
    bool first = true;
    for (const Diagnostic& diagnostic : diagnostics) {
        if (!first) {
            out.push_back('\n');
        }
        out += render_one(map, diagnostic);
        first = false;
    }
    return out;
}

}  // namespace nex
