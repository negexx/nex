// Reading the text of one source file: the byte limit, the bounded stream read and why a read
// failed (NX0001, NX0002). It is below the command (check.hpp) and the package loader
// (package_load.hpp), which both read with it.
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iosfwd>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace nex {

// The largest file, in bytes, that nex check reads: a 32-bit byte offset addresses the whole file.
inline constexpr std::uintmax_t kSourceSizeLimit{std::numeric_limits<std::uint32_t>::max()};

// The NX0001 diagnostic for a file that cannot be read, with the reason: the system's, or a fixed
// text of nex.
[[nodiscard]] Diagnostic cannot_read(std::string_view path, std::string_view reason);

// The NX0002 diagnostic for a file of size bytes, or nothing when a 32-bit byte offset can address
// the whole file. This also covers a stream read with a custom limit above the offset bound.
[[nodiscard]] std::optional<Diagnostic> too_large_diagnostic(std::string_view path,
                                                             std::uintmax_t size);

// A text that passed the limit while it was read: size is the number of bytes read when it did.
struct TextTooLarge {
    std::uintmax_t size{};
};

// A text that ended before the size measured for it: the stream stopped without a reported error,
// for example because the file was shortened or a byte range of it was locked. size is the number
// of bytes read.
struct TextEndedEarly {
    std::uintmax_t size{};
    std::uintmax_t expected_size{};
};

// Why reading a text stopped before its end: an I/O error, a text over the limit, or a text that
// ended before its measured size.
using ReadError = std::variant<std::error_code, TextTooLarge, TextEndedEarly>;

// Reads a stream to its end, in binary, and stops as soon as the text passes limit bytes. The text
// that is kept never exceeds limit bytes: the chunk that passes the limit is discarded, so at most
// one chunk beyond the limit is read. expected_size is the size measured before the read: a text
// of fewer bytes is an error, because a file buffer that hits an I/O error ends the stream as if
// the file had ended. A file that grew is read up to the limit.
// Linear in bytes read. Storage covers the larger of the bytes retained and the measured size
// when the latter fits both the limit and the offset range, plus a fixed-size chunk.
[[nodiscard]] std::expected<std::string, ReadError>
read_bounded(std::istream& input, std::uintmax_t expected_size, std::uintmax_t limit);

// A file that was opened to be read, and its measured size in bytes.
struct OpenedSource {
    std::ifstream input;
    std::uintmax_t size{};
};

// Opens the file at path and measures it. Only a regular file is opened (NX0001 for the rest).
// Nothing here touches a source map, so several files may be opened at once, each by one thread.
[[nodiscard]] std::expected<OpenedSource, Diagnostic>
open_source(std::string_view path, const std::filesystem::path& file);

// Reads the text of an open stream whose size was measured as size bytes. A file larger than limit
// bytes is reported without being read (NX0002). Touches no source map.
[[nodiscard]] std::expected<std::string, Diagnostic> read_text_bytes(std::string_view path,
                                                                     std::istream& input,
                                                                     std::uintmax_t size,
                                                                     std::uintmax_t limit);

// Adds a text that was read to the map, as the file at path (NX0002 when a 32-bit byte offset
// cannot address it).
[[nodiscard]] std::expected<FileId, Diagnostic> add_text(std::string_view path, std::string text,
                                                         SourceMap& map);

// Reads the text of an open stream whose size was measured as size bytes into the map, as the file
// at path. A file larger than limit bytes is reported without being read.
[[nodiscard]] std::expected<FileId, Diagnostic> read_text(std::string_view path,
                                                          std::istream& input, std::uintmax_t size,
                                                          std::uintmax_t limit, SourceMap& map);

// Reads the file into the map, as the file at path. Only a regular file is opened.
[[nodiscard]] std::expected<FileId, Diagnostic> read_source(std::string_view path,
                                                            const std::filesystem::path& file,
                                                            std::uintmax_t limit, SourceMap& map);

}  // namespace nex
