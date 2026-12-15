// The nex check command: the arguments it accepts, what it writes to each stream, and its exit
// status, for a valid file, an unreadable file, a file that is not UTF-8 and a usage error. Each
// golden string is the whole output. The 4 GiB limit is tested through its size seam, because no
// file that large is created.
#include "nex/check.hpp"
#include "nex/native_path.hpp"
#include "parse_document.hpp"
#include "support/diagnostic.hpp"
#include "support/utf8.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <istream>
#include <iterator>
#include <limits>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;

// The line that every usage error ends with.
constexpr std::string_view kUsageLine{"usage: nex check [--json] <file>\n"};

// The document for a valid file: no diagnostics.
constexpr std::string_view kEmptyDocument{
    "{\n  \"schema_version\": 1,\n  \"diagnostics\": []\n}\n"};

// The length of the one-line files that test a very long line.
constexpr std::size_t kVeryLongLineLength = 1'048'576;

// A directory that exists for one test. It and everything in it are removed when the test ends.
class TempDirectory {
public:
    TempDirectory() : path_{make_path()} { fs::create_directories(path_); }

    ~TempDirectory() {
        try {
            fs::remove_all(path_);
        } catch (const std::exception&) {
            // A destructor must not throw, and a directory left in the temporary directory is
            // harmless, so the failure is only reported, in a way that cannot throw.
            std::fputs("check_command_test: could not remove a temporary directory\n", stderr);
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
    [[nodiscard]] static fs::path make_path() {
        std::random_device random;
        const std::uint64_t token = (std::uint64_t{random()} << 32U) | random();
        return fs::temp_directory_path() / std::format("nex-check-test-{:016x}", token);
    }

    fs::path path_;
};

// Writes bytes to a file exactly as they are, with no line-ending or text translation.
void write_bytes(std::string_view file, std::string_view bytes) {
    std::ofstream out{fs::path{file}, std::ios::binary};
    ASSERT_TRUE(out.is_open()) << file;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// Runs nex check on the arguments after the program name, so the first one is "check". A test that
// needs a file of a few bytes to pass the size limit gives a small limit.
[[nodiscard]] nex::CheckRun run(std::initializer_list<std::string_view> arguments,
                                std::uintmax_t limit = nex::kSourceSizeLimit) {
    return nex::run_check(arguments, limit);
}

// The path as a JSON string, quotes and escapes included.
[[nodiscard]] std::string json_string(std::string_view text) {
    return nlohmann::json(std::string{text}).dump();
}

using nex_test::parse_document;

// The document for one NX0101 on line 1, at the byte offset that starts at the given column. The
// range is one byte long.
[[nodiscard]] std::string malformed_document(std::string_view path_json, std::size_t offset,
                                             std::size_t column) {
    return std::format(R"json({{
  "schema_version": 1,
  "diagnostics": [
    {{
      "code": "NX0101",
      "severity": "error",
      "message": "invalid UTF-8 byte sequence",
      "location": {{
        "path": {0},
        "range": {{
          "start": {{ "offset": {1}, "line": 1, "column": {2} }},
          "end": {{ "offset": {3}, "line": 1, "column": {4} }}
        }}
      }},
      "related": [],
      "help": null
    }}
  ]
}}
)json",
                       path_json, offset, column, offset + 1, column + 1);
}

// The text for one NX0101 in the file "let <bad byte>( = 1", on line 1 at column 5.
[[nodiscard]] std::string malformed_text(std::string_view path_text) {
    return std::format("error[NX0101]: invalid UTF-8 byte sequence\n"
                       " --> {0}:1:5\n"
                       "  |\n"
                       "1 | let {1}( = 1\n"
                       "  |     ^\n",
                       path_text, nex::kReplacementCharacter);
}

// The document for one NX0002 on the file at path, which has size bytes, against a limit.
[[nodiscard]] std::string too_large_document(std::string_view path, std::uintmax_t size,
                                             std::uintmax_t limit) {
    const std::string message =
        std::format("{} is too large: {} bytes, the limit is {}", path, size, limit);
    return std::format(R"json({{
  "schema_version": 1,
  "diagnostics": [
    {{
      "code": "NX0002",
      "severity": "error",
      "message": {1},
      "location": {{
        "path": {0},
        "range": null
      }},
      "related": [],
      "help": null
    }}
  ]
}}
)json",
                       json_string(path), json_string(message));
}

