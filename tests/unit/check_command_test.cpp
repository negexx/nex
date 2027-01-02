// The nex check command: the arguments it accepts, what it writes to each stream, and its exit
// status, for a valid file, an unreadable file, a file that is not UTF-8 and a usage error. Each
// golden string is the whole output. The 4 GiB limit is tested through its size seam, because no
// file that large is created.
#include "expect_same.hpp"
#include "nex/check.hpp"
#include "nex/native_path.hpp"
#include "nex/source_input.hpp"
#include "parse_document.hpp"
#include "support/diagnostic.hpp"
#include "support/utf8.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json-schema.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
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
#include <source_location>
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
constexpr std::string_view kUsageLine{
    "usage: nex check [--json] [--max-errors=<n>] [--emit=interface|deps|cfg|instances|ir] "
    "<path>\n"};

// The document for a valid file: no diagnostics.
constexpr std::string_view kEmptyDocument{
    "{\n  \"schema_version\": 1,\n  \"diagnostics\": []\n}\n"};

// The length of the one-line files that test a very long line.
constexpr std::size_t kVeryLongLineLength = 1'048'576;

using nex_test::TempDirectory;
using nex_test::write_bytes;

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

// The text for one NX0101 in the file "// <bad byte>( = 1", on line 1 at column 4.
[[nodiscard]] std::string malformed_text(std::string_view path_text) {
    return std::format("error[NX0101]: invalid UTF-8 byte sequence\n"
                       " --> {0}:1:4\n"
                       "  |\n"
                       "1 | // {1}( = 1\n"
                       "  |    ^\n",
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

// The text of the file in a test that has no file: the prefix, if one is given, and then all 'a'. A
// stream buffer over a virtual text of a given number of bytes, which counts the bytes it hands
// out. At the end of its text a read stops short, and the stream sets eofbit and failbit but not
// badbit, as the MSVC file buffer does after an I/O error such as a locked byte range.
class VirtualText final : public std::streambuf {
public:
    explicit VirtualText(std::uintmax_t size, std::string_view prefix = {})
        : remaining_{size}, prefix_{prefix} {}

    // The bytes handed out so far.
    [[nodiscard]] std::uintmax_t served() const noexcept { return served_; }

protected:
    std::streamsize xsgetn(char* out, std::streamsize count) override {
        const std::uintmax_t given = std::min(static_cast<std::uintmax_t>(count), remaining_);
        std::ranges::fill_n(out, static_cast<std::streamsize>(given), 'a');
        if (served_ < prefix_.size()) {
            const auto from = static_cast<std::size_t>(served_);
            std::ranges::copy(prefix_.substr(from, static_cast<std::size_t>(given)), out);
        }
        remaining_ -= given;
        served_ += given;
        return static_cast<std::streamsize>(given);
    }

private:
    std::uintmax_t remaining_;
    std::string_view prefix_;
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
    write_bytes(dir.file("ok.nex"), "const answer = 42\n");

    const nex::CheckRun result = run({"check", dir.file("ok.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "");
}

TEST(CheckCommand, ValidFileWritesTheEmptyDocumentInJsonMode) {
    const TempDirectory dir;
    write_bytes(dir.file("ok.nex"), "const answer = 42\n");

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
    write_bytes(dir.file("long.nex"), "//" + std::string(kVeryLongLineLength - 2U, 'a') + "\n");

    const nex::CheckRun result = run({"check", dir.file("long.nex")});

    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "");
}

TEST(CheckCommand, InvalidByteAtTheEndOfAVeryLongLineGivesItsColumn) {
    const TempDirectory dir;
    const std::string path = dir.file("long.nex");
    write_bytes(path, "//" + std::string(kVeryLongLineLength - 2U, 'a') + "\xFF\n");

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

TEST(CheckCommand, DirectoryWithoutManifestOrSrcIsNx0003) {
    const TempDirectory dir;
    const std::string folder = dir.file("folder");
    ASSERT_TRUE(fs::create_directory(folder));

    const nex::CheckRun text = run({"check", folder});
    const nex::CheckRun json = run({"check", "--json", folder});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with("error[NX0003]: ")) << text.err;
    EXPECT_EQ(json.status, 1);
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    const nlohmann::json& diagnostic = document.at("diagnostics").at(0);
    EXPECT_EQ(diagnostic.at("code").get<std::string>(), "NX0003");
    EXPECT_EQ(diagnostic.at("location").at("path").get<std::string>(), folder);
    EXPECT_TRUE(diagnostic.at("location").at("range").is_null());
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
    write_bytes(path, "// \xE2( = 1\n");

    const nex::CheckRun text = run({"check", path});
    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, malformed_text(path));
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out, malformed_document(json_string(path), 3, 4));
}

TEST(CheckCommand, InvalidUtf8AfterAByteOrderMarkCountsTheMarkInTheOffset) {
    const TempDirectory dir;
    const std::string path = dir.file("bom.nex");
    write_bytes(path, "\xEF\xBB\xBF"
                      "// \xE2( = 1\n");

    const nex::CheckRun text = run({"check", path});
    const nex::CheckRun json = run({"check", "--json", path});

    EXPECT_EQ(text.err, malformed_text(path));
    EXPECT_EQ(json.out, malformed_document(json_string(path), 6, 4));
}

// The size of one read chunk of read_bounded.
constexpr std::size_t kReadChunk = 64UZ * 1024UZ;

TEST(CheckCommand, IllFormedSequenceAcrossTheReadChunkBoundaryIsReportedAtItsLeadByte) {
    const TempDirectory dir;
    const std::string path = dir.file("chunk.nex");

    // E2 82 and a '(' that breaks the sequence: the chunk ends before the 82 or before the '('.
    for (const std::size_t lead : {kReadChunk - 2U, kReadChunk - 1U}) {
        SCOPED_TRACE(lead);
        write_bytes(path, "//" + std::string(lead - 2U, 'a') + "\xE2\x82(\n");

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
        write_bytes(path, std::format("//{}{}\n", std::string(kReadChunk - 3U, 'a'), sequence));

        const nex::CheckRun json = run({"check", "--json", path});

        EXPECT_EQ(json.status, 0);
        EXPECT_EQ(json.out, kEmptyDocument);
    }
}

TEST(CheckCommand, OnlyTheFirstInvalidByteIsReported) {
    const TempDirectory dir;
    const std::string path = dir.file("two.nex");
    write_bytes(path, "// \xE2( = \xFF\n");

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
              3U);
}

TEST(CheckCommand, TextModeNeverWritesStandardOutputAndJsonModeNeverWritesStandardError) {
    const TempDirectory dir;
    write_bytes(dir.file("ok.nex"), "const answer = 42\n");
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
        {.arguments = {"check", "--json", "--emit=deps", "f.nex"},
         .reason = "--emit cannot be used with --json"},
        {.arguments = {"check", "--emit=interface", "--json", "f.nex"},
         .reason = "--emit cannot be used with --json"},
        {.arguments = {"check", "--json", "--emit=ir", "f.nex"},
         .reason = "--emit cannot be used with --json"},
        {.arguments = {"check", "--emit=ast", "f.nex"},
         .reason = "invalid value for --emit: 'ast'"},
        {.arguments = {"check", "--emit=", "f.nex"}, .reason = "invalid value for --emit: ''"},
        {.arguments = {"check", "--emit=deps", "--emit=deps", "f.nex"},
         .reason = "--emit given more than once"},
        {.arguments = {"check", "--emit=deps", "--emit=interface", "f.nex"},
         .reason = "--emit given more than once"},
        {.arguments = {"check", "f.nex", "--emit=deps"},
         .reason = "--emit must come before the file"},
        {.arguments = {"check", "--emit", "deps", "f.nex"}, .reason = "unknown option '--emit'"},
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
    write_bytes(path, "const x=1\n");  // 10 bytes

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
    VirtualText text_buffer{kSize, "//"};
    std::istream text_input{&text_buffer};
    VirtualText json_vec{kSize, "//"};
    std::istream json_input{&json_vec};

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
    const std::string bytes = "// \xE2( = 1\n";
    std::istringstream text_input{bytes};
    std::istringstream json_input{bytes};

    const nex::CheckRun text = nex::check_stream("bad.nex", text_input, bytes.size(), 100, false);
    const nex::CheckRun json = nex::check_stream("bad.nex", json_input, bytes.size(), 100, true);

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, malformed_text("bad.nex"));
    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out, malformed_document(json_string("bad.nex"), 3, 4));
}

// What one diagnostic of a document says about where it is: its code, its start offset and the line
// and column of that start.
struct Found {
    std::string code;
    std::size_t offset{};
    std::size_t line{};
    std::size_t column{};

    friend bool operator==(const Found&, const Found&) = default;
};

// The diagnostics of a JSON document in the order the document lists them, or none when the text
// is not a document. A test that expects diagnostics fails on the comparison, and a test that
// expects none also compares the whole document.
[[nodiscard]] std::vector<Found> found_in(std::string_view document_text) {
    const nlohmann::json document = parse_document(document_text);
    std::vector<Found> found;
    if (document.is_discarded()) {
        return found;
    }
    const nlohmann::json& diagnostics = document.at("diagnostics");
    found.reserve(diagnostics.size());
    for (const nlohmann::json& diagnostic : diagnostics) {
        const nlohmann::json& start = diagnostic.at("location").at("range").at("start");
        found.push_back(Found{.code = diagnostic.at("code").get<std::string>(),
                              .offset = start.at("offset").get<std::size_t>(),
                              .line = start.at("line").get<std::size_t>(),
                              .column = start.at("column").get<std::size_t>()});
    }
    return found;
}

// Checks the source text as the file t.nex, through a stream, in the given form.
[[nodiscard]] nex::CheckRun check_source(std::string_view source, bool json) {
    std::istringstream input{std::string{source}};
    return nex::check_stream("t.nex", input, source.size(), nex::kSourceSizeLimit, json);
}

