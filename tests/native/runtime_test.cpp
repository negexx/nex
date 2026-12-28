// The File functions of nex_rt on real files. Generated code takes exactly 1 for success, so the
// tests compare with it.
#include "runtime/nex_rt.hpp"

#include <errhandlingapi.h>
#include <fileapi.h>
#include <gtest/gtest.h>
#include <handleapi.h>
#include <minwindef.h>
#include <processthreadsapi.h>
#include <winerror.h>
#include <winnt.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kContent{"record"};

// A pointer that no open returns, so that a failed one is seen to leave it.
[[nodiscard]] void* untouched() noexcept {
    static int place{};
    return &place;
}

// Nothing where the open fails.
[[nodiscard]] std::optional<void*> open(std::string_view path) {
    void* file = untouched();
    const std::uint32_t status = nex_rt_file_open(path.data(), path.size(), &file);
    if (status != 1) {
        EXPECT_EQ(status, 0U);
        EXPECT_EQ(file, untouched());
        return std::nullopt;
    }
    EXPECT_NE(file, untouched());
    return file;
}

// Whether no handle to the file is open.
[[nodiscard]] bool is_unused(const fs::path& path) {
    auto* const file = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        EXPECT_EQ(GetLastError(), DWORD{ERROR_SHARING_VIOLATION});
        return false;
    }
    CloseHandle(file);
    return true;
}

[[nodiscard]] std::string read(void* file) {
    std::array<char, 64> buffer{};
    DWORD count = 0;
    EXPECT_NE(ReadFile(file, buffer.data(), DWORD{buffer.size()}, &count, nullptr), 0);
    return {buffer.data(), count};
}

class NativeRuntime : public testing::Test {
protected:
    void SetUp() override {
        const auto* const test = testing::UnitTest::GetInstance()->current_test_info();
        folder_ = fs::temp_directory_path() /
                  std::format("nex_rt_{}_{}", GetCurrentProcessId(), test->name());
        fs::remove_all(folder_);
        ASSERT_TRUE(fs::create_directories(folder_));
    }

    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(folder_, ignored);
    }

    [[nodiscard]] const fs::path& folder() const noexcept { return folder_; }

    [[nodiscard]] fs::path make(const fs::path& name) const {
        fs::path path = folder_ / name;
        std::ofstream file(path, std::ios::binary);
        file << kContent;
        file.close();
        EXPECT_FALSE(file.fail());
        return path;
    }

private:
    fs::path folder_;
};

// The path as UTF-8.
[[nodiscard]] std::string utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

TEST_F(NativeRuntime, OpensAnExistingFileForReading) {
    const auto file = open(utf8(make("present.bin")));
    ASSERT_TRUE(file);
    EXPECT_EQ(read(*file), kContent);
    DWORD count = 0;
    EXPECT_EQ(WriteFile(*file, kContent.data(), 1, &count, nullptr), 0);
    EXPECT_EQ(GetLastError(), DWORD{ERROR_ACCESS_DENIED});
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
}

TEST_F(NativeRuntime, OpensAFileThatAnotherHandleWrites) {
    const fs::path path = make("shared.bin");
    const std::ofstream writer(path, std::ios::app);
    const auto file = open(utf8(path));
    ASSERT_TRUE(file);
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
}

TEST_F(NativeRuntime, RefusesAMissingFileAndMakesNone) {
    const fs::path path = folder() / "missing.bin";
    EXPECT_FALSE(open(utf8(path)));
    EXPECT_FALSE(fs::exists(path));
}

TEST_F(NativeRuntime, RefusesADirectory) { EXPECT_FALSE(open(utf8(folder()))); }

TEST_F(NativeRuntime, OpensANonAsciiName) {
    // Of two, three and four bytes in UTF-8.
    const fs::path path = make(u8"\u00E9\u65E5\U0001F600.bin");
    const auto file = open(utf8(path));
    ASSERT_TRUE(file);
    EXPECT_EQ(read(*file), kContent);
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
}