// True when the path exists and is neither a regular file nor a directory: a device or a pipe.
[[nodiscard]] bool names_a_device(std::string_view name) {
    std::error_code error;
    const fs::file_status status = fs::status(fs::path{name}, error);
    return !error && status.type() != fs::file_type::not_found &&
           status.type() != fs::file_type::regular && status.type() != fs::file_type::directory;
}

// Paths that name a character device on one platform each: NUL on Windows, /dev/null elsewhere.
constexpr std::array<std::string_view, 2> kDevicePaths{"NUL", "/dev/null"};

// The text of the file in a test that has no file: all 'a'. A stream buffer over a virtual text of
// a given number of bytes, which counts the bytes it hands out. At the end of its text a read stops
// short, and the stream sets eofbit and failbit but not badbit, as the MSVC file buffer does after
// an I/O error such as a locked byte range.
class VirtualText final : public std::streambuf {
public:
    explicit VirtualText(std::uintmax_t size) : remaining_{size} {}

    // The bytes handed out so far.
    [[nodiscard]] std::uintmax_t served() const noexcept { return served_; }

protected:
    std::streamsize xsgetn(char* out, std::streamsize count) override {
        const std::uintmax_t given = std::min(static_cast<std::uintmax_t>(count), remaining_);
        std::ranges::fill_n(out, static_cast<std::streamsize>(given), 'a');
        remaining_ -= given;
        served_ += given;
        return static_cast<std::streamsize>(given);
    }

private:
    std::uintmax_t remaining_;
    std::uintmax_t served_ = 0;
};

// A stream buffer whose read fails. underflow sets errno to ENOSPC and throws, so the stream
// catches the exception and sets badbit, as it does when a buffer throws during a read. ENOSPC is
// not the fallback that read_bounded uses when errno is zero, so the reason shows that errno was
// read.
class FailingText final : public std::streambuf {
protected:
    int_type underflow() override {
        errno = ENOSPC;
        throw std::runtime_error{"simulated write failure"};
    }
};

// A stream buffer that holds its text and then ends. At the end, underflow sets errno to EIO and
// reports the end of the file, so the stream sets eofbit and failbit and not badbit. This is a read
// that stopped early on an I/O error, which only errno tells from the end of a shorter file.
// The pointers of the get area point into text_, so the buffer is neither copied nor moved.
class ShortErrnoText final : public std::streambuf {
public:
    explicit ShortErrnoText(std::string text) : text_{std::move(text)} {
        char* const first = text_.data();
        setg(first, first, std::ranges::next(first, std::ssize(text_)));
    }

    ~ShortErrnoText() override = default;
    ShortErrnoText(const ShortErrnoText&) = delete;
    ShortErrnoText& operator=(const ShortErrnoText&) = delete;
    ShortErrnoText(ShortErrnoText&&) = delete;
    ShortErrnoText& operator=(ShortErrnoText&&) = delete;

protected:
    int_type underflow() override {
        errno = EIO;
        return traits_type::eof();
    }

private:
    std::string text_;
};

// The system's message for an errno value. The tests compute it, so no test pins its text.
[[nodiscard]] std::string errno_reason(int code) {
    return std::error_code{code, std::generic_category()}.message();
}

