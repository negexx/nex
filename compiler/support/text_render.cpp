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
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace nex {

namespace {

// U+FFFD REPLACEMENT CHARACTER, shown for each character that is not shown as itself.
constexpr std::string_view kReplacement{"\xEF\xBF\xBD"};

// Marks the cells that a window leaves out: three ASCII dots, one column each.
constexpr std::string_view kDots{"..."};

// A window of a long line shows the cells from kContextCells before the span's first cell, and
// kWindowCells cells in all.
constexpr std::size_t kContextCells = 80;
constexpr std::size_t kWindowCells = 240;

// How a cell is shown: as its own bytes, as a tab, or as one U+FFFD.
enum class Shown { text, tab, replacement };

// One cell of a line, as byte offsets within that line. It holds no text: the text it shows comes
// from the line's bytes, or from kReplacement, or is a tab.
struct Cell {
    std::size_t start{};
    std::size_t stop{};
    Shown shown{};
};

// A span ready to print: its resolution, the source line it begins on (after a byte order mark on
// line 1), and its begin and end as offsets from the start of that line.
struct Snippet {
    ResolvedSpan resolved{};
    std::string_view line;
    std::size_t begin{};
    std::size_t end{};
};

// What the arrow line of a location shows: a path, a snippet, or the reason there is no snippet.
using Where = std::variant<PathOnly, Snippet, SourceError>;

// One block of a diagnostic: its headline, then its location.
struct Block {
    std::string headline;
    Where where;
};

// The part of a line that a snippet shows: count cells from the byte first_offset. dots_before and
// dots_after say whether cells are left out before the first one or after the last one.
struct Window {
    std::size_t first_offset{};
    std::size_t count{};
    bool dots_before{};
    bool dots_after{};
};

// A code point that can hide or reorder the text around it when it is shown: the Arabic letter
// mark, the directional marks, the line and paragraph separators, the embeddings and overrides, and
// the isolates.
[[nodiscard]] constexpr bool is_bidi_control(std::uint32_t value) noexcept {
    return value == 0x061CU || value == 0x200EU || value == 0x200FU ||
           (value >= 0x2028U && value <= 0x202EU) || (value >= 0x2066U && value <= 0x2069U);
}

// How the code point value is shown. A tab stays a tab only where keep_tab is set. A C0 control,
// DEL, a C1 control (U+0080 to U+009F) and a bidi control are shown as U+FFFD, so the output cannot
// carry them to a terminal.
[[nodiscard]] constexpr Shown shown_kind(std::uint32_t value, bool keep_tab) noexcept {
    if (value == 0x09U) {
        return keep_tab ? Shown::tab : Shown::replacement;
    }
    const bool control = value < 0x20U || (value >= 0x7FU && value <= 0x9FU);
    return control || is_bidi_control(value) ? Shown::replacement : Shown::text;
}

// The cell that starts at text[at], which is before the end of text. An ill-formed byte is a cell
// of its own and is shown as U+FFFD.
[[nodiscard]] constexpr Cell cell_at(std::string_view text, std::size_t at,
                                     bool keep_tab) noexcept {
    const std::optional<std::size_t> size = utf8_sequence_size(text, at);
    if (!size) {
        return Cell{.start = at, .stop = at + 1U, .shown = Shown::replacement};
    }
    return Cell{.start = at,
                .stop = at + *size,
                .shown = shown_kind(code_point_value(text.substr(at, *size)), keep_tab)};
}

// Appends the text that one cell shows: its own bytes, a tab, or U+FFFD.
void append_cell(std::string& out, std::string_view text, const Cell& cell) {
    switch (cell.shown) {
        case Shown::text:
            out.append(text.substr(cell.start, cell.stop - cell.start));
            break;
        case Shown::tab:
            out.push_back('\t');
            break;
        case Shown::replacement:
            out.append(kReplacement);
            break;
    }
}

// The text of a message, help or path as it is printed: each cell is shown as itself, except a
// control, a bidi control or an ill-formed byte, which is U+FFFD. A tab is not kept, so a line feed
// in the text stays on one line.
[[nodiscard]] std::string sanitised(std::string_view text) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const Cell cell = cell_at(text, at, false);
        append_cell(out, text, cell);
        at = cell.stop;
    }
    return out;
}

// The number of decimal digits of number, and at least one.
[[nodiscard]] constexpr std::size_t digit_count(std::uint64_t number) noexcept {
    std::size_t digits = 1;
    for (std::uint64_t rest = number; rest >= 10U; rest /= 10U) {
        ++digits;
    }
    return digits;
}

// Offset of the first byte of the line that holds offset. An LF ends its line, so the byte after
// the last LF before offset starts the line.
[[nodiscard]] constexpr std::size_t line_start_of(std::string_view text,
                                                  std::size_t offset) noexcept {
    const std::size_t lf = text.substr(0, offset).rfind('\n');
    return lf == std::string_view::npos ? 0U : lf + 1U;
}

// Offset of a span's bound from base, the first byte the line shows. A bound before base, which is
// a byte order mark on line 1, is 0.
[[nodiscard]] constexpr std::size_t offset_from(std::size_t offset, std::size_t base) noexcept {
    return offset > base ? offset - base : 0U;
}

