#include "support/diagnostic.hpp"

#include "support/source_map.hpp"

#include <expected>
#include <format>
#include <string>

namespace nex {

std::string DiagnosticCode::text() const { return std::format("NX{:04}", number_); }

std::expected<ResolvedSpan, SourceError> resolve(const SourceMap& map, Span span) noexcept {
    const auto path = map.path(span.file);
    if (!path) {
        return std::unexpected(path.error());
    }
    if (span.begin > span.end) {
        return std::unexpected(SourceError::out_of_range);
    }
    // The id is valid here, so locate fails only with out_of_range, for an offset past the text.
    // That checks the end against the text size without a second lookup of the text.
    const auto begin_position = map.locate(span.file, span.begin);
    if (!begin_position) {
        return std::unexpected(begin_position.error());
    }
    // A span with no length has one position.
    const auto end_position =
        span.begin == span.end ? begin_position : map.locate(span.file, span.end);
    if (!end_position) {
        return std::unexpected(end_position.error());
    }
    return ResolvedSpan{.path = *path,
                        .begin_offset = span.begin,
                        .end_offset = span.end,
                        .begin = *begin_position,
                        .end = *end_position};
}

}  // namespace nex
