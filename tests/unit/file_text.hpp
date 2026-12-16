// Reads a whole file for a test, as bytes. Shared by the tests that read the reference and the
// conformance corpus (slice 3, step 9).
#pragma once

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <string>

namespace nex_test {

// The bytes of a file, or nullopt when it cannot be opened, has no size (a directory), or gives
// fewer or more bytes than its size says: a short read is not a smaller file.
[[nodiscard]] inline std::optional<std::string> read_file_text(const std::filesystem::path& path) {
    std::ifstream stream{path, std::ios::binary};
    if (!stream) {
        return std::nullopt;
    }
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    if (size < 0) {
        return std::nullopt;
    }
    stream.seekg(0);
    std::string text(static_cast<std::size_t>(size), '\0');
    stream.read(text.data(), size);
    if (stream.gcount() != size || stream.peek() != std::char_traits<char>::eof()) {
        return std::nullopt;
    }
    return text;
}

}  // namespace nex_test
