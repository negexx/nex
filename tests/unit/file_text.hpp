// Reads a whole file for a test, as bytes. Shared by the tests that read the reference and the
// conformance corpus (slice 3, step 9).
#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace nex_test {

// The bytes of a file, or nullopt when it cannot be opened.
[[nodiscard]] inline std::optional<std::string> read_file_text(const std::filesystem::path& path) {
    std::ifstream stream{path, std::ios::binary};
    if (!stream) {
        return std::nullopt;
    }
    return std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

}  // namespace nex_test
