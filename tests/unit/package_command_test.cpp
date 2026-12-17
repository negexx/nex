// nex check on a package directory: finding the manifest and the source files, their display paths,
// stage 1 (NX0003, NX0306 and the read errors) and stage 2 (lexical and syntax errors in module
// order).
#include "nex/check.hpp"
#include "nex/package_load.hpp"
#include "parse_document.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

using nex_test::parse_document;
using nex_test::TempDirectory;
using nex_test::write_bytes;

// The document of a package with no diagnostic.
constexpr std::string_view kEmptyDocument{
    "{\n  \"schema_version\": 1,\n  \"diagnostics\": []\n}\n"};

// A source file with one NX0102 on its first line.
constexpr std::string_view kSyntaxError{"const = 1\n"};

// What one diagnostic of a document says: its code, its path and the line its range starts on, or
// nothing when it has no range.
struct Found {
    std::string code;
    std::string path;
    std::optional<std::size_t> line;

    friend bool operator==(const Found&, const Found&) = default;
};

// The diagnostics of a JSON document in its order, or none when the text is not a document.
[[nodiscard]] std::vector<Found> found_in(std::string_view document_text) {
    const nlohmann::json document = parse_document(document_text);
    std::vector<Found> found;
    if (document.is_discarded()) {
        return found;
    }
    for (const nlohmann::json& diagnostic : document.at("diagnostics")) {
        const nlohmann::json& location = diagnostic.at("location");
        const nlohmann::json& range = location.at("range");
        Found one{.code = diagnostic.at("code").get<std::string>(),
                  .path = location.at("path").get<std::string>(),
                  .line = std::nullopt};
        if (!range.is_null()) {
            one.line = range.at("start").at("line").get<std::size_t>();
        }
        found.push_back(one);
    }
    return found;
}

// write_bytes for a name that a narrow string cannot carry on every platform.
void write_bytes_at(const fs::path& file, std::string_view bytes) {
    std::ofstream out{file, std::ios::binary};
    ASSERT_TRUE(out.is_open());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// A package directory in a temporary directory, which also holds what a test puts beside it.
class Package {
public:
    Package() { fs::create_directories(fs::path{root()}); }

    // The path argument of the package.
    [[nodiscard]] std::string root() const { return directory_.file("pkg"); }

    // The path of name inside the package, as a diagnostic shows it.
    [[nodiscard]] std::string at(std::string_view name) const {
        return std::format("{}/{}", root(), name);
    }

    // A path beside the package, not inside it.
    [[nodiscard]] std::string beside(std::string_view name) const { return directory_.file(name); }

    // Writes the file name inside the package, with the folders above it.
    void put(std::string_view name, std::string_view bytes) const {
        const std::string file = at(name);
        fs::create_directories(fs::path{file}.parent_path());
        write_bytes(file, bytes);
    }

private:
    TempDirectory directory_;
};

// nex check --json on the package, with a limit on the size of a file.
[[nodiscard]] nex::CheckRun check(const Package& package,
                                  std::uintmax_t limit = nex::kSourceSizeLimit) {
    const std::string root = package.root();
    const std::initializer_list<std::string_view> arguments{"check", "--json", root};
    return nex::run_check(arguments, limit);
}

void expect_clean(const nex::CheckRun& result) {
    EXPECT_EQ(result.status, 0);
    EXPECT_EQ(result.out, kEmptyDocument);
    EXPECT_EQ(result.err, "");
}

void expect_found(const nex::CheckRun& result, const std::vector<Found>& expected) {
    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(found_in(result.out), expected) << result.out;
}

TEST(PackageCommand, DirectoryWithSrcIsAPackage) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    package.put("src/b.nex", "const b = 2\n");

    expect_clean(check(package));
}

TEST(PackageCommand, DiagnosticPathIsTheArgumentAndThePathInsideThePackage) {
    const Package package;
    package.put("src/net/http.nex", kSyntaxError);

    expect_found(check(package),
                 {{.code = "NX0102", .path = package.at("src/net/http.nex"), .line = 1}});
}

TEST(PackageCommand, SyntaxErrorsAreOrderedByModulePathWithAPerFileLimit) {
    const Package package;
    package.put("src/b.nex", "const = 1\nconst = 2\n");
    package.put("src/a/z.nex", "const = 1\nconst = 2\n");
    const std::string root = package.root();

    const nex::CheckRun result = nex::run_check(
        std::initializer_list<std::string_view>{"check", "--json", "--max-errors=1", root});

    const std::string first = package.at("src/a/z.nex");
    const std::string second = package.at("src/b.nex");
    expect_found(result, {{.code = "NX0102", .path = first, .line = 1},
                          {.code = "NX0105", .path = first, .line = 2},
                          {.code = "NX0102", .path = second, .line = 1},
                          {.code = "NX0105", .path = second, .line = 2}});
}

TEST(PackageCommand, ManifestNamesTheSourceRoot) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"records\"\nsource = \"code\"\n");
    package.put("code/a.nex", "const a = 1\n");

    expect_clean(check(package));
}

TEST(PackageCommand, BadManifestIsNx0003AtItsLineAndNothingIsParsed) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"records\"\nversion = \"1\"\n");
    package.put("src/a.nex", kSyntaxError);

    expect_found(check(package), {{.code = "NX0003", .path = package.at("nex.toml"), .line = 3}});
}