TEST(CheckCommand, ValidProgramGivesNoDiagnosticInBothForms) {
    constexpr std::string_view kSource{"const a = 1\nfn g() { }\nfn f() {\n    g()\n}\n"};

    const nex::CheckRun text = check_source(kSource, false);
    const nex::CheckRun json = check_source(kSource, true);

    EXPECT_EQ(text.status, 0);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, "");
    EXPECT_EQ(json.status, 0);
    EXPECT_EQ(json.out, kEmptyDocument);
    EXPECT_EQ(json.err, "");
}

TEST(CheckCommand, UnresolvedNameInAFileIsNx0301) {
    const nex::CheckRun json = check_source("fn f() {\n    g()\n}\n", true);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(found_in(json.out),
              (std::vector<Found>{{.code = "NX0301", .offset = 13, .line = 2, .column = 5}}));
}

// A file on its own is a package of one module (D2): it can import std.fs and nothing else.
TEST(CheckCommand, StandaloneFileImportsOnlyStd) {
    const nex::CheckRun other = check_source("import other\n", true);
    const nex::CheckRun library = check_source("import std.fs.{File}\n", true);

    EXPECT_EQ(other.status, 1);
    const std::vector<Found> found = found_in(other.out);
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front().code, "NX0301");
    EXPECT_EQ(found.front().line, 1U);
    EXPECT_EQ(library.status, 0);
    EXPECT_EQ(library.out, kEmptyDocument);
}

TEST(CheckCommand, TypeErrorIsNx0401WithExitOneAndNoEmittedForm) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), "struct C { x: Option<C> }\n");

    const nex::CheckRun json = run({"check", "--json", dir.file("t.nex")});
    const nex::CheckRun emit = run({"check", "--emit=interface", dir.file("t.nex")});

    EXPECT_EQ(json.status, 1);
    const std::vector<Found> found = found_in(json.out);
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front().code, "NX0401");
    EXPECT_EQ(found.front().line, 1U);
    EXPECT_EQ(emit.status, 1);
    EXPECT_EQ(emit.out, "");
    EXPECT_TRUE(emit.err.starts_with("error[NX0401]: ")) << emit.err;
}

// The interface says `from static` where it is written, and no origin where there is none.
TEST(CheckCommand, TheInterfaceSaysFromStatic) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), "pub fn kind(a: View<u8>) -> str from static => \"k\"\n"
                                   "pub fn name() -> str => \"n\"\n"
                                   "pub interface I { fn tag() -> str from static }\n"
                                   "pub struct S { pub fn m() -> str from static => \"m\" }\n"
                                   "impl I for S { pub fn tag() -> str from static => \"t\" }\n");

    const nex::CheckRun emit = run({"check", "--emit=interface", dir.file("t.nex")});

    EXPECT_EQ(emit.status, 0);
    EXPECT_EQ(emit.out, "module t\n"
                        "  pub fn kind(a: View<u8>) -> str from static\n"
                        "  pub fn name() -> str\n"
                        "  pub interface I\n"
                        "    fn tag() -> str from static\n"
                        "  pub struct S\n"
                        "    pub fn m() -> str from static\n"
                        "  impl t.I for t.S\n"
                        "    pub fn tag() -> str from static\n");
}

// A caller depends on the block, and not on what is in it (ADR 0057, question 3).
TEST(CheckCommand, TheInterfaceSaysThatAStructHasADropBlock) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), "pub struct S {\n"
                                   "    pub n: u8\n"
                                   "    m: u8\n"
                                   "    drop { m = 0 }\n"
                                   "    pub fn f() { }\n"
                                   "}\n"
                                   "struct Hidden { drop { } }\n");

    const nex::CheckRun emit = run({"check", "--emit=interface", dir.file("t.nex")});

    EXPECT_EQ(emit.status, 0);
    EXPECT_EQ(emit.out, "module t\n"
                        "  pub struct S\n"
                        "    pub n: u8\n"
                        "    drop\n"
                        "    pub fn f() -> void\n");
}

// A checker diagnostic with a related location: the place where the generic drops its parameter.
TEST(CheckCommand, ResultThroughATypeParameterIsNx0501WithTheDropAsARelatedLocation) {
    constexpr std::string_view kSource{"import std.fs.{File, IoError}\n"
                                       "fn sink<T>(take value: T) {\n"
                                       "}\n"
                                       "fn example(take file: File) {\n"
                                       "    sink(file.close())\n"
                                       "}\n"};

    const nex::CheckRun json = check_source(kSource, true);
    const nex::CheckRun text = check_source(kSource, false);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    const nlohmann::json& diagnostics = document.at("diagnostics");
    ASSERT_EQ(diagnostics.size(), 1U);
    const nlohmann::json& found = diagnostics.front();
    EXPECT_EQ(found.at("code"), "NX0501");
    EXPECT_EQ(found.at("location").at("range").at("start").at("line"), 5);
    ASSERT_EQ(found.at("related").size(), 1U);
    const nlohmann::json& related = found.at("related").front();
    EXPECT_EQ(related.at("location").at("range").at("start").at("line"), 3);
    EXPECT_EQ(related.at("location").at("range").at("start").at("column"), 1);
    EXPECT_FALSE(related.at("message").get<std::string>().empty());

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with("error[NX0501]: ")) << text.err;
    EXPECT_NE(text.err.find("--> t.nex:5:5"), std::string::npos) << text.err;
    EXPECT_NE(text.err.find("note: "), std::string::npos) << text.err;
    EXPECT_NE(text.err.find("--> t.nex:3:1"), std::string::npos) << text.err;
}

// ----- The edit marker of a call argument (ADR 0054) -----

// The codes of a JSON document, each with the text of its source from where it starts.
[[nodiscard]] std::vector<std::string> marked_findings(std::string_view source) {
    std::vector<std::string> findings;
    for (const Found& found : found_in(check_source(source, true).out)) {
        const std::string_view rest = source.substr(found.offset);
        findings.push_back(
            std::format("{} {}", found.code, rest.substr(0, rest.find_first_of(",)\n"))));
    }
    return findings;
}

// Each source has one marked argument whose parameter is not `edit`, and it is named `marked`.
TEST(CheckCommand, AMarkerOnAnArgumentThatIsNotLentForChangeIsNx0212) {
    for (const std::string_view source : {
             // A declared function, a method and a signature of an interface.
             "fn g(read a: u32) { }\nfn f(marked: u32) { g(edit marked) }\n",
             "struct S { fn m(a: u32) { } }\nfn f(s: S, marked: u32) { s.m(edit marked) }\n",
             "struct S { static fn m(a: u32) { } }\nfn f(marked: u32) { S.m(edit marked) }\n",
             "interface I { fn m(a: u32) }\n"
             "fn f<T: I>(t: T, marked: u32) { t.m(edit marked) }\n",
             // Generic: a function, a method of a generic struct and one of a built-in type.
             "fn g<T>(a: T) { }\nfn f(marked: u32) { g(edit marked) }\n",
             "struct B<T> { v: T\n    fn m(a: T) { } }\n"
             "fn f(b: B<u32>, marked: u32) { b.m(edit marked) }\n",
             "fn f(edit v: Vec<u32>, marked: u32) throws(AllocError) "
             "{ v.push(edit marked)? }\n",
             // Cases, of a built-in type, of an enum and written with a dot.
             "fn f(marked: u32) { let a: Result<u32, u8> = .ok(edit marked)\n    _ = a }\n",
             "fn f(marked: u32) { let a: Option<u32> = Option.some(edit marked)\n    _ = a }\n",
             "enum E { one(u32) }\nfn f(marked: u32) { _ = E.one(edit marked) }\n",
             "enum E<T> { one(T) }\nfn f(marked: u32) { _ = E.one(edit marked) }\n",
             "enum E { one(u32) }\n"
             "fn f(marked: u32) throws(E) { throw .one(edit marked) }\n",
             // The callers that are no function.
             "fn f(marked: str) { print(edit marked) }\n",
             "test \"t\" { let marked: u32 = 1\n    expect.equal(1, edit marked) }\n",
             "test \"t\" { let marked: Result<u8, u8> = .err(1)\n"
             "    expect.error(edit marked, 1) }\n",
             "test \"t\" { let marked: u8 = 1\n    let r: Result<u8, u8> = .err(1)\n"
             "    expect.error(r, edit marked) }\n",
             // Calls that are not statements of a function: constants, a length, a field default.
             "const marked: u8 = 1\nconst wide = u32(edit marked)\n",
             "const marked: u8 = 1\nfn f(a: [u8; usize(edit marked)]) { }\n",
             "const marked: u8 = 1\nstruct S { a: u32 = u32(edit marked) }\n",
             // Calls inside a struct literal and inside an argument.
             "struct S { a: u32 }\n"
             "fn f(marked: u8) { let s = S { a: u32(edit marked) }\n    _ = s.a }\n",
             "fn g(a: u32) { }\nfn f(marked: u8) { g(u32(edit marked)) }\n",
         }) {
        EXPECT_EQ(marked_findings(source), std::vector<std::string>{"NX0212 marked"}) << source;
    }
}

TEST(CheckCommand, AnEditParameterTakesAnArgumentMarkedOrNot) {
    for (const std::string_view source : {
             "fn fill(edit dst: Vec<u8>, src: View<u8>) { }\n"
             "fn run(edit out: Vec<u8>, src: View<u8>) {\n"
             "    fill(edit out, src)\n    fill(out, src)\n}\n",
             // A ViewMut is formed from the argument.
             "fn zero(edit dst: ViewMut<u8>) { }\n"
             "fn f(edit v: Vec<u8>) { zero(edit v)\n    zero(edit v[1..]) }\n",
             "fn g<T>(edit a: T) { }\nfn f(edit a: u32) { g(edit a)\n    g(a) }\n",
             "struct S { fn m(edit a: u32) { } }\n"
             "fn f(s: S, edit a: u32) { s.m(edit a) }\n",
             "interface I { fn m(edit a: u32) }\n"
             "fn f<T: I>(t: T, edit a: u32) { t.m(edit a) }\n",
             "struct S { n: u32\n    edit fn m() { g(edit self) } }\nfn g(edit s: S) { }\n",
         }) {
        EXPECT_EQ(marked_findings(source), std::vector<std::string>{}) << source;
    }
}