TEST(CheckCommand, ValidFileWritesNothingInTextMode) {
    const TempDirectory dir;
    write_bytes(dir.file("ok.nex"), "let answer = 42\n");

    const nex::CheckRun result = run({"check", dir.file("ok.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "");
}

TEST(CheckCommand, ValidFileWritesTheEmptyDocumentInJsonMode) {
    const TempDirectory dir;
    write_bytes(dir.file("ok.nex"), "let answer = 42\n");

    const nex::CheckRun result = run({"check", "--json", dir.file("ok.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, kEmptyDocument);
    EXPECT_EQ(result.err, "");
}

TEST(CheckCommand, EmptyFileIsValid) {
    const TempDirectory dir;
    write_bytes(dir.file("empty.nex"), "");

    const nex::CheckRun result = run({"check", "--json", dir.file("empty.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, kEmptyDocument);
    EXPECT_EQ(result.err, "");
}

TEST(CheckCommand, FileOfOnlyCrLfIsValid) {
    const TempDirectory dir;
    write_bytes(dir.file("crlf.nex"), "\r\n\r\n");

    const nex::CheckRun result = run({"check", "--json", dir.file("crlf.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, kEmptyDocument);
}

TEST(CheckCommand, VeryLongSingleLineIsValid) {
    const TempDirectory dir;
    write_bytes(dir.file("long.nex"), std::string(kVeryLongLineLength, 'a') + "\n");

    const nex::CheckRun result = run({"check", dir.file("long.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "");
}

TEST(CheckCommand, InvalidByteAtTheEndOfAVeryLongLineGivesItsColumn) {
    const TempDirectory dir;
    const std::string path = dir.file("long.nex");
    write_bytes(path, std::string(kVeryLongLineLength, 'a') + "\xFF\n");

    const nex::CheckRun text = run({"check", path});
    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_TRUE(text.err.starts_with("error[NX0101]: invalid UTF-8 byte sequence\n")) << text.err;
    EXPECT_EQ(json.status, 1);
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    const nlohmann::json& start =
        document.at("diagnostics").at(0).at("location").at("range").at("start");
    EXPECT_EQ(start.at("offset").get<std::size_t>(), kVeryLongLineLength);
    EXPECT_EQ(start.at("column").get<std::size_t>(), kVeryLongLineLength + 1);
}

TEST(CheckCommand, MissingFileIsNx0001WithItsPathAsGiven) {
    const TempDirectory dir;
    const std::string path = dir.file("./missing.nex");

    const nex::CheckRun text = run({"check", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with(std::format("error[NX0001]: cannot read {}: ", path)))
        << text.err;
    EXPECT_TRUE(text.err.ends_with(std::format(" --> {}\n", path))) << text.err;

    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    const nlohmann::json& diagnostic = document.at("diagnostics").at(0);
    EXPECT_EQ(diagnostic.at("code").get<std::string>(), "NX0001");
    EXPECT_EQ(diagnostic.at("severity").get<std::string>(), "error");
    EXPECT_TRUE(diagnostic.at("message").get<std::string>().starts_with(
        std::format("cannot read {}: ", path)));
    EXPECT_EQ(diagnostic.at("location").at("path").get<std::string>(), path);
    EXPECT_TRUE(diagnostic.at("location").at("range").is_null());
    EXPECT_TRUE(diagnostic.at("related").empty());
    EXPECT_TRUE(diagnostic.at("help").is_null());
}

TEST(CheckCommand, DirectoryIsNx0001) {
    const TempDirectory dir;
    const std::string folder = dir.file("folder");
    ASSERT_TRUE(fs::create_directory(folder));

    const nex::CheckRun result = run({"check", folder});

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with(std::format("error[NX0001]: cannot read {}: ", folder)))
        << result.err;
}

TEST(CheckCommand, PathUnderARegularFileIsNx0001) {
    const TempDirectory dir;
    write_bytes(dir.file("plain.nex"), "let answer = 42\n");
    const std::string path = dir.file("plain.nex/child.nex");

    const nex::CheckRun result = run({"check", path});

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with(std::format("error[NX0001]: cannot read {}: ", path)))
        << result.err;
}

TEST(CheckCommand, EmptyPathIsNx0001) {
    const nex::CheckRun result = run({"check", ""});

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with("error[NX0001]: cannot read : ")) << result.err;
}

TEST(CheckCommand, TrailingSpacesOfAPathAreNotPrintedOnTheArrowLineButStayInTheJson) {
    const TempDirectory dir;
    const std::string trimmed = dir.file("gone.nex");
    const std::string path = trimmed + "  ";

    const nex::CheckRun text = run({"check", path});
    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_TRUE(text.err.ends_with(std::format(" --> {}\n", trimmed))) << text.err;
    EXPECT_EQ(json.status, 1);
    EXPECT_TRUE(json.out.contains(std::format("\"path\": {}", json_string(path)))) << json.out;
}

TEST(CheckCommand, InvalidUtf8IsNx0101AtTheLeadByteInBothForms) {
    const TempDirectory dir;
    const std::string path = dir.file("bad.nex");
    write_bytes(path, "let \xE2( = 1\n");

    const nex::CheckRun text = run({"check", path});
    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, malformed_text(path));
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out, malformed_document(json_string(path), 4, 5));
}

TEST(CheckCommand, InvalidUtf8AfterAByteOrderMarkCountsTheMarkInTheOffset) {
    const TempDirectory dir;
    const std::string path = dir.file("bom.nex");
    write_bytes(path, "\xEF\xBB\xBF"
                      "let \xE2( = 1\n");

    const nex::CheckRun text = run({"check", path});
    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(text.err, malformed_text(path));
    EXPECT_EQ(json.out, malformed_document(json_string(path), 7, 5));
}

// The size of one read chunk of read_bounded.
constexpr std::size_t kReadChunk = 64UZ * 1024UZ;

TEST(CheckCommand, IllFormedSequenceAcrossTheReadChunkBoundaryIsReportedAtItsLeadByte) {
    const TempDirectory dir;
    const std::string path = dir.file("chunk.nex");

    // E2 82 and a '(' that breaks the sequence: the chunk ends before the 82 or before the '('.
    for (const std::size_t lead : {kReadChunk - 2U, kReadChunk - 1U}) {
        SCOPED_TRACE(lead);
        write_bytes(path, std::string(lead, 'a') + "\xE2\x82(\n");

        const nex::CheckRun json = run({"check", "--json", path});

        EXPECT_EQ(json.status, 1);
        EXPECT_EQ(json.out, malformed_document(json_string(path), lead, lead + 1U));
    }
}

TEST(CheckCommand, WellFormedSequenceAcrossTheReadChunkBoundaryIsValid) {
    const TempDirectory dir;
    const std::string path = dir.file("chunk.nex");
    constexpr std::array<std::string_view, 2> kSequences{"\xE2\x82\xAC", "\xF0\x9F\x98\x80"};

    for (const std::string_view sequence : kSequences) {
        write_bytes(path, std::format("{}{}\n", std::string(kReadChunk - 1U, 'a'), sequence));

        const nex::CheckRun json = run({"check", "--json", path});

        EXPECT_EQ(json.status, 0);
        EXPECT_EQ(json.out, kEmptyDocument);
    }
}

TEST(CheckCommand, OnlyTheFirstInvalidByteIsReported) {
    const TempDirectory dir;
    const std::string path = dir.file("two.nex");
    write_bytes(path, "let \xE2( = \xFF\n");

    const nex::CheckRun json = run({"check", "--json", path});

    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    EXPECT_EQ(document.at("diagnostics")
                  .at(0)
                  .at("location")
                  .at("range")
                  .at("start")
                  .at("offset")
                  .get<std::size_t>(),
              4U);
}

TEST(CheckCommand, TextModeNeverWritesStandardOutputAndJsonModeNeverWritesStandardError) {
    const TempDirectory dir;
    write_bytes(dir.file("ok.nex"), "let answer = 42\n");
    write_bytes(dir.file("bad.nex"), "let \xE2( = 1\n");
    const std::array<std::string, 3> files{dir.file("ok.nex"), dir.file("bad.nex"),
                                           dir.file("missing.nex")};

    for (const std::string& file : files) {
        const nex::CheckRun text = run({"check", file});
        EXPECT_EQ(text.out, "") << file;

        const nex::CheckRun json = run({"check", "--json", file});
        EXPECT_EQ(json.err, "") << file;
        EXPECT_FALSE(json.out.empty()) << file;
    }
}

// The argument lists that are usage errors, each with the reason the driver names first.
TEST(CheckCommand, UsageErrorsWriteOnlyTheReasonAndTheUsageLine) {
    struct UsageCase {
        std::vector<std::string_view> arguments;
        std::string_view reason;
    };

    const auto cases = std::to_array<UsageCase>({
        {.arguments = {}, .reason = "missing command"},
        {.arguments = {"frobnicate"}, .reason = "unknown command 'frobnicate'"},
        {.arguments = {"--json"}, .reason = "unknown command '--json'"},
        {.arguments = {"check"}, .reason = "missing file"},
        {.arguments = {"check", "--json"}, .reason = "missing file"},
        {.arguments = {"check", "--bogus", "f.nex"}, .reason = "unknown option '--bogus'"},
        {.arguments = {"check", "f.nex", "--bogus"}, .reason = "unknown option '--bogus'"},
        {.arguments = {"check", "-"}, .reason = "unknown option '-'"},
        {.arguments = {"check", "a.nex", "b.nex"}, .reason = "more than one file given"},
        {.arguments = {"check", "--json", "--json", "f.nex"},
         .reason = "--json given more than once"},
        {.arguments = {"check", "f.nex", "--json"}, .reason = "--json must come before the file"},
    });

    for (const UsageCase& test_case : cases) {
        const nex::CheckRun result = nex::run_check(test_case.arguments);

        EXPECT_EQ(result.status, 2) << test_case.reason;
        EXPECT_EQ(result.out, "") << test_case.reason;
        EXPECT_EQ(result.err, std::format("nex: {}\n{}", test_case.reason, kUsageLine));
    }
}

TEST(CheckCommand, TooLargeLimitIsTheFourGiBBoundary) {
    constexpr std::uintmax_t kLimit = std::numeric_limits<std::uint32_t>::max();

    EXPECT_FALSE(nex::too_large_diagnostic("big.nex", kLimit).has_value());

    const std::optional<nex::Diagnostic> diagnostic =
        nex::too_large_diagnostic("big.nex", kLimit + 1);
    ASSERT_TRUE(diagnostic.has_value());
    EXPECT_EQ(diagnostic->code.text(), "NX0002");
    EXPECT_EQ(diagnostic->severity, nex::Severity::error);
    EXPECT_EQ(diagnostic->message,
              "big.nex is too large: 4294967296 bytes, the limit is 4294967295");
    ASSERT_TRUE(std::holds_alternative<nex::PathOnly>(diagnostic->primary));
    EXPECT_EQ(std::get<nex::PathOnly>(diagnostic->primary).path, "big.nex");
    EXPECT_TRUE(diagnostic->related.empty());
    EXPECT_FALSE(diagnostic->help.has_value());
}

// The size of the file in the over-limit tests: more than one read chunk, so that a check that read
// the file would see a chunk that is not the whole file.
constexpr std::size_t kOverLimitSize = 200UZ * 1024UZ;

// A file of kOverLimitSize bytes that starts with an invalid UTF-8 lead byte: reading the text
// would also report NX0101.
[[nodiscard]] std::string over_limit_text() {
    std::string text{"let \xE2( = 1\n"};
    text.resize(kOverLimitSize, 'a');
    return text;
}

TEST(CheckCommand, FileOverTheLimitIsNx0002WithItsMeasuredSizeAndIsNotRead) {
    const TempDirectory dir;
    const std::string path = dir.file("big.nex");
    write_bytes(path, over_limit_text());

    const nex::CheckRun text = run({"check", path}, 10);
    const nex::CheckRun json = run({"check", "--json", path}, 10);

    // The size is the measured size of the file. A check that read the file would stop at the
    // first read chunk and report that instead.
    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with(std::format(
        "error[NX0002]: {} is too large: {} bytes, the limit is 10\n", path, kOverLimitSize)))
        << text.err;
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out, too_large_document(path, kOverLimitSize, 10));
}

TEST(CheckCommand, FileOverTheLimitIsNotCheckedAsUtf8) {
    const TempDirectory dir;
    const std::string path = dir.file("big.nex");
    write_bytes(path, over_limit_text());

    const nex::CheckRun json = run({"check", "--json", path}, 10);

    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    EXPECT_EQ(document.at("diagnostics").at(0).at("code").get<std::string>(), "NX0002");
    EXPECT_FALSE(json.out.contains("NX0101"));
}

TEST(CheckCommand, FileExactlyAtTheLimitIsRead) {
    const TempDirectory dir;
    const std::string path = dir.file("ten.nex");
    write_bytes(path, "let x = 1\n");  // 10 bytes

    const nex::CheckRun json = run({"check", "--json", path}, 10);

    EXPECT_EQ(json.status, 0);
    EXPECT_EQ(json.out, kEmptyDocument);
    EXPECT_EQ(json.err, "");
}

TEST(CheckCommand, ReadStopsAfterAtMostOneChunkBeyondTheLimit) {
    constexpr std::uintmax_t kHuge = 256UZ * 1024UZ * 1024UZ;
    VirtualText buffer{kHuge};
    std::istream input{&buffer};

    const std::expected<std::string, nex::ReadError> text = nex::read_bounded(input, kHuge, 10);

    ASSERT_FALSE(text.has_value());
    ASSERT_TRUE(std::holds_alternative<nex::TextTooLarge>(text.error()));
    EXPECT_GT(std::get<nex::TextTooLarge>(text.error()).size, 10U);
    // The buffer handed out one chunk, not the 256 MiB that it holds.
    EXPECT_GT(buffer.served(), 10U);
    EXPECT_LE(buffer.served(), 10U + kReadChunk);
}

TEST(CheckCommand, ReadDoesNotAllocateTheMeasuredSizeBeyondTheLimit) {
    constexpr std::uintmax_t kMeasuredSize = std::numeric_limits<std::uintmax_t>::max();
    VirtualText buffer{5};
    std::istream input{&buffer};

    const std::expected<std::string, nex::ReadError> text =
        nex::read_bounded(input, kMeasuredSize, 10);

    ASSERT_FALSE(text.has_value());
    ASSERT_TRUE(std::holds_alternative<nex::TextEndedEarly>(text.error()));
    EXPECT_EQ(std::get<nex::TextEndedEarly>(text.error()).size, 5U);
    EXPECT_EQ(std::get<nex::TextEndedEarly>(text.error()).expected_size, kMeasuredSize);
}

TEST(CheckCommand, ReadOfAFileLargerThanOneChunkKeepsEveryByte) {
    constexpr std::uintmax_t kSize = (3UZ * kReadChunk) + 7UZ;
    VirtualText buffer{kSize};
    std::istream input{&buffer};

    const std::expected<std::string, nex::ReadError> text = nex::read_bounded(input, kSize, kSize);

    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->size(), kSize);
}

TEST(CheckCommand, ValidStreamLargerThanOneChunkIsNothingInBothForms) {
    constexpr std::uintmax_t kSize = (2UZ * kReadChunk) + 1UZ;
    VirtualText text_buffer{kSize};
    std::istream text_input{&text_buffer};
    VirtualText json_buffer{kSize};
    std::istream json_input{&json_buffer};

    const nex::CheckRun text = nex::check_stream("big.nex", text_input, kSize, kSize, false);
    const nex::CheckRun json = nex::check_stream("big.nex", json_input, kSize, kSize, true);

    EXPECT_EQ(text.status, 0);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, "");
    EXPECT_EQ(json.status, 0);
    EXPECT_EQ(json.out, kEmptyDocument);
    EXPECT_EQ(json.err, "");
}

TEST(CheckCommand, InvalidStreamIsNx0101AtTheLeadByteThroughCheckStream) {
    const std::string bytes = "let \xE2( = 1\n";
    std::istringstream text_input{bytes};
    std::istringstream json_input{bytes};

    const nex::CheckRun text = nex::check_stream("bad.nex", text_input, bytes.size(), 100, false);
    const nex::CheckRun json = nex::check_stream("bad.nex", json_input, bytes.size(), 100, true);

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, malformed_text("bad.nex"));
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out, malformed_document(json_string("bad.nex"), 4, 5));
}

TEST(CheckCommand, ReadAcceptsTextExactlyAtTheLimit) {
    VirtualText buffer{10};
    std::istream input{&buffer};

    const std::expected<std::string, nex::ReadError> text = nex::read_bounded(input, 10, 10);

    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(*text, "aaaaaaaaaa");
}

TEST(CheckCommand, ReadOfTheMeasuredSizeSucceedsInEveryForm) {
    VirtualText buffer{10};
    std::istream input{&buffer};

    const nex::CheckRun json = nex::check_stream("ten.nex", input, 10, 100, true);

    EXPECT_EQ(json.status, 0);
    EXPECT_EQ(json.out, kEmptyDocument);
    EXPECT_EQ(json.err, "");
}

TEST(CheckCommand, ReadThatEndsBeforeTheMeasuredSizeIsAnError) {
    VirtualText buffer{5};
    std::istream input{&buffer};

    const std::expected<std::string, nex::ReadError> text = nex::read_bounded(input, 10, 100);

    // The stream ended with eofbit and failbit and no badbit, so only the size comparison can tell
    // this from a file that is 5 bytes long.
    EXPECT_TRUE(input.eof());
    EXPECT_FALSE(input.bad());
    ASSERT_FALSE(text.has_value());
    ASSERT_TRUE(std::holds_alternative<nex::TextEndedEarly>(text.error()));
    EXPECT_EQ(std::get<nex::TextEndedEarly>(text.error()).size, 5U);
    EXPECT_EQ(std::get<nex::TextEndedEarly>(text.error()).expected_size, 10U);
}

TEST(CheckCommand, ReadThatEndsEarlyAgainstAnUnboundedMeasuredSizeIsStillTextEndedEarly) {
    constexpr std::uintmax_t kUnbounded = std::numeric_limits<std::uintmax_t>::max();
    VirtualText buffer{5};
    std::istream input{&buffer};

    // An unbounded allocation hint must not hide a short read.
    const std::expected<std::string, nex::ReadError> text =
        nex::read_bounded(input, kUnbounded, 10);

    ASSERT_FALSE(text.has_value());
    ASSERT_TRUE(std::holds_alternative<nex::TextEndedEarly>(text.error()));
    EXPECT_EQ(std::get<nex::TextEndedEarly>(text.error()).size, 5U);
    EXPECT_EQ(std::get<nex::TextEndedEarly>(text.error()).expected_size, kUnbounded);
    EXPECT_EQ(buffer.served(), 5U);
}

// Checks a stream of 5 bytes that was measured as 10 bytes, in the given form.
[[nodiscard]] nex::CheckRun check_short_stream(bool json) {
    VirtualText buffer{5};
    std::istream input{&buffer};
    return nex::check_stream("short.nex", input, 10, 100, json);
}

TEST(CheckCommand, ReadThatEndsBeforeTheMeasuredSizeIsNx0001WithExitOneInJsonMode) {
    const nex::CheckRun result = check_short_stream(true);

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.err, "");
    const nlohmann::json document = parse_document(result.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    EXPECT_EQ(document.at("diagnostics").at(0).at("code").get<std::string>(), "NX0001");
    EXPECT_EQ(document.at("diagnostics").at(0).at("message").get<std::string>(),
              "cannot read short.nex: the file ended before its measured size");
}

TEST(CheckCommand, ReadThatEndsBeforeTheMeasuredSizeIsNx0001WithExitOneInTextMode) {
    const nex::CheckRun result = check_short_stream(false);

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with(
        "error[NX0001]: cannot read short.nex: the file ended before its measured size\n"))
        << result.err;
}

TEST(CheckCommand, FileThatGrewAfterItsSizeWasMeasuredIsReadUpToTheLimit) {
    VirtualText grown{20};
    std::istream within{&grown};
    VirtualText runaway{20};
    std::istream beyond{&runaway};

    const std::expected<std::string, nex::ReadError> kept = nex::read_bounded(within, 10, 100);
    const std::expected<std::string, nex::ReadError> cut = nex::read_bounded(beyond, 10, 15);

    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(kept->size(), 20U);
    ASSERT_FALSE(cut.has_value());
    EXPECT_TRUE(std::holds_alternative<nex::TextTooLarge>(cut.error()));
}

TEST(CheckCommand, StreamThatGrewPastTheLimitIsNx0002InBothForms) {
    constexpr std::uintmax_t kLimit = 10;
    // The stream holds kOverLimitSize bytes but was measured as 10, so the file grew after it was
    // measured. The first chunk is already past the limit, so the read stops there.
    VirtualText text_buffer{kOverLimitSize};
    std::istream text_input{&text_buffer};
    VirtualText json_buffer{kOverLimitSize};
    std::istream json_input{&json_buffer};

    const nex::CheckRun text = nex::check_stream("grew.nex", text_input, kLimit, kLimit, false);
    const nex::CheckRun json = nex::check_stream("grew.nex", json_input, kLimit, kLimit, true);

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with(std::format(
        "error[NX0002]: grew.nex is too large: {} bytes, the limit is 10\n", kReadChunk)))
        << text.err;
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out, too_large_document("grew.nex", kReadChunk, kLimit));
}

TEST(CheckCommand, ReadThatFailsWithAnErrnoIsNx0001WithItsReasonInBothForms) {
    FailingText text_buffer;
    std::istream text_input{&text_buffer};
    FailingText json_buffer;
    std::istream json_input{&json_buffer};
    const std::string reason = errno_reason(ENOSPC);

    const nex::CheckRun text = nex::check_stream("io.nex", text_input, 10, 100, false);
    const nex::CheckRun json = nex::check_stream("io.nex", json_input, 10, 100, true);

    // The exception ended each read with badbit, which is the path that reports errno. The reason
    // is the one for ENOSPC, not the fallback for a zero errno, so a read that ignores errno fails.
    EXPECT_TRUE(text_input.bad());
    EXPECT_TRUE(json_input.bad());
    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(
        text.err.starts_with(std::format("error[NX0001]: cannot read io.nex: {}\n", reason)))
        << text.err;
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    EXPECT_EQ(document.at("diagnostics").at(0).at("code").get<std::string>(), "NX0001");
    EXPECT_EQ(document.at("diagnostics").at(0).at("message").get<std::string>(),
              std::format("cannot read io.nex: {}", reason));
}

TEST(CheckCommand, ShortReadThatEndsWithAnIoErrorIsNx0001WithItsReasonInBothForms) {
    ShortErrnoText text_buffer{"aaaaa"};
    std::istream text_input{&text_buffer};
    ShortErrnoText json_buffer{"aaaaa"};
    std::istream json_input{&json_buffer};
    const std::string reason = errno_reason(EIO);

    const nex::CheckRun text = nex::check_stream("short.nex", text_input, 10, 100, false);
    const nex::CheckRun json = nex::check_stream("short.nex", json_input, 10, 100, true);

    // The stream ended with eofbit and failbit and no badbit, so only errno gives the reason.
    EXPECT_FALSE(text_input.bad());
    EXPECT_TRUE(text_input.eof());
    EXPECT_FALSE(json_input.bad());
    EXPECT_TRUE(json_input.eof());
    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(
        text.err.starts_with(std::format("error[NX0001]: cannot read short.nex: {}\n", reason)))
        << text.err;
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    EXPECT_EQ(document.at("diagnostics").at(0).at("code").get<std::string>(), "NX0001");
    EXPECT_EQ(document.at("diagnostics").at(0).at("message").get<std::string>(),
              std::format("cannot read short.nex: {}", reason));
}

TEST(CheckCommand, NonRegularFileIsNx0001) {
    const auto device = std::ranges::find_if(kDevicePaths, names_a_device);
    if (device == kDevicePaths.end()) {
        GTEST_SKIP() << "no character device path to test on this platform";
    }
    const std::string path{*device};

    const nex::CheckRun text = run({"check", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with(
        std::format("error[NX0001]: cannot read {}: not a regular file\n", path)))
        << text.err;
}

// NUL is a device on Windows, where std::filesystem::status fails for it, so it gets the OS reason.
// Elsewhere it is simply a missing file. Either way the result is NX0001.
TEST(CheckCommand, DeviceNameIsNx0001) {
    const nex::CheckRun text = run({"check", "NUL"});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with("error[NX0001]: cannot read NUL: ")) << text.err;
}

// The cases of native_path that hold on every platform. An accented path is covered by the end to
// end tests, because it depends on the active code page of the process.
TEST(NativePath, AsciiPathIsTheSamePath) {
    const std::expected<fs::path, std::error_code> path = nex::native_path("dir/a.nex");

    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, fs::path{"dir/a.nex"});
}

TEST(NativePath, EmptyPathIsAnEmptyPath) {
    const std::expected<fs::path, std::error_code> path = nex::native_path("");

    ASSERT_TRUE(path.has_value());
    EXPECT_TRUE(path->empty());
}

}  // namespace
