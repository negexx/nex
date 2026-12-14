// The source map: immutable snapshots of source files, addressed by FileId, with spans and line
// and column lookup. Text is kept as raw bytes. first_invalid_utf8 (utf8.hpp) checks it.
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex {

// One revision of one file: the slot index, and the revision number, which starts at 1.
struct FileId {
    std::uint32_t index{};
    std::uint32_t revision{};

    friend bool operator==(const FileId&, const FileId&) = default;
    friend std::strong_ordering operator<=>(const FileId&, const FileId&) = default;
};

// A half-open byte range [begin, end) of one revision of a file. A plain value: it is checked
// where it is used.
struct Span {
    FileId file{};
    std::uint32_t begin{};
    std::uint32_t end{};
};

// A 1-based line, and a 1-based column counted in cells (see SourceFile::locate). Both are 64 bits
// wide: a file of 4294967295 bytes, the largest, can end at column or line 4294967296, one more
// than any 32-bit offset, so a 32-bit number would wrap it to 0. At most the file size plus one.
struct LineColumn {
    std::uint64_t line{};
    std::uint64_t column{};

    friend bool operator==(const LineColumn&, const LineColumn&) = default;
};

enum class SourceError { invalid_id, stale_id, too_large, out_of_range };

// The wording of an error in a diagnostic message.
[[nodiscard]] constexpr std::string_view to_string(SourceError error) noexcept {
    switch (error) {
        case SourceError::invalid_id:
            return "invalid file id";
        case SourceError::stale_id:
            return "stale file id";
        case SourceError::too_large:
            return "file too large";
        case SourceError::out_of_range:
            return "offset out of range";
    }
    std::unreachable();
}

// True when a text of this size can be addressed with 32-bit byte offsets.
[[nodiscard]] constexpr bool fits_in_offsets(std::size_t size) noexcept {
    return size <= std::numeric_limits<std::uint32_t>::max();
}

class SourceMap;

// One immutable snapshot of a file. Only SourceMap creates one. Each lives at a fixed address, so
// a view of its text stays valid for as long as the map holds it.
class SourceFile {
public:
    // Only SourceMap can name this key, so only SourceMap can construct a snapshot.
    class Key {
        friend class SourceMap;
        Key() = default;
    };

    SourceFile(Key /*key*/, std::string file_path, std::string file_text,
               std::uint32_t file_revision);
    SourceFile(const SourceFile&) = delete;
    SourceFile& operator=(const SourceFile&) = delete;
    SourceFile(SourceFile&&) = delete;
    SourceFile& operator=(SourceFile&&) = delete;
    ~SourceFile() = default;

    [[nodiscard]] constexpr std::string_view path() const noexcept { return path_; }

    [[nodiscard]] constexpr std::string_view text() const noexcept { return text_; }

    [[nodiscard]] constexpr std::uint32_t revision() const noexcept { return revision_; }

    // A file has at least one line. A final LF starts an empty last line.
    [[nodiscard]] constexpr std::size_t line_count() const noexcept { return line_starts_.size(); }

    // The line without its LF or CR LF terminator. Line 1 is the first line. The bytes are raw:
    // a byte order mark stays in line 1, although locate gives it no column.
    [[nodiscard]] std::expected<std::string_view, SourceError>
    line_text(std::uint64_t line) const noexcept;

    // Offset may equal the text size, which is the end of the file. A column counts cells on its
    // line: a well-formed code point, or one ill-formed byte, is one cell. The column of offset is
    // one more than the cells that start before the cell holding offset. An offset on the line's
    // terminator, or at the end of the file, is the column after the last cell. A byte order mark
    // at the start of line 1 is no cell.
    //
    // Two binary searches and at most one checkpoint interval plus one UTF-8 sequence.
    // Time is logarithmic in the line and checkpoint counts, with constant extra space.
    [[nodiscard]] std::expected<LineColumn, SourceError>
    locate(std::uint32_t offset) const noexcept;

private:
    // Absolute byte offset and count of preceding cells on the same line. The line start
    // distinguishes this line's checkpoints from those of earlier lines.
    struct Checkpoint {
        std::uint32_t offset{};
        std::uint32_t cells{};
    };

    // The offset where the cells of line index (0-based) start: the line start, or just past a
    // byte order mark on line 1.
    [[nodiscard]] std::size_t content_begin(std::size_t index) const noexcept;

    // The offset just past the text of line index (0-based): the LF or the CR before it is
    // excluded. The last line ends at the end of the file.
    [[nodiscard]] std::size_t content_end(std::size_t index) const noexcept;

    void append_checkpoints(std::size_t index);

    std::string path_;
    std::string text_;
    std::uint32_t revision_;
    // Offset of each line's first byte. The first entry is 0.
    std::vector<std::uint32_t> line_starts_;
    // Sorted by offset. Only lines longer than the checkpoint interval have any, so most files have
    // none. Immutable once the snapshot exists.
    std::vector<Checkpoint> checkpoints_;
};

// Owns every snapshot it has created. A FileId names one revision of one slot. replace() adds the
// next revision. The older snapshots stay alive, and their ids return stale_id.
class SourceMap {
public:
    // Adds a file as revision 1 of a new slot. Returns too_large when the text cannot be addressed
    // with 32-bit offsets. Indexing takes linear time and stores one offset per line and
    // a sparse column index for long lines.
    [[nodiscard]] std::expected<FileId, SourceError> add(std::string file_path,
                                                         std::string file_text);

    // Adds the next revision of the file that id names, with the same path and indexing cost as
    // add.
    [[nodiscard]] std::expected<FileId, SourceError> replace(FileId id, std::string file_text);

    [[nodiscard]] std::expected<std::string_view, SourceError> path(FileId id) const noexcept;
    [[nodiscard]] std::expected<std::string_view, SourceError> text(FileId id) const noexcept;
    [[nodiscard]] std::expected<std::size_t, SourceError> line_count(FileId id) const noexcept;
    [[nodiscard]] std::expected<std::string_view, SourceError>
    line_text(FileId id, std::uint64_t line) const noexcept;
    // Same time and space bounds as SourceFile::locate.
    [[nodiscard]] std::expected<LineColumn, SourceError>
    locate(FileId id, std::uint32_t offset) const noexcept;

    // The number of files added. replace does not change it.
    [[nodiscard]] constexpr std::size_t size() const noexcept { return slots_.size(); }

private:
    struct Slot {
        // revisions[n - 1] holds revision n. The last entry is current, and the others stay alive.
        std::vector<std::unique_ptr<SourceFile>> revisions;
    };

    // The current snapshot that id names, or the reason id does not name one.
    [[nodiscard]] std::expected<const SourceFile*, SourceError>
    current_snapshot(FileId id) const noexcept;

    std::vector<Slot> slots_;
};

}  // namespace nex