// Nothing is said about a marker where no parameter is known for it.
TEST(CheckCommand, AMarkerIsNotReportedForAnUnknownCalleeOrAWrongCount) {
    struct Row {
        std::string_view source;
        std::string_view code;
    };

    for (const Row& row : {
             Row{.source = "fn f(a: u32) { missing(edit a) }\n", .code = "NX0301"},
             Row{.source = "fn g() { }\nfn f(a: u32) { g(edit a) }\n", .code = "NX0401"},
             Row{.source = "fn f(a: u8) { _ = u32(edit a, edit a) }\n", .code = "NX0403"},
             Row{.source = "fn f(a: u32) { a(edit a) }\n", .code = "NX0401"},
             Row{.source = "test \"t\" { let a: u8 = 1\n    expect.equal(edit a) }\n",
                 .code = "NX0401"},
         }) {
        const std::vector<Found> found = found_in(check_source(row.source, true).out);
        ASSERT_EQ(found.size(), 1U) << row.source;
        EXPECT_EQ(found.front().code, row.code) << row.source;
    }
}

TEST(CheckCommand, TheNx0212MessageNamesTheArgumentAndWhatIsCalled) {
    const nex::CheckRun declared =
        check_source("fn append(edit dst: Vec<u8>, src: View<u8>) { }\n"
                     "fn f(edit out: Vec<u8>, x: View<u8>) { append(edit out, edit x) }\n",
                     false);
    const nex::CheckRun built_in = check_source("fn f(a: u32) { print(edit a) }\n", false);

    EXPECT_TRUE(declared.err.starts_with(
        "error[NX0212]: `x` is not lent for change here: parameter `src` of `append` is `read`\n"))
        << declared.err;
    EXPECT_TRUE(built_in.err.starts_with(
        "error[NX0212]: `a` is not lent for change here: `print` takes no `edit` argument\n"))
        << built_in.err;
}

// Spaces stand where the unmarked program has no word, so the positions are equal too.
TEST(CheckCommand, TheMarkerChangesNothingThatIsEmitted) {
    constexpr std::string_view kHead{"fn set(edit dst: u32, src: u32) { dst = src }\n"
                                     "fn run(edit out: u32, src: u32) {\n    set("};
    const TempDirectory dir;
    for (const std::string_view form : {"--emit=cfg", "--emit=ir"}) {
        write_bytes(dir.file("t.nex"), std::format("{}edit out, src)\n}}\n", kHead));
        const nex::CheckRun marked = run({"check", form, dir.file("t.nex")});
        write_bytes(dir.file("t.nex"), std::format("{}     out, src)\n}}\n", kHead));
        const nex::CheckRun unmarked = run({"check", form, dir.file("t.nex")});

        EXPECT_EQ(marked.status, 0) << form << marked.err;
        EXPECT_EQ(unmarked.status, 0) << form << unmarked.err;
        EXPECT_NE(marked.out, "") << form;
        EXPECT_EQ(marked.out, unmarked.out) << form;
    }
}

// ----- The take marker of a call argument (ADR 0058) -----

constexpr std::string_view kTakers{"fn destroy(take data: Vec<u8>) { }\n"
                                   "fn pair(take n: u32, m: u32) { }\n"
                                   "fn peek(data: Vec<u8>) { }\n"};

// The findings of a program that follows kTakers, each with the text of its argument.
[[nodiscard]] std::vector<std::string> take_findings(std::string_view body) {
    return marked_findings(std::format("{}{}", kTakers, body));
}

// Each source has one argument, named marked, that needs the word or must not have it.
TEST(CheckCommand, AMissingOrWrongTakeMarkerIsNx0212) {
    for (
        const std::string_view body : {
            // A named value that is not Copy needs the word, in any parentheses.
            "fn f(take marked: Vec<u8>) { destroy(marked) }\n",
            "fn f(take marked: Vec<u8>) { destroy((marked)) }\n",
            "struct S { v: Vec<u8> }\nfn f(take marked: S) { destroy(marked.v) }\n",
            R"(fn f(edit v: Vec<Vec<u8>>, take marked: Vec<u8>) throws(AllocError) { v.push(marked)? }
)",
            "fn keep<T>(take x: T) { }\nfn f<T>(take marked: T) { keep(marked) }\n",
            "struct S { take fn m() { end(self) } }\nfn end(take s: S) { }\n",
            // Not on a Copy value or on a value with no name.
            "fn f(marked: u32) { pair(take marked, 1) }\n",
            "fn marked_of() -> u32 { return 1 }\nfn f() { pair(take marked_of(), 1) }\n",
            // Not where the parameter does not take, or there is no parameter with a mode.
            "fn f(take marked: Vec<u8>) { peek(take marked) }\n",
            "fn f(take marked: Vec<u8>) { let a = Option.some(take marked)\n    _ = a }\n",
            "fn f(marked: u32) { print(take marked) }\n",
        }) {
        const std::vector<std::string> found = take_findings(body);
        ASSERT_EQ(found.size(), 1U) << body;
        EXPECT_TRUE(found.front().starts_with("NX0212 marked") ||
                    found.front().starts_with("NX0212 (marked") ||
                    found.front().starts_with("NX0212 self"))
            << body << found.front();
    }
}

TEST(CheckCommand, ATakeMarkerIsRequiredOnlyForANamedValueThatIsNotCopy) {
    for (const std::string_view body : {
             "fn f(take a: Vec<u8>) { destroy(take a) }\n",
             R"(fn make() -> Vec<u8> { return Vec.new() }
fn f() { destroy(make())
    destroy(Vec.new()) }
)",
             "fn f(n: u32) { pair(n, n) }\n",
             "fn unwrap(take r: Result<Vec<u8>, u8>) throws(u8) { destroy(r?) }\n",
             "struct S { v: Vec<u8> }\nfn f(take s: S) { destroy(take s.v) }\n",
             "fn keep<T>(take x: T) { }\nfn f<T>(take value: T) { keep(take value) }\n",
             "fn keep<T>(take x: T) { }\nfn f<T: Copy>(value: T) { keep(value) }\n",
             // A name that is the word stays a name.
             "fn take(a: u32) -> u32 { return a }\nfn f() { pair(take(1), take(2)) }\n",
             "fn f(take: u32) { pair(take, take) }\n",
             "struct S { take: u32 }\nfn f(s: S) { pair(s.take, 1) }\n",
         }) {
        EXPECT_EQ(take_findings(body), std::vector<std::string>{}) << body;
    }
}

// The marker does not stand in for the move rules.
TEST(CheckCommand, AMarkedValueThatCannotBeMovedIsStillNx0211) {
    const std::vector<std::string> found = take_findings("fn f(a: Vec<u8>) { destroy(take a) }\n");
    ASSERT_EQ(found.size(), 1U);
    EXPECT_TRUE(found.front().starts_with("NX0211")) << found.front();
}

// Writing the word would not help, so the move rule is what is reported, with and without it
// (ADR 0058, ruling 7 as amended).
TEST(CheckCommand, AnArgumentThatCanNeverBeMovedIsAMoveErrorWithOrWithoutTake) {
    struct Row {
        std::string_view before;
        std::string_view after;  // `take ` or nothing stands between the two
        std::string_view found;
    };

    for (const Row& row : {
             Row{.before = "struct S { log: Vec<u8>\n    drop { destroy(",
                 .after = "self.log) } }\n",
                 .found = "NX0210 self.log"},
             Row{.before = "struct S { log: Vec<u8>\n    drop { destroy(",
                 .after = "log) } }\n",
                 .found = "NX0210 log"},
             Row{.before = "struct S { log: Vec<u8>\n    drop { end(",
                 .after = "self) } }\nfn end(take s: S) { }\n",
                 .found = "NX0211 self"},
             Row{.before = "struct S { log: Vec<u8>\n    drop { } }\nfn f(take s: S) { destroy(",
                 .after = "s.log) }\n",
                 .found = "NX0210 s.log"},
             Row{.before = "struct S { log: Vec<u8>\n    drop { }\n    take fn m() { destroy(",
                 .after = "log) } }\n",
                 .found = "NX0210 log"},
             Row{.before = "struct S<T> { log: T\n    drop { } }\n"
                           "fn f(take a: S<Vec<u8>>) { let s = a\n    destroy(",
                 .after = "s.log) }\n",
                 .found = "NX0210 s.log"},
             Row{.before = "fn f(a: Vec<u8>) { destroy(", .after = "a) }\n", .found = "NX0211 a"},
             Row{.before = "fn f(edit a: Vec<u8>) { destroy(",
                 .after = "a) }\n",
                 .found = "NX0211 a"},
             Row{.before = "struct S { log: Vec<u8> }\nfn f(s: S) { destroy(",
                 .after = "s.log) }\n",
                 .found = "NX0210 s.log"},
             Row{.before = "struct S { log: Vec<u8>\n    fn m() { destroy(",
                 .after = "self.log) } }\n",
                 .found = "NX0210 self.log"},
             Row{.before = "struct S { log: Vec<u8>\n    edit fn m() { end(",
                 .after = "self) } }\nfn end(take s: S) { }\n",
                 .found = "NX0211 self"},
             Row{.before = "fn f(take a: Option<Vec<u8>>) { match a { .some(x) => destroy(",
                 .after = "x), .none => { } } }\n",
                 .found = "NX0211 x"},
             Row{.before = "fn f(edit a: Option<Vec<u8>>) { match edit a { .some(x) => destroy(",
                 .after = "x), .none => { } } }\n",
                 .found = "NX0211 x"},
             Row{.before = "fn f(take a: Vec<Vec<u8>>) { destroy(",
                 .after = "a[0]) }\n",
                 .found = "NX0211 a[0]"},
             Row{.before = "struct S { log: Vec<u8> }\nfn f(take a: Vec<S>) { destroy(",
                 .after = "a[0].log) }\n",
                 .found = "NX0210 a[0].log"},
             Row{.before = "struct I { v: Vec<u8> }\nstruct O { i: I }\n"
                           "fn f(take o: O) { destroy(",
                 .after = "o.i.v) }\n",
                 .found = "NX0210 o.i.v"},
             Row{.before = "fn keep<T>(take x: T) { }\nfn f<T>(a: T) { keep(",
                 .after = "a) }\n",
                 .found = "NX0211 a"},
         }) {
        for (const std::string_view word : {"", "take "}) {
            const std::string body = std::format("{}{}{}", row.before, word, row.after);
            EXPECT_EQ(take_findings(body), std::vector<std::string>{std::string{row.found}})
                << body;
        }
    }
}