TEST(PackageCommand, MissingSourceRootIsNx0003AtItsPath) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"records\"\nsource = \"code\"\n");

    expect_found(check(package),
                 {{.code = "NX0003", .path = package.at("code"), .line = std::nullopt}});
}

TEST(PackageCommand, SourceRootWithoutNexFilesIsNx0003) {
    const Package package;
    package.put("src/README.md", "no source here\n");

    expect_found(check(package),
                 {{.code = "NX0003", .path = package.at("src"), .line = std::nullopt}});
}

TEST(PackageCommand, FileNameThatIsNotAModulePathIsNx0306) {
    const Package package;
    package.put("src/my-file.nex", "const a = 1\n");
    package.put("src/type.nex", "const a = 1\n");
    package.put("src/ok.nex", kSyntaxError);

    expect_found(check(package),
                 {{.code = "NX0306", .path = package.at("src/my-file.nex"), .line = std::nullopt},
                  {.code = "NX0306", .path = package.at("src/type.nex"), .line = std::nullopt}});
}

// A name outside ASCII, and outside many code pages, is named in UTF-8.
TEST(PackageCommand, NonAsciiFileNameIsNx0306WithItsUtf8Name) {
    const Package package;
    package.put("src/ok.nex", "const a = 1\n");
    write_bytes_at(fs::path{package.at("src")} / fs::path{u8"é漢.nex"}, "const a = 1\n");

    expect_found(check(package), {{.code = "NX0306",
                                   .path = package.at("src/\xC3\xA9\xE6\xBC\xA2.nex"),
                                   .line = std::nullopt}});
}

// NTFS takes a lone surrogate in a name, which has no UTF-8 form. The check names it with U+FFFD
// and does not throw.
TEST(PackageCommand, FileNameWithALoneSurrogateIsNx0306) {
    if constexpr (std::same_as<fs::path::value_type, char>) {
        GTEST_SKIP() << "file names are bytes on this platform";
    }
    const Package package;
    package.put("src/ok.nex", "const a = 1\n");
    const std::u16string name{u'a', static_cast<char16_t>(0xD800), u'.', u'n', u'e', u'x'};
    write_bytes_at(fs::path{package.at("src")} / fs::path{name}, "const a = 1\n");

    expect_found(
        check(package),
        {{.code = "NX0306", .path = package.at("src/a\xEF\xBF\xBD.nex"), .line = std::nullopt}});
}

// Review Focus 1: only regular files whose name ends in .nex are sources.
TEST(PackageCommand, EntriesThatAreNotNexFilesAreIgnored) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    package.put("src/README.md", "notes\n");
    package.put("src/x.NEX", kSyntaxError);
    ASSERT_TRUE(fs::create_directory(fs::path{package.at("src/sub.nex")}));

    expect_clean(check(package));
}

TEST(PackageCommand, DirectorySymlinkIsNotFollowed) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    const fs::path outside{package.beside("outside")};
    ASSERT_TRUE(fs::create_directory(outside));
    write_bytes_at(outside / "bad.nex", kSyntaxError);
    std::error_code error;
    fs::create_directory_symlink(outside, fs::path{package.at("src/link")}, error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_clean(check(package));
}

TEST(PackageCommand, AFileOverTheLimitIsNx0002AndNothingIsParsed) {
    const Package package;
    package.put("src/a.nex", kSyntaxError);
    package.put("src/b.nex", "const a_long_name = 1\n");

    expect_found(check(package, kSyntaxError.size()),
                 {{.code = "NX0002", .path = package.at("src/b.nex"), .line = std::nullopt}});
}

// Stage 1 (D10): the source files are reported in byte order of their paths inside the package.
TEST(PackageCommand, StageOneDiagnosticsAreOrderedByPathInsideThePackage) {
    const Package package;
    package.put("src/b-c.nex", "const a = 1\n");
    package.put("src/a.nex", "const a_long_name = 1\n");
    package.put("src/Z-c.nex", "const a = 1\n");

    expect_found(check(package, kSyntaxError.size()),
                 {{.code = "NX0306", .path = package.at("src/Z-c.nex"), .line = std::nullopt},
                  {.code = "NX0002", .path = package.at("src/a.nex"), .line = std::nullopt},
                  {.code = "NX0306", .path = package.at("src/b-c.nex"), .line = std::nullopt}});
}

TEST(PackageCommand, TextFormShowsTheSourceLineOfThePackageFile) {
    const Package package;
    package.put("src/a.nex", kSyntaxError);
    const std::string root = package.root();

    const nex::CheckRun result =
        nex::run_check(std::initializer_list<std::string_view>{"check", root});

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, std::format("error[NX0102]: expected a name, found `=`\n"
                                      " --> {}:1:7\n"
                                      "  |\n"
                                      "1 | const = 1\n"
                                      "  |       ^\n",
                                      package.at("src/a.nex")));
}

// The module of one file checked on its own is named by the file, whatever its name is.
TEST(PackageCommand, StandaloneModulePathIsTheFileStem) {
    EXPECT_EQ(nex::standalone_module_path("dir/t.nex"), "t");
    EXPECT_EQ(nex::standalone_module_path(R"(dir\sub.d\t.nex)"), "t");
    EXPECT_EQ(nex::standalone_module_path("t"), "t");
    EXPECT_EQ(nex::standalone_module_path("a.b.nex"), "a.b");
    EXPECT_EQ(nex::standalone_module_path("dir/.nex"), ".nex");
    EXPECT_EQ(nex::standalone_module_path("dir.x/my-file.txt"), "my-file");
}

}  // namespace
