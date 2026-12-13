#include "support/source_map.hpp"

#include "support/utf8.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex {

namespace {

// Offset of each line's first byte: 0, then the byte after every LF. A CR that is not followed by
// an LF does not end a line.
[[nodiscard]] std::vector<std::uint32_t> line_starts_of(std::string_view text) {
    std::vector<std::uint32_t> starts{0U};
    for (const auto [position, byte] : std::views::enumerate(text)) {
        if (byte == '\n') {
            starts.push_back(static_cast<std::uint32_t>(position + 1));
        }
    }
    return starts;
}

}  // namespace

SourceFile::SourceFile(Key /*key*/, std::string file_path, std::string file_text,
                       std::uint32_t file_revision)
    : path_{std::move(file_path)}, text_{std::move(file_text)}, revision_{file_revision},
      line_starts_{line_starts_of(text_)} {}

std::size_t SourceFile::content_end(std::size_t index) const noexcept {
    if (index + 1U >= line_starts_.size()) {
        return text_.size();
    }
    // The LF that ends this line is the byte before the next line's start.
    std::size_t end = line_starts_[index + 1U] - 1U;
    if (end > line_starts_[index] && text_[end - 1U] == '\r') {
        --end;
    }
    return end;
}

std::expected<std::string_view, SourceError>
SourceFile::line_text(std::uint64_t line) const noexcept {
    if (line == 0 || line > line_starts_.size()) {
        return std::unexpected(SourceError::out_of_range);
    }
    const auto index = static_cast<std::size_t>(line - 1U);
    const std::size_t start = line_starts_[index];
    return std::string_view{text_}.substr(start, content_end(index) - start);
}

std::expected<LineColumn, SourceError> SourceFile::locate(std::uint32_t offset) const noexcept {
    if (offset > text_.size()) {
        return std::unexpected(SourceError::out_of_range);
    }
    const std::string_view bytes{text_};

    // The line is the last one that starts at or before offset.
    const auto next_start = std::ranges::upper_bound(line_starts_, offset);
    const auto index = static_cast<std::size_t>(next_start - line_starts_.begin()) - 1U;

    // Columns on line 1 do not include a byte order mark at the start of the file.
    std::size_t lower = line_starts_[index];
    if (index == 0 && bytes.starts_with(kByteOrderMark)) {
        if (offset < kByteOrderMark.size()) {
            return LineColumn{.line = 1U, .column = 1U};
        }
        lower = kByteOrderMark.size();
    }

    // The cells of the line's text before offset. An offset past the text (on its terminator) has
    // every cell before it, so its column is the one after the last cell.
    const std::string_view content = bytes.substr(lower, content_end(index) - lower);
    const std::size_t cells = cell_index_of(content, offset - lower);
    return LineColumn{.line = static_cast<std::uint64_t>(index) + 1U,
                      .column = static_cast<std::uint64_t>(cells) + 1U};
}

std::expected<FileId, SourceError> SourceMap::add(std::string file_path, std::string file_text) {
    if (!fits_in_offsets(file_text.size())) {
        return std::unexpected(SourceError::too_large);
    }
    Slot slot;
    slot.revisions.push_back(std::make_unique<SourceFile>(SourceFile::Key{}, std::move(file_path),
                                                          std::move(file_text), 1U));
    const auto index = static_cast<std::uint32_t>(slots_.size());
    slots_.push_back(std::move(slot));
    return FileId{.index = index, .revision = 1U};
}

std::expected<FileId, SourceError> SourceMap::replace(FileId id, std::string file_text) {
    const auto current = current_snapshot(id);
    if (!current) {
        return std::unexpected(current.error());
    }
    if (!fits_in_offsets(file_text.size())) {
        return std::unexpected(SourceError::too_large);
    }
    auto& revisions = slots_[id.index].revisions;
    const auto next = static_cast<std::uint32_t>(revisions.size() + 1);
    std::string file_path{(*current)->path()};
    revisions.push_back(std::make_unique<SourceFile>(SourceFile::Key{}, std::move(file_path),
                                                     std::move(file_text), next));
    return FileId{.index = id.index, .revision = next};
}

std::expected<std::string_view, SourceError> SourceMap::path(FileId id) const noexcept {
    return current_snapshot(id).transform([](const SourceFile* file) { return file->path(); });
}

std::expected<std::string_view, SourceError> SourceMap::text(FileId id) const noexcept {
    return current_snapshot(id).transform([](const SourceFile* file) { return file->text(); });
}

std::expected<std::size_t, SourceError> SourceMap::line_count(FileId id) const noexcept {
    return current_snapshot(id).transform(
        [](const SourceFile* file) { return file->line_count(); });
}

std::expected<std::string_view, SourceError>
SourceMap::line_text(FileId id, std::uint64_t line) const noexcept {
    return current_snapshot(id).and_then(
        [line](const SourceFile* file) { return file->line_text(line); });
}

std::expected<LineColumn, SourceError> SourceMap::locate(FileId id,
                                                         std::uint32_t offset) const noexcept {
    return current_snapshot(id).and_then(
        [offset](const SourceFile* file) { return file->locate(offset); });
}

std::expected<const SourceFile*, SourceError>
SourceMap::current_snapshot(FileId id) const noexcept {
    if (id.index >= slots_.size()) {
        return std::unexpected(SourceError::invalid_id);
    }
    const auto& revisions = slots_[id.index].revisions;
    const auto current = static_cast<std::uint32_t>(revisions.size());
    if (id.revision == 0 || id.revision > current) {
        return std::unexpected(SourceError::invalid_id);
    }
    if (id.revision < current) {
        return std::unexpected(SourceError::stale_id);
    }
    return revisions.back().get();
}

}  // namespace nex