// A match edit lends whatever it is given, a temporary too, which is a mistake of its own.
TEST(CheckCommand, WhatAMatchEditLendsGetsNoAdviceToTakeIt) {
    for (const std::string_view word : {"", "take "}) {
        EXPECT_EQ(take_findings(std::format("fn make() -> Option<Vec<u8>> {{ return .none }}\n"
                                            "fn f() {{ match edit make() {{ "
                                            ".some(x) => destroy({}x), .none => {{ }} }} }}\n",
                                            word)),
                  (std::vector<std::string>{"NX0207 make(", "NX0211 x"}));
    }
}

// What the arm or the function owns can be moved, so the word is still what is missing.
TEST(CheckCommand, AnArgumentThatCanBeMovedStillNeedsTake) {
    for (
        const std::string_view body : {
            "fn f(take a: Option<Vec<u8>>) { match take a { .some(x) => destroy(x), "
            ".none => { } } }\n",
            "fn make() -> Option<Vec<u8>> { return .none }\n"
            "fn f() { match make() { .some(x) => destroy(x), .none => { } } }\n",
            "fn f(take a: Vec<u8>) { let x = a\n    destroy(x) }\n",
            "struct D { n: u32\n    drop { } }\nfn end(take d: D) { }\nfn f(take x: D) { end(x) }\n",
        }) {
        EXPECT_EQ(take_findings(body), std::vector<std::string>{"NX0212 x"}) << body;
    }
}

// The ownership rules run on a program with no type error, so the move is reported once the other
// mistake is gone. No advice that cannot work is given meanwhile.
TEST(CheckCommand, AnArgumentThatCanNeverBeMovedGivesNoAdviceBesideATypeError) {
    EXPECT_EQ(take_findings("fn f(a: Vec<u8>) { let n: u32 = true\n    destroy(a) }\n"),
              std::vector<std::string>{"NX0401 true"});
}

TEST(CheckCommand, ATakeMarkerStartsAnArgumentAndNothingElse) {
    const std::vector<std::string> found =
        take_findings("fn f(take b: Vec<u8>) { destroy((take b)) }\n");
    ASSERT_FALSE(found.empty());
    EXPECT_TRUE(found.front().starts_with("NX0102")) << found.front();
}

TEST(CheckCommand, TheTakeMarkerMessagesSayWhatToType) {
    const nex::CheckRun missing = check_source(
        std::format("{}fn f(take packet: Vec<u8>) {{ destroy(packet) }}\n", kTakers), false);
    const nex::CheckRun copied =
        check_source(std::format("{}fn f(n: u32) {{ pair(take n, 1) }}\n", kTakers), false);

    EXPECT_TRUE(missing.err.starts_with(
        "error[NX0212]: write `take packet`: `destroy` takes ownership of `data`, so `packet` cannot be used after this call\n"))
        << missing.err;
    EXPECT_TRUE(copied.err.starts_with(
        "error[NX0212]: remove `take`: `n` is `u32`, which is copied, so `n` stays usable\n"))
        << copied.err;
}

// `take (packet)` would call a function named `take`, so the message drops the parentheses.
TEST(CheckCommand, TheMessageForAParenthesizedArgumentDropsTheParentheses) {
    const nex::CheckRun missing = check_source(
        std::format("{}fn f(take packet: Vec<u8>) {{ destroy(((packet))) }}\n", kTakers), false);

    EXPECT_TRUE(missing.err.starts_with("error[NX0212]: write `take packet`: ")) << missing.err;
}

// One mistake, one report: the wrong word is also the missing `edit`.
TEST(CheckCommand, ATakeMarkerOnThePlaceOfReplaceIsOneReport) {
    const std::vector<std::string> found =
        marked_findings("fn f(edit v: u32) { _ = replace(take v, 1) }\n");

    EXPECT_EQ(found, std::vector<std::string>{"NX0212 v"});
}

TEST(CheckCommand, AMissingTakeMarkerHidesNoOtherErrorOfAGenericCall) {
    const std::vector<std::string> found =
        take_findings("fn only<T: Copy>(take x: Vec<u8>, y: T) { }\n"
                      "fn f(take a: Vec<u8>, take b: Vec<u8>) { only(a, b) }\n");

    ASSERT_EQ(found.size(), 2U);
    EXPECT_TRUE(found.front().starts_with("NX0212") || found.back().starts_with("NX0212"));
    EXPECT_TRUE(found.front().starts_with("NX06") || found.back().starts_with("NX06"));
}

TEST(CheckCommand, ATakeMarkerIsCheckedWhereverANameIsPassed) {
    for (
        const std::string_view body : {
            "fn f(edit v: Vec<Vec<u8>>, take marked: Vec<u8>) throws(AllocError) "
            "{ v.insert(0, marked)? }\n",
            "fn f(edit v: Vec<Vec<u8>>, take marked: Vec<u8>) { v.push_reserved(marked) }\n",
            "fn f(take held: Option<Vec<u8>>) { match take held { .some(marked) => destroy(marked), "
            ".none => { } } }\n",
            "fn f(edit v: Vec<Vec<u8>>) { for marked in u32(0)..u32(1) { pair(take marked, 1) } }\n",
            "struct S { marked: Vec<u8>\n    take fn m() { destroy(marked) } }\n",
        }) {
        const std::vector<std::string> found = take_findings(body);
        ASSERT_FALSE(found.empty()) << body;
        EXPECT_TRUE(found.front().starts_with("NX0212 marked")) << body << found.front();
    }
}

// The suggestion must be text that marks: a name or `self` follows the word.
TEST(CheckCommand, TheSuggestionNeverStartsWithAParenthesis) {
    const nex::CheckRun missing = check_source(
        std::format("{}struct S {{ v: Vec<u8> }}\nfn f(take s: S) {{ destroy((s).v) }}\n", kTakers),
        false);

    EXPECT_EQ(missing.err.find("take ("), std::string::npos) << missing.err;
    EXPECT_NE(missing.err.find("write `take` before"), std::string::npos) << missing.err;
}

// A constant stays usable, so it is written bare, and the message says what it is.
TEST(CheckCommand, AConstantIsPassedWithoutTake) {
    const std::string_view head{"const table: [u8; 2] = [1, 2]\nfn eat(take a: [u8; 2]) { }\n"};
    EXPECT_EQ(marked_findings(std::format("{}fn f() {{ eat(table) }}\n", head)),
              std::vector<std::string>{});
    const nex::CheckRun marked =
        check_source(std::format("{}fn f() {{ eat(take table) }}\n", head), false);

    EXPECT_NE(marked.err.find("`table` is a constant, which stays usable"), std::string::npos)
        << marked.err;
}

// What is partly unknown has its own error, and nothing is said about the marker.
TEST(CheckCommand, ATakeMarkerOnAPartlyUnknownTypeIsNotReported) {
    const std::vector<std::string> found =
        take_findings("fn keep<T>(take x: T) { }\n"
                      "fn f() { let a: Option<Missing> = .none\n    keep(take a) }\n");

    ASSERT_EQ(found.size(), 1U);
    EXPECT_TRUE(found.front().starts_with("NX0301")) << found.front();
}

TEST(CheckCommand, TheTakeMarkerChangesNothingThatIsEmitted) {
    constexpr std::string_view kHead{"fn destroy(take data: Vec<u8>) { }\n"
                                     "fn run(take a: Vec<u8>) {\n    destroy("};
    const TempDirectory dir;
    for (const std::string_view form : {"--emit=cfg", "--emit=ir"}) {
        write_bytes(dir.file("t.nex"), std::format("{}take a)\n}}\n", kHead));
        const nex::CheckRun marked = run({"check", form, dir.file("t.nex")});
        EXPECT_EQ(marked.status, 0) << form << marked.err;
        EXPECT_NE(marked.out, "") << form;
    }
}

// The graphs are text for people: the functions in order, with spans, work counts and dependencies.
TEST(CheckCommand, EmitsTheGraphs) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), "fn one() -> u8 {\n    return 1\n}\n");
    write_bytes(dir.file("bad.nex"), "fn one() -> u8 {\n    return true\n}\n");

    const nex::CheckRun made = run({"check", "--emit=cfg", dir.file("t.nex")});
    const nex::CheckRun refused = run({"check", "--emit=cfg", dir.file("bad.nex")});
    const nex::CheckRun both = run({"check", "--json", "--emit=cfg", dir.file("t.nex")});

    EXPECT_EQ(made.status, 0);
    EXPECT_EQ(made.err, "");
    EXPECT_EQ(made.out, "fn t.one @1:1\n"
                        "  local $ret: u8 @1:4\n"
                        "b0:\n"
                        "  %1: u8 = const 1 @2:12\n"
                        "  init $ret = %1 @2:5\n"
                        "  jump c1 @2:5\n"
                        "c1:\n"
                        "  return @2:5\n"
                        "work: nodes 3, blocks 2, instructions 2, temporaries 1\n"
                        "uses: none\n");
    EXPECT_EQ(refused.status, 1);
    EXPECT_EQ(refused.out, "");
    EXPECT_TRUE(refused.err.starts_with("error[NX0504]: ")) << refused.err;
    EXPECT_EQ(both.status, 2);
    EXPECT_EQ(both.out, "");
    EXPECT_EQ(both.err, std::format("nex: --emit cannot be used with --json\n{}", kUsageLine));
}