// The path has no final NUL, so what follows it in memory is not part of it.
TEST_F(NativeRuntime, ReadsNoFurtherThanTheLength) {
    const std::string path = utf8(make("present.bin"));
    const std::string longer = path + "x";
    const auto file = open(std::string_view{longer}.substr(0, path.size()));
    ASSERT_TRUE(file);
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
}

// Cut at the NUL, each would name the file that exists.
TEST_F(NativeRuntime, RefusesAnEmbeddedNul) {
    const std::string path = utf8(make("present.bin"));
    EXPECT_FALSE(open(path + '\0'));
    EXPECT_FALSE(open(path + '\0' + "x"));
    EXPECT_FALSE(open(std::string_view{"\0", 1}));
}

// A lenient conversion gives U+FFFD, and here there are files with such names.
TEST_F(NativeRuntime, RefusesInvalidUtf8) {
    for (const auto* const name :
         {u8"\uFFFD", u8"\uFFFD\uFFFD", u8"\uFFFD\uFFFD\uFFFD", u8"\uFFFD\uFFFD\uFFFD\uFFFD"}) {
        ASSERT_TRUE(fs::exists(make(name)));
    }
    const std::string prefix = utf8(folder()) + "\\";
    // Of the replacement character itself, as a check of the names.
    const auto file = open(prefix + "\xEF\xBF\xBD");
    ASSERT_TRUE(file);
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
    constexpr std::array<std::string_view, 6> kInvalid{
        "\xFF",              // no byte of UTF-8
        "\x80",              // nothing to continue
        "\xE6\x97",          // cut short
        "\xC1\xA1",          // "a" in two bytes
        "\xED\xA0\x80",      // half of a surrogate pair
        "\xF4\x90\x80\x80",  // past the last character
    };
    for (const std::string_view name : kInvalid) {
        EXPECT_FALSE(open(prefix + std::string{name})) << testing::PrintToString(name);
    }
}

TEST_F(NativeRuntime, RefusesAnEmptyPath) {
    EXPECT_FALSE(open(""));
    EXPECT_FALSE(open({}));
}

// Past the 260 characters of MAX_PATH. The prefix is how Windows takes such a path.
TEST_F(NativeRuntime, OpensALongPath) {
    const fs::path deep = fs::path{LR"(\\?\)" + folder().native()} / std::string(200, 'a');
    ASSERT_TRUE(fs::create_directories(deep));
    const fs::path path = deep / (std::string(200, 'b') + ".bin");
    std::ofstream(path, std::ios::binary) << kContent;
    const auto file = open(utf8(path));
    ASSERT_TRUE(file);
    EXPECT_EQ(read(*file), kContent);
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
    fs::remove_all(deep);
}

// The length is not cut to 32 bits, with which this path would name the file.
TEST_F(NativeRuntime, RefusesALengthPast32Bits) {
    const std::string path = utf8(make("present.bin"));
    void* file = untouched();
    EXPECT_EQ(nex_rt_file_open(path.data(), (std::uint64_t{1} << 32U) + path.size(), &file), 0U);
    EXPECT_EQ(file, untouched());
}

TEST_F(NativeRuntime, ClosesTheFile) {
    const fs::path path = make("present.bin");
    const auto file = open(utf8(path));
    ASSERT_TRUE(file);
    EXPECT_FALSE(is_unused(path));
    EXPECT_EQ(nex_rt_file_close(*file), 1U);
    EXPECT_TRUE(is_unused(path));
}

TEST_F(NativeRuntime, ReportsAFailedClose) { EXPECT_EQ(nex_rt_file_close(nullptr), 0U); }

TEST_F(NativeRuntime, DropsTheFile) {
    const fs::path path = make("present.bin");
    const auto file = open(utf8(path));
    ASSERT_TRUE(file);
    EXPECT_FALSE(is_unused(path));
    nex_rt_file_drop(*file);
    EXPECT_TRUE(is_unused(path));
}

}  // namespace
