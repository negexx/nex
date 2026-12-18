// A temporary directory for one test, and writing a file in it byte for byte. The tests of nex
// check share it.
#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <random>
#include <string>
#include <string_view>

namespace nex_test {

// A directory that exists for one test. It and everything in it are removed when the test ends.
class TempDirectory {
public:
    TempDirectory() : path_{make_path()} { std::filesystem::create_directories(path_); }

    ~TempDirectory() {
        try {
            std::filesystem::remove_all(path_);
        } catch (const std::exception&) {
            // A destructor must not throw, and a directory left in the temporary directory is
            // harmless, so the failure is only reported, in a way that cannot throw.
            std::fputs("temp_directory: could not remove a temporary directory\n", stderr);
        }
    }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;
    TempDirectory(TempDirectory&&) = delete;
    TempDirectory& operator=(TempDirectory&&) = delete;

    // A path in this directory, joined with a forward slash as a user would type it.
    [[nodiscard]] std::string file(std::string_view name) const {
        return std::format("{}/{}", path_.string(), name);
    }

private:
    [[nodiscard]] static std::filesystem::path make_path() {
        std::random_device random;
        const std::uint64_t token = (std::uint64_t{random()} << 32U) | random();
        return std::filesystem::temp_directory_path() /
               std::format("nex-check-test-{:016x}", token);
    }

    std::filesystem::path path_;
};

// Writes bytes to a file exactly as they are, with no line-ending or text translation.
inline void write_bytes(std::string_view file, std::string_view bytes) {
    std::ofstream out{std::filesystem::path{file}, std::ios::binary};
    ASSERT_TRUE(out.is_open()) << file;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

}  // namespace nex_test