// A program with no name or type error that uses a value after it moved: once in the first
// function, and once in the second.
constexpr std::string_view kMovedTwice{"fn consume(take packet: Vec<u8>) { }\n"
                                       "fn first(take a: Vec<u8>) {\n"
                                       "    consume(take a)\n"
                                       "    consume(take a)\n"
                                       "}\n"
                                       "fn second(take b: Vec<u8>) {\n"
                                       "    consume(take b)\n"
                                       "    consume(take b)\n"
                                       "}\n"};

TEST(CheckCommand, UseAfterMoveIsNx0203WithTheMoveAsARelatedLocation) {
    const std::string source{kMovedTwice.substr(0, kMovedTwice.find("fn second"))};

    const nex::CheckRun json = check_source(source, true);
    const nex::CheckRun text = check_source(source, false);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    const nlohmann::json document = parse_document(json.out);
    ASSERT_FALSE(document.is_discarded());
    const nlohmann::json& diagnostics = document.at("diagnostics");
    ASSERT_EQ(diagnostics.size(), 1U);
    const nlohmann::json& found = diagnostics.front();
    EXPECT_EQ(found.at("code"), "NX0203");
    EXPECT_EQ(found.at("severity"), "error");
    EXPECT_EQ(found.at("location").at("range").at("start").at("line"), 4);
    ASSERT_EQ(found.at("related").size(), 1U);
    EXPECT_EQ(found.at("related").front().at("location").at("range").at("start").at("line"), 3);

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_TRUE(text.err.starts_with("error[NX0203]: ")) << text.err;
    EXPECT_NE(text.err.find("--> t.nex:4:"), std::string::npos) << text.err;
    EXPECT_NE(text.err.find("note: "), std::string::npos) << text.err;
    EXPECT_NE(text.err.find("--> t.nex:3:"), std::string::npos) << text.err;
}

// An ownership error comes before every printed form, also one that needs no graph.
TEST(CheckCommand, UseAfterMoveIsReportedInPlaceOfAnEmittedForm) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), kMovedTwice);

    for (const std::string_view form : {"--emit=interface", "--emit=cfg", "--emit=ir"}) {
        const nex::CheckRun emit = run({"check", form, dir.file("t.nex")});

        EXPECT_EQ(emit.status, 1) << form;
        EXPECT_EQ(emit.out, "") << form;
        EXPECT_TRUE(emit.err.starts_with("error[NX0203]: ")) << form << "\n" << emit.err;
    }
}

// The whole text, worked out by hand. The value of the constant is there only because this form
// asks the analysis to keep it.
TEST(CheckCommand, EmitsTheIr) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), "const limit: u8 = 7\nfn one() -> u8 {\n    return limit\n}\n");

    const nex::CheckRun first = run({"check", "--emit=ir", dir.file("t.nex")});
    const nex::CheckRun second = run({"check", "--emit=ir", dir.file("t.nex")});

    EXPECT_EQ(first.status, 0);
    EXPECT_EQ(first.err, "");
    EXPECT_EQ(first.out, "fn t.one() -> u8\n"
                         "  result %0: u8\n"
                         "  slot %1: u8\n"
                         "b0:\n"
                         "  %1 = const 7\n"
                         "  %0 = copy %1\n"
                         "  jump b1\n"
                         "b1:\n"
                         "  return\n");
    EXPECT_EQ(second.status, first.status);
    EXPECT_EQ(second.out, first.out);
    EXPECT_EQ(second.err, first.err);
}

TEST(CheckCommand, APackageWithAnErrorPrintsNoIr) {
    struct Row {
        std::string_view source;
        std::string_view error;
    };

    const TempDirectory dir;
    for (const Row& row : std::vector<Row>{
             {.source = "fn good() { }\nfn bad( {\n", .error = "error[NX0102]: "},
             {.source = "fn good() { }\nfn bad() { missing() }\n", .error = "error[NX0301]: "},
             {.source = "fn good() { }\nfn bad() -> u8 { return true }\n",
              .error = "error[NX0504]: "},
             {.source = kMovedTwice, .error = "error[NX0203]: "},
         }) {
        write_bytes(dir.file("t.nex"), row.source);
        const nex::CheckRun emit = run({"check", "--emit=ir", dir.file("t.nex")});
        EXPECT_EQ(emit.status, 1) << row.source;
        EXPECT_EQ(emit.out, "") << row.source;
        EXPECT_TRUE(emit.err.starts_with(row.error)) << emit.err;
    }
}

// Programs that the check accepts, each with something that the lowering once had no answer for.
TEST(CheckCommand, EmitIrTakesWhatThePlainCheckAccepts) {
    const TempDirectory dir;
    for (const std::string_view source : {
             "test \"void error\" {\n    let r: Result<u8, void> = .ok(1)\n    let v = r?\n}\n",
             "fn f(a: View<u8>, x: Option<u8>) {\n"
             "    match x { _ => {}, .none => { a[0] = 3 } }\n}\n",
             "fn f(a: View<u8>) {\n    return\n    a[0] = 3\n}\n",
             "interface I { fn v() }\nimpl I for void { fn v() {} }\n"
             "fn f() { assert(true).v() }\n",
         }) {
        write_bytes(dir.file("t.nex"), std::format("{}fn quiet() {{ }}\n", source));
        const nex::CheckRun plain = run({"check", dir.file("t.nex")});
        EXPECT_EQ(plain.status, 0) << source << plain.err;
        const nex::CheckRun emit = run({"check", "--emit=ir", dir.file("t.nex")});
        EXPECT_EQ(emit.status, 0) << source;
        EXPECT_EQ(emit.err, "") << source;
        EXPECT_TRUE(emit.out.contains("fn t.quiet() -> void\nb0:\n")) << emit.out;
    }
}

// What has an IR is printed, and what has none is an error of --emit=ir alone.
TEST(CheckCommand, EmitIrReportsWhatIsNotLowered) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), "fn same<T>(take value: T) -> T {\n"
                                   "    return value\n"
                                   "}\n"
                                   "fn shout() {\n"
                                   "    print(\"hi\")\n"
                                   "}\n"
                                   "fn quiet() { }\n");

    const nex::CheckRun plain = run({"check", dir.file("t.nex")});
    const nex::CheckRun json = run({"check", "--json", dir.file("t.nex")});
    const nex::CheckRun emit = run({"check", "--emit=ir", dir.file("t.nex")});
    const nex::CheckRun limited = run({"check", "--max-errors=1", "--emit=ir", dir.file("t.nex")});

    EXPECT_EQ(plain.status, 0);
    EXPECT_EQ(plain.out, "");
    EXPECT_EQ(plain.err, "");
    EXPECT_EQ(json.status, 0);
    EXPECT_EQ(json.out, kEmptyDocument);

    constexpr std::string_view kShout{
        "error[NX1001]: a call of print is not lowered yet: a limit of this compiler, not a rule "
        "of the language\n"};
    EXPECT_EQ(emit.status, 1);
    EXPECT_EQ(emit.out, "fn t.shout() -> void (no body)\n"
                        "fn t.quiet() -> void\n"
                        "b0:\n"
                        "  jump b1\n"
                        "b1:\n"
                        "  return\n");
    EXPECT_TRUE(emit.err.starts_with("error[NX1001]: a generic function is not lowered yet"))
        << emit.err;
    EXPECT_NE(emit.err.find("t.nex:1:4\n"), std::string::npos) << emit.err;
    EXPECT_NE(emit.err.find(kShout), std::string::npos) << emit.err;
    EXPECT_NE(emit.err.find("t.nex:5:5\n"), std::string::npos) << emit.err;

    // The limit counts these errors too, and leaves the IR as it is.
    EXPECT_EQ(limited.status, 1);
    EXPECT_EQ(limited.out, emit.out);
    EXPECT_EQ(limited.err.find(kShout), std::string::npos) << limited.err;
    EXPECT_NE(limited.err.find("note[NX0105]: 1 further error was not reported"), std::string::npos)
        << limited.err;
}

// The fixture of the instance listing, as the two modules of a package: written in the order given.
void write_instance_package(const TempDirectory& dir, bool lib_first) {
    constexpr std::string_view kLib{"pub fn min<T: Ordered + Copy>(a: T, b: T) -> T {\n"
                                    "    if a < b {\n"
                                    "        return a\n"
                                    "    }\n"
                                    "    return b\n"
                                    "}\n"
                                    "pub struct Box<T: Copy> {\n"
                                    "    v: T\n"
                                    "    pub fn get() -> T {\n"
                                    "        return self.v\n"
                                    "    }\n"
                                    "}\n"};
    constexpr std::string_view kMain{"import lib.{min, Box}\n"
                                     "fn f(a: u32, b: Box<u8>) -> u8 {\n"
                                     "    _ = min(a, a)\n"
                                     "    return b.get()\n"
                                     "}\n"};
    ASSERT_TRUE(fs::create_directories(fs::path{dir.file("pkg/src")}));
    if (lib_first) {
        write_bytes(dir.file("pkg/src/lib.nex"), kLib);
        write_bytes(dir.file("pkg/src/main.nex"), kMain);
    } else {
        write_bytes(dir.file("pkg/src/main.nex"), kMain);
        write_bytes(dir.file("pkg/src/lib.nex"), kLib);
    }
}

constexpr std::string_view kInstanceLines{"fn lib.min<u32>\n"
                                          "method lib.Box<u8>.get\n"
                                          "type lib.Box<u8>\n"};