// Looks up a span for display: its resolution, and its line. A byte order mark at the start of line
// 1 is not shown.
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
    const std::size_t base = line_start_of(*text, resolved->begin_offset) + skip;
    return Snippet{.resolved = *resolved,
                   .line = line->substr(skip),
                   .begin = offset_from(resolved->begin_offset, base),
                   .end = offset_from(resolved->end_offset, base)};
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
                                diagnostic.code.text(), sanitised(diagnostic.message)),
        .where = lookup_location(map, diagnostic.primary),
    });
    for (const RelatedLocation& related : diagnostic.related) {
        blocks.push_back(Block{.headline = std::format("note: {}", sanitised(related.message)),
                               .where = lookup_span(map, related.span)});
    }
    return blocks;
}

// The digits of the widest line number that the blocks print. A block prints its line only when its
// span resolved, so when none does the width is one.
[[nodiscard]] constexpr std::size_t number_width(std::span<const Block> blocks) noexcept {
    std::uint64_t widest = 1U;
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

// The window of a line that shows a span beginning at begin. It starts kContextCells cells before
// the span's first cell, or at the first cell, and it holds kWindowCells cells or the rest of the
// line. Counting cells allocates nothing.
[[nodiscard]] constexpr Window window_of(std::string_view line, std::size_t begin) noexcept {
    const std::size_t total = cell_index_of(line, line.size());
    const std::size_t span_cell = cell_index_of(line, begin);
    const std::size_t first = span_cell > kContextCells ? span_cell - kContextCells : 0U;
    const std::size_t last = std::min(total, first + kWindowCells);
    return Window{
        .first_offset = cell_offset(line, first),
        .count = last - first,
        .dots_before = first > 0U,
        .dots_after = last < total,
    };
}

// The cells of a window: up to count cells of text, from byte offset first_offset.
[[nodiscard]] std::vector<Cell> window_cells(std::string_view text, const Window& window,
                                             bool keep_tab) {
    std::vector<Cell> cells;
    cells.reserve(window.count);
    std::size_t at = window.first_offset;
    for (std::size_t index = 0; index < window.count && at < text.size(); ++index) {
        const Cell cell = cell_at(text, at, keep_tab);
        cells.push_back(cell);
        at = cell.stop;
    }
    return cells;
}

// The padding before the carets: three columns for the dots when the window starts after the
// line's first cell, then one character per window cell that ends at or before begin. A tab is
// kept as a tab, so the carets stay under their cells whatever the tab stops are.
[[nodiscard]] std::string padding_before(std::span<const Cell> cells, const Window& window,
                                         std::size_t begin) {
    std::string padding = window.dots_before ? std::string(kDots.size(), ' ') : std::string();
    for (const Cell& cell : cells) {
        if (cell.stop <= begin) {
            padding.push_back(cell.shown == Shown::tab ? '\t' : ' ');
        }
    }
    return padding;
}

// One caret per window cell that the span [begin, end) covers, and at least one. A zero-length
// span, or one at the end of the line, still gets a caret. A span that goes past the window gets
// carets only up to the window's end.
[[nodiscard]] constexpr std::size_t caret_count(std::span<const Cell> cells, std::size_t begin,
                                                std::size_t end) noexcept {
    const auto covered = std::ranges::count_if(
        cells, [begin, end](const Cell& cell) { return cell.start < end && cell.stop > begin; });
    return std::max(static_cast<std::size_t>(covered), std::size_t{1U});
}

// Appends the code line, which shows the window of the span's line, and its caret line.
void append_code_and_carets(std::string& out, const Snippet& snippet, const Window& window,
                            std::span<const Cell> cells, std::size_t width) {
    std::string code = window.dots_before ? std::string(kDots) : std::string();
    for (const Cell& cell : cells) {
        append_cell(code, snippet.line, cell);
    }
    if (window.dots_after) {
        code += kDots;
    }
    append_line(out, std::format("{:>{}} | {}", snippet.resolved.begin.line, width, code));
    const std::string carets(caret_count(cells, snippet.begin, snippet.end), '^');
    append_line(out, std::format("{}| {}{}", pad(width + 1U),
                                 padding_before(cells, window, snippet.begin), carets));
}

// Appends the arrow line, the gutter, and the code and caret lines of a resolved span.
void append_snippet(std::string& out, const Snippet& snippet, std::size_t width) {
    const ResolvedSpan& span = snippet.resolved;
    append_line(out, std::format("{}--> {}:{}:{}", pad(width), sanitised(span.path),
                                 span.begin.line, span.begin.column));
    append_line(out, pad(width + 1U) + "|");
    const Window window = window_of(snippet.line, snippet.begin);
    const std::vector<Cell> cells = window_cells(snippet.line, window, true);
    append_code_and_carets(out, snippet, window, cells, width);
}

// Appends the arrow line of a location, and its snippet when it has one.
void append_location(std::string& out, const Where& where, std::size_t width) {
    if (const auto* path = std::get_if<PathOnly>(&where)) {
        append_line(out, std::format("{}--> {}", pad(width), sanitised(path->path)));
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
        append_line(out, std::format("{}= help: {}", pad(width + 1U), sanitised(*diagnostic.help)));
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