TEST(CheckCommand, EmitInstancesPrintsTheSet) {
    const TempDirectory dir;
    write_instance_package(dir, true);
    const std::string root = dir.file("pkg");

    const nex::CheckRun made = run({"check", "--emit=instances", root});
    const nex::CheckRun plain = run({"check", root});
    const nex::CheckRun both = run({"check", "--json", "--emit=instances", root});

    EXPECT_EQ(made.status, 0);
    EXPECT_EQ(made.err, "");
    EXPECT_EQ(made.out, kInstanceLines);
    EXPECT_EQ(plain.status, 0);
    EXPECT_EQ(plain.out, "");
    EXPECT_EQ(plain.err, "");
    EXPECT_EQ(both.status, 2);
    EXPECT_EQ(both.out, "");
    EXPECT_EQ(both.err, std::format("nex: --emit cannot be used with --json\n{}", kUsageLine));

    // An error elsewhere in the package: the diagnostics and no lines.
    write_bytes(dir.file("pkg/src/bad.nex"), "fn bad() -> u8 {\n    return true\n}\n");
    const nex::CheckRun refused = run({"check", "--emit=instances", root});
    EXPECT_EQ(refused.status, 1);
    EXPECT_EQ(refused.out, "");
    EXPECT_TRUE(refused.err.starts_with("error[NX0504]: ")) << refused.err;
}

TEST(CheckCommand, EmitInstancesIsTheSameOnEveryRun) {
    const TempDirectory one;
    const TempDirectory other;
    write_instance_package(one, true);
    write_instance_package(other, false);

    const nex::CheckRun first = run({"check", "--emit=instances", one.file("pkg")});
    const nex::CheckRun second = run({"check", "--emit=instances", one.file("pkg")});
    const nex::CheckRun reordered = run({"check", "--emit=instances", other.file("pkg")});

    EXPECT_EQ(first.status, 0);
    EXPECT_EQ(first.out, kInstanceLines);
    EXPECT_EQ(second.out, first.out);
    EXPECT_EQ(reordered.out, first.out);
}

TEST(CheckCommand, SyntaxErrorIsNx0102WithExitOneAndTheTextOnStandardError) {
    const nex::CheckRun text = check_source("const = 1\n", false);

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, "error[NX0102]: expected a name, found `=`\n"
                        " --> t.nex:1:7\n"
                        "  |\n"
                        "1 | const = 1\n"
                        "  |       ^\n");
}

TEST(CheckCommand, SyntaxErrorIsNx0102WithExitOneAndTheDocumentOnStandardOutput) {
    const nex::CheckRun json = check_source("const = 1\n", true);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(found_in(json.out),
              (std::vector<Found>{{.code = "NX0102", .offset = 6, .line = 1, .column = 7}}));
}

TEST(CheckCommand, ExpressionStatementThatIsNotACallIsNx0103) {
    const nex::CheckRun json = check_source("fn f() {\n    1 + 2\n}\n", true);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(found_in(json.out),
              (std::vector<Found>{{.code = "NX0103", .offset = 13, .line = 2, .column = 5}}));
}

TEST(CheckCommand, NestingBeyondTheLimitIsOneNx0104) {
    const std::string source =
        "const x = " + std::string(300, '(') + "1" + std::string(300, ')') + "\n";

    const nex::CheckRun json = check_source(source, true);

    EXPECT_EQ(json.status, 1);
    const std::vector<Found> found = found_in(json.out);
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front().code, "NX0104");
    EXPECT_EQ(found.front().line, 1U);
}

TEST(CheckCommand, LexicalAndSyntaxDiagnosticsOfOneFileAreOrderedByOffset) {
    // Syntax error, expression statement, ill-formed byte, syntax error again: the lexical NX0101
    // sits between the two syntax diagnostics, not after them.
    constexpr std::string_view kSource{
        "const a = 1\nconst = 2\nfn f() {\n    1 + 2\n}\nconst c = \xFF\nconst = 4\n"};

    const nex::CheckRun json = check_source(kSource, true);
    const nex::CheckRun text = check_source(kSource, false);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(found_in(json.out),
              (std::vector<Found>{{.code = "NX0102", .offset = 18, .line = 2, .column = 7},
                                  {.code = "NX0103", .offset = 35, .line = 4, .column = 5},
                                  {.code = "NX0101", .offset = 53, .line = 6, .column = 11},
                                  {.code = "NX0102", .offset = 61, .line = 7, .column = 7}}));
    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    const std::size_t first = text.err.find("NX0102");
    const std::size_t second = text.err.find("NX0103");
    const std::size_t third = text.err.find("NX0101");
    const std::size_t fourth = text.err.rfind("NX0102");
    EXPECT_LT(first, second);
    EXPECT_LT(second, third);
    EXPECT_LT(third, fourth);
}

// The number of times needle occurs in text, without overlaps.
[[nodiscard]] std::size_t count_of(std::string_view text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string_view::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

// The diagnostics that a source of lines of "const = 1" must give: one NX0102 on each line.
[[nodiscard]] std::vector<Found> expected_for_each_line(std::size_t lines) {
    std::vector<Found> expected;
    expected.reserve(lines);
    for (std::size_t index = 0; index < lines; ++index) {
        expected.push_back(
            Found{.code = "NX0102", .offset = (10 * index) + 6, .line = index + 1, .column = 7});
    }
    return expected;
}

TEST(CheckCommand, ManyDiagnosticsAreAllRenderedInOrderWithExitOne) {
    constexpr std::size_t kLines = 1000;
    std::string source;
    for (std::size_t line = 0; line < kLines; ++line) {
        source += "const = 1\n";
    }

    const nex::CheckRun json = check_source(source, true);
    const nex::CheckRun text = check_source(source, false);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(found_in(json.out), expected_for_each_line(kLines));
    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(count_of(text.err, "error[NX0102]"), kLines);
}

TEST(CheckCommand, ByteOrderMarkBeforeAValidProgramIsValid) {
    const nex::CheckRun json = check_source("\xEF\xBB\xBF"
                                            "const a = 1\n",
                                            true);

    EXPECT_EQ(json.status, 0);
    EXPECT_EQ(json.out, kEmptyDocument);
}

TEST(CheckCommand, ByteOrderMarkCountsInTheOffsetOfASyntaxErrorButNotInItsColumn) {
    const nex::CheckRun json = check_source("\xEF\xBB\xBF"
                                            "const = 1\n",
                                            true);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(found_in(json.out),
              (std::vector<Found>{{.code = "NX0102", .offset = 9, .line = 1, .column = 7}}));
}

TEST(CheckCommand, CrLfProgramIsValidAndALineEndingIsNeverShownInASyntaxError) {
    const nex::CheckRun valid = check_source("const a = 1\r\nconst b = 2\r\n", true);
    const nex::CheckRun broken = check_source("const a = 1\r\nconst = 2\r\n", false);
    const nex::CheckRun broken_json = check_source("const a = 1\r\nconst = 2\r\n", true);

    EXPECT_EQ(valid.status, 0);
    EXPECT_EQ(valid.out, kEmptyDocument);
    EXPECT_EQ(broken.status, 1);
    EXPECT_FALSE(broken.err.contains('\r')) << broken.err;
    EXPECT_EQ(found_in(broken_json.out),
              (std::vector<Found>{{.code = "NX0102", .offset = 19, .line = 2, .column = 7}}));
}

TEST(CheckCommand, EmptyAndBlankTextsAreValid) {
    for (const std::string_view source : {"", "\n", "   \n\n", "// only a comment\n"}) {
        SCOPED_TRACE(source);

        const nex::CheckRun json = check_source(source, true);

        EXPECT_EQ(json.status, 0);
        EXPECT_EQ(json.out, kEmptyDocument);
    }
}

TEST(CheckCommand, TextOfExactlyTheLimitIsParsedAndOneByteMoreIsNx0002) {
    constexpr std::string_view kAtTheLimit{"const x=1\n"};  // 10 bytes
    const std::string beyond = std::string{kAtTheLimit} + "x";
    std::istringstream at_input{std::string{kAtTheLimit}};
    std::istringstream beyond_input{beyond};

    const nex::CheckRun at = nex::check_stream("t.nex", at_input, kAtTheLimit.size(), 10, true);
    const nex::CheckRun over =
        nex::check_stream("t.nex", beyond_input, kAtTheLimit.size(), 10, true);

    EXPECT_EQ(at.status, 0);
    EXPECT_EQ(at.out, kEmptyDocument);
    EXPECT_EQ(over.status, 1);
    EXPECT_EQ(over.out, too_large_document("t.nex", 11, 10));
}

TEST(CheckCommand, TextOverTheLimitIsNeverParsedSoItsSyntaxErrorsAreNotReported) {
    // The text holds a syntax error and an ill-formed byte, and is longer than the limit.
    const std::string source = "const = 1\nconst c = \xFF\n";
    std::istringstream input{source};

    const nex::CheckRun json = nex::check_stream("t.nex", input, source.size(), 10, true);

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.out, too_large_document("t.nex", source.size(), 10));
}

TEST(CheckCommand, ReadAcceptsTextExactlyAtTheLimit) {
    VirtualText buffer{10};
    std::istream input{&buffer};

    const std::expected<std::string, nex::ReadError> text = nex::read_bounded(input, 10, 10);

    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(*text, "aaaaaaaaaa");
}

TEST(CheckCommand, ReadOfTheMeasuredSizeSucceedsInEveryForm) {
    VirtualText buffer{10, "//"};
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
    VirtualText json_vec{kOverLimitSize};
    std::istream json_input{&json_vec};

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
    FailingText json_vec;
    std::istream json_input{&json_vec};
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
    ShortErrnoText json_vec{"aaaaa"};
    std::istream json_input{&json_vec};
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

// ----- The limit on diagnostics -----

// Five lines, each with one NX0102 at offset 6 of the line.
constexpr std::string_view kFiveErrors{"const = 1\nconst = 2\nconst = 3\nconst = 4\nconst = 5\n"};

// The errors of the checked-in schema against a document: zero when it conforms.
class CountingErrors final : public nlohmann::json_schema::basic_error_handler {
public:
    // The base class fixes this signature, so the message is a const std::string&.
    void error(const nlohmann::json::json_pointer& /*pointer*/, const nlohmann::json& /*instance*/,
               const std::string& /*message*/) override {
        ++count_;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
    std::size_t count_ = 0;
};

void expect_conforms(std::string_view document_text) {
    const fs::path here{std::source_location::current().file_name()};
    const std::ifstream input{here.parent_path().parent_path().parent_path() / "docs" /
                              "diagnostics.schema.json"};
    ASSERT_TRUE(input.is_open());
    std::ostringstream text;
    text << input.rdbuf();
    nlohmann::json_schema::json_validator validator;
    validator.set_root_schema(parse_document(text.view()));
    const nlohmann::json document = parse_document(document_text);
    ASSERT_FALSE(document.is_discarded());
    CountingErrors handler;
    static_cast<void>(validator.validate(document, handler));
    EXPECT_EQ(handler.count(), 0U);
}

TEST(CheckCommand, MaxErrorsKeepsTheFirstAndAddsTheNoteInTheText) {
    const TempDirectory dir;
    const std::string path = dir.file("five.nex");
    write_bytes(path, kFiveErrors);

    const nex::CheckRun text = run({"check", "--max-errors=2", path});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(count_of(text.err, "error[NX0102]"), 2U);
    EXPECT_TRUE(text.err.ends_with(std::format("note[NX0105]: 3 further errors were not reported\n"
                                               " --> {}:3:7\n"
                                               "  |\n"
                                               "3 | const = 3\n"
                                               "  |       ^\n",
                                               path)))
        << text.err;
}

TEST(CheckCommand, MaxErrorsAddsTheNoteToAJsonDocumentThatConforms) {
    const TempDirectory dir;
    const std::string path = dir.file("five.nex");
    write_bytes(path, kFiveErrors);

    const nex::CheckRun json = run({"check", "--json", "--max-errors=4", path});

    EXPECT_EQ(json.status, 1);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(found_in(json.out),
              (std::vector<Found>{{.code = "NX0102", .offset = 6, .line = 1, .column = 7},
                                  {.code = "NX0102", .offset = 16, .line = 2, .column = 7},
                                  {.code = "NX0102", .offset = 26, .line = 3, .column = 7},
                                  {.code = "NX0102", .offset = 36, .line = 4, .column = 7},
                                  {.code = "NX0105", .offset = 46, .line = 5, .column = 7}}));
    const nlohmann::json document = parse_document(json.out);
    const nlohmann::json& note = document.at("diagnostics").at(4U);
    EXPECT_EQ(note.at("severity"), "note");
    EXPECT_EQ(note.at("message"), "1 further error was not reported");
    expect_conforms(json.out);
}

TEST(CheckCommand, MaxErrorsOptionsMayComeInEitherOrderBeforeTheFile) {
    const TempDirectory dir;
    const std::string path = dir.file("five.nex");
    write_bytes(path, kFiveErrors);

    const nex::CheckRun limit_first = run({"check", "--max-errors=2", "--json", path});
    EXPECT_EQ(found_in(limit_first.out).size(), 3U);
    EXPECT_EQ(limit_first.out, run({"check", "--json", "--max-errors=2", path}).out);
}

TEST(CheckCommand, TheDefaultLimitIsOneThousandAndZeroIsNone) {
    const TempDirectory dir;
    const std::string path = dir.file("many.nex");
    std::string source;
    for (std::size_t line = 0; line < 1001; ++line) {
        source += "const = 1\n";
    }
    write_bytes(path, source);

    const std::vector<Found> bounded = found_in(run({"check", "--json", path}).out);
    ASSERT_EQ(bounded.size(), 1001U);
    EXPECT_EQ(bounded.back(),
              (Found{.code = "NX0105", .offset = 10006, .line = 1001, .column = 7}));
    EXPECT_EQ(found_in(run({"check", "--json", "--max-errors=0", path}).out),
              expected_for_each_line(1001));
}

TEST(CheckCommand, MaxErrorsAtTheNumberOfDiagnosticsOrTheLargestValueAddsNoNote) {
    const TempDirectory dir;
    const std::string path = dir.file("five.nex");
    write_bytes(path, kFiveErrors);

    for (const std::string_view option :
         {"--max-errors=5", "--max-errors=007", "--max-errors=18446744073709551615"}) {
        const nex::CheckRun json = run({"check", "--json", option, path});
        EXPECT_EQ(found_in(json.out), expected_for_each_line(5)) << option;
    }
}

TEST(CheckCommand, MaxErrorsAppliesToOwnershipErrors) {
    const TempDirectory dir;
    write_bytes(dir.file("t.nex"), kMovedTwice);

    const nex::CheckRun text = run({"check", "--max-errors=1", dir.file("t.nex")});

    EXPECT_EQ(text.status, 1);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(count_of(text.err, "error[NX0203]"), 1U) << text.err;
    EXPECT_NE(text.err.find("note[NX0105]: 1 further error was not reported\n"), std::string::npos)
        << text.err;
}

TEST(CheckCommand, MaxErrorsDoesNotChangeAReadFailure) {
    const TempDirectory dir;

    const nex::CheckRun json = run({"check", "--json", "--max-errors=1", dir.file("missing.nex")});

    EXPECT_EQ(json.status, 1);
    const nlohmann::json document = parse_document(json.out);
    ASSERT_EQ(document.at("diagnostics").size(), 1U);
    EXPECT_EQ(document.at("diagnostics").at(0U).at("code"), "NX0001");
}

TEST(CheckCommand, ABadMaxErrorsIsAUsageError) {
    struct UsageCase {
        std::vector<std::string_view> arguments;
        std::string_view reason;
    };

    const auto cases = std::to_array<UsageCase>({
        {.arguments = {"check", "--max-errors=", "f.nex"},
         .reason = "invalid value for --max-errors: ''"},
        {.arguments = {"check", "--max-errors=ten", "f.nex"},
         .reason = "invalid value for --max-errors: 'ten'"},
        {.arguments = {"check", "--max-errors=1x", "f.nex"},
         .reason = "invalid value for --max-errors: '1x'"},
        {.arguments = {"check", "--max-errors=-1", "f.nex"},
         .reason = "invalid value for --max-errors: '-1'"},
        {.arguments = {"check", "--max-errors=+1", "f.nex"},
         .reason = "invalid value for --max-errors: '+1'"},
        {.arguments = {"check", "--max-errors= 1", "f.nex"},
         .reason = "invalid value for --max-errors: ' 1'"},
        {.arguments = {"check", "--max-errors=99999999999999999999999", "f.nex"},
         .reason = "invalid value for --max-errors: '99999999999999999999999'"},
        {.arguments = {"check", "--max-errors=1", "--max-errors=1", "f.nex"},
         .reason = "--max-errors given more than once"},
        {.arguments = {"check", "f.nex", "--max-errors=1"},
         .reason = "--max-errors must come before the file"},
        {.arguments = {"check", "--max-errors", "1", "f.nex"},
         .reason = "unknown option '--max-errors'"},
        {.arguments = {"check", "--max-errors=1"}, .reason = "missing file"},
    });

    for (const UsageCase& test_case : cases) {
        const nex::CheckRun result = nex::run_check(test_case.arguments);

        EXPECT_EQ(result.status, 2) << test_case.reason;
        EXPECT_EQ(result.out, "") << test_case.reason;
        EXPECT_EQ(result.err, std::format("nex: {}\n{}", test_case.reason, kUsageLine));
    }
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

// ----- replace (ADR 0036, ADR 0055) -----

namespace {

[[nodiscard]] std::vector<std::string> codes_of(std::string_view source) {
    std::vector<std::string> codes;
    for (const Found& found : found_in(check_source(source, true).out)) {
        codes.push_back(found.code);
    }
    return codes;
}

}  // namespace

TEST(CheckCommand, ReplaceAcceptsEveryMutablePlace) {
    for (
        const std::string_view source : {
            "fn f() { var a: u32 = 1\n    _ = replace(edit a, 2) }\n",
            "fn f(edit a: Vec<u8>, take b: Vec<u8>) -> Vec<u8> { return replace(edit a, take b) }\n",
            "fn f(take a: u32) { _ = replace(edit a, 2) }\n",
            "struct S { v: Vec<u8> }\n"
            "fn f(edit s: S, take b: Vec<u8>) { _ = replace(edit s.v, take b) }\n",
            "fn f(edit v: Vec<Vec<u8>>, take b: Vec<u8>) { _ = replace(edit v[0], take b) }\n",
            "fn f(edit v: ViewMut<u32>) { _ = replace(edit v[0], 1) }\n",
            "fn f(edit o: Option<Vec<u8>>) -> Option<Vec<u8>> {\n"
            "    return replace(edit o, .none)\n}\n",
        }) {
        EXPECT_EQ(codes_of(source), std::vector<std::string>{}) << source;
    }
}

TEST(CheckCommand, ReplaceHasTheRulesOfAnEditAndATakeArgument) {
    struct Row {
        std::string_view source;
        std::string_view code;
    };

    for (const Row& row : {
             Row{.source = "fn f(marked: u32) { _ = replace(marked, 1) }\n", .code = "NX0212"},
             Row{.source = "fn f(edit a: u32, b: u32) { _ = replace(edit a, edit b) }\n",
                 .code = "NX0212"},
             Row{.source = "fn f(a: u32) { _ = replace(edit a, 1) }\n", .code = "NX0207"},
             Row{.source = "fn f() { let a: u32 = 1\n    _ = replace(edit a, 2) }\n",
                 .code = "NX0207"},
             Row{.source = "fn g() -> u32 { return 0 }\nfn f() { _ = replace(edit g(), 1) }\n",
                 .code = "NX0207"},
             Row{.source = "fn g(take v: Vec<u8>) { }\n"
                           "fn f(take a: Vec<u8>, take b: Vec<u8>) {\n"
                           "    g(take a)\n    _ = replace(edit a, take b) }\n",
                 .code = "NX0203"},
             Row{.source = "fn f(take a: Vec<u8>) { _ = replace(edit a, take a) }\n",
                 .code = "NX0204"},
             Row{.source = "fn w(take v: Vec<u8>) -> Vec<u8> { return v }\n"
                           "fn f(take a: Vec<u8>) { _ = replace(edit a, w(take a)) }\n",
                 .code = "NX0203"},
         }) {
        EXPECT_EQ(codes_of(row.source), std::vector<std::string>{std::string{row.code}})
            << row.source;
    }
}

TEST(CheckCommand, AProgramsOwnReplaceHidesThePreludeOne) {
    EXPECT_EQ(codes_of("fn replace(a: u32, b: u32) -> u32 { return a }\n"
                       "fn f() { let v: u32 = replace(1, 2)\n    _ = v }\n"),
              std::vector<std::string>{});
    EXPECT_EQ(codes_of("fn replace(a: u32) { }\nfn f(edit n: u32) { replace(edit n) }\n"),
              std::vector<std::string>{"NX0212"});
}

TEST(CheckCommand, ReplaceIsLoweredButNotInAGenericFunction) {
    const TempDirectory dir;
    const auto emitted = [&dir](std::string_view source) {
        write_bytes(dir.file("t.nex"), source);
        return run({"check", "--emit=ir", dir.file("t.nex")});
    };
    const nex::CheckRun direct =
        emitted("fn f(edit a: u32) -> u32 { return replace(edit a, 1) }\n");
    expect_same(direct.status, 0, direct.err);
    expect_same(direct.err, "");

    const nex::CheckRun generic =
        emitted("fn put<T>(edit a: T, take b: T) -> T { return replace(edit a, take b) }\n"
                "fn f(edit n: u32) { _ = put(edit n, 2) }\n");
    expect_same(generic.status, 1);
    EXPECT_TRUE(generic.err.contains("error[NX1001]: a generic function is not lowered yet"))
        << generic.err;
    EXPECT_TRUE(generic.err.contains("error[NX1001]: a call of a generic function")) << generic.err;

    // An instance of a generic struct has no IR: a report, not a fault.
    const nex::CheckRun instance =
        emitted("struct Box<T> { item: T }\n"
                "fn f(edit b: Box<u8>, take n: Box<u8>) { _ = replace(edit b, take n) }\n");
    expect_same(instance.status, 1);
    EXPECT_TRUE(instance.err.starts_with("error[NX1001]: a value of type Box<u8>")) << instance.err;
}

// A constant has no place to lend and no call to evaluate.
TEST(CheckCommand, ReplaceIsNoConstant) {
    EXPECT_EQ(codes_of("const C: u32 = replace(edit 1, 2)\n"), std::vector<std::string>{"NX0102"});
    EXPECT_EQ(codes_of("const A: u32 = 1\nconst C: u32 = replace(edit A, 2)\n"),
              std::vector<std::string>{"NX0701"});
}

// ADR 0057 rows 10 and 12: what to write instead is said where there is something.
TEST(CheckCommand, AMoveInADropBlockSaysHowToTakeTheValueOut) {
    constexpr std::string_view kHelp{
        "keep the value in an `Option` field, and take it out with `replace`"};
    const nex::CheckRun field =
        check_source("struct S {\n    a: Vec<u8>\n    drop { let b = a }\n}\n", false);
    EXPECT_EQ(field.status, 1);
    EXPECT_TRUE(field.err.starts_with("error[NX0210]: a field cannot be moved out of a struct with "
                                      "a `drop` block\n"))
        << field.err;
    EXPECT_TRUE(field.err.contains(kHelp)) << field.err;

    // The operand of `catch` is moved too.
    const nex::CheckRun caught = check_source("struct S {\n"
                                              "    a: Result<Vec<u8>, bool>\n"
                                              "    drop { let b = a catch { return } }\n"
                                              "}\n",
                                              false);
    EXPECT_TRUE(caught.err.starts_with("error[NX0210]: a field cannot be moved out of a struct "
                                       "with a `drop` block\n"))
        << caught.err;
    EXPECT_TRUE(caught.err.contains(kHelp)) << caught.err;

    // self cannot be replaced, so that is not suggested.
    const nex::CheckRun whole =
        check_source("struct S {\n    a: Vec<u8>\n    drop { _ = self }\n}\n", false);
    EXPECT_TRUE(whole.err.starts_with("error[NX0211]: ")) << whole.err;
    EXPECT_FALSE(whole.err.contains("replace")) << whole.err;
}

TEST(CheckCommand, ADropBlockIsAccepted) {
    const nex::CheckRun run = check_source("struct S {\n    a: u8\n    drop { a = 0 }\n}\n", true);
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(found_in(run.out), std::vector<Found>{});
}

TEST(CheckCommand, ReplaceAsksForItsMarkerInTheWordsOfTheRule) {
    const std::string out = check_source("fn f(edit a: u32) { _ = replace(a, 1) }\n", true).out;
    EXPECT_TRUE(out.contains("write `edit` before the place that `replace` changes")) << out;
}

TEST(CheckCommand, ReplaceKeepsTheRulesOfItsPlaceAndItsValues) {
    struct Row {
        std::string_view source;
        std::vector<std::string> codes;
    };

    for (const Row& row : {
             // A path that leaves by `?` is not counted (reference), here as anywhere.
             Row{.source = "enum E { bad }\n"
                           "fn r() -> u8 throws(E) { return 1 }\n"
                           "fn use(o: Result<u8, E>) { }\n"
                           "fn f() throws(E) {\n    var a = r()\n"
                           "    _ = replace(edit a, .ok(r()?))\n    use(a)\n}\n",
                 .codes = {}},
             // The value that the call leaves in the place is a result to handle.
             Row{.source = "enum E { bad }\n"
                           "fn r() -> u8 throws(E) { return 1 }\n"
                           "fn f() throws(E) {\n    var a = r()\n"
                           "    _ = replace(edit a, .ok(r()?))\n}\n",
                 .codes = {"NX0501"}},
             Row{.source = "struct S { v: Vec<u8>, w: Vec<u8> }\n"
                           "fn g(take v: Vec<u8>) { }\n"
                           "fn f(take s: S, take b: Vec<u8>) {\n"
                           "    g(take s.v)\n    _ = replace(edit s.v, take b) }\n",
                 .codes = {"NX0203"}},
             Row{.source =
                     "fn peek(v: View<u8>) { }\n"
                     "fn f(take a: Vec<u8>, take b: Vec<u8>) {\n"
                     "    let v: View<u8> = a\n    _ = replace(edit a, take b)\n    peek(v) }\n",
                 .codes = {"NX0201"}},
             Row{.source =
                     "struct H { v: Vec<u8>\n"
                     "    edit fn swap(take other: H) -> H => replace(edit self, take other)\n}\n",
                 .codes = {}},
             Row{.source = "struct H { v: Vec<u8>\n"
                           "    fn swap(take other: H) -> H => replace(edit self, take other)\n}\n",
                 .codes = {"NX0207"}},
             // A `Copy` value is copied before the call, as for any `edit` and `take` pair.
             Row{.source = "fn f(take n: u32) { _ = replace(edit n, n) }\n", .codes = {}},
         }) {
        EXPECT_EQ(codes_of(row.source), row.codes) << row.source;
    }
}

// NX0210 and NX0211 name `replace` where the place may be changed (ADR 0055).
TEST(CheckCommand, AMoveOutOfAMutablePlaceSuggestsReplace) {
    struct Row {
        std::string_view source;
        std::string_view code;
        bool hinted{};
    };

    constexpr std::string_view kHead{"struct S { v: Vec<u8> }\n"
                                     "fn g(take v: Vec<u8>) { }\n"
                                     "fn make() -> S { return S { v: Vec.new() } }\n"};
    for (const Row& row : {
             Row{.source = "fn f(edit v: Vec<Vec<u8>>) { g(take v[0]) }\n",
                 .code = "NX0211",
                 .hinted = true},
             Row{.source = "fn f(v: Vec<Vec<u8>>) { g(take v[0]) }\n", .code = "NX0211"},
             Row{.source = "fn f() { var v: [Vec<u8>; 1] = [Vec.new()]\n    g(take v[0]) }\n",
                 .code = "NX0211",
                 .hinted = true},
             Row{.source = "fn f() { let v: [Vec<u8>; 1] = [Vec.new()]\n    g(take v[0]) }\n",
                 .code = "NX0211"},
             Row{.source = "fn f(edit s: S) { g(take s.v) }\n", .code = "NX0210", .hinted = true},
             Row{.source = "fn f(s: S) { g(take s.v) }\n", .code = "NX0210"},
             Row{.source = "fn f() { g(make().v) }\n", .code = "NX0210"},
             Row{.source = "fn f(edit p: Vec<u8>) { g(take p) }\n",
                 .code = "NX0211",
                 .hinted = true},
             Row{.source = "fn f(p: Vec<u8>) { g(take p) }\n", .code = "NX0211"},
             // No `replace` of a view.
             Row{.source = "fn f(edit w: ViewMut<u8>) -> ViewMut<u8> { return w }\n",
                 .code = "NX0211"},
         }) {
        const std::string source = std::format("{}{}", kHead, row.source);
        EXPECT_EQ(codes_of(source), std::vector<std::string>{std::string{row.code}}) << source;
        const std::string out = check_source(source, true).out;
        EXPECT_EQ(out.contains("`replace` takes the value out"), row.hinted) << out;
    }
}
