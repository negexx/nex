// nex check on a package directory: finding the manifest and the source files, their display paths,
// stage 1 (NX0003, NX0306 and the read errors) and stage 2 (lexical and syntax errors in module
// order).
#include "nex/check.hpp"
#include "nex/package_load.hpp"
#include "nex/source_input.hpp"
#include "parse_document.hpp"
#include "support/source_map.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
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

// The expected list is a braced list at every call, which a span cannot take.
void expect_found(const nex::CheckRun& result, std::initializer_list<Found> expected) {
    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(found_in(result.out), std::vector<Found>(expected)) << result.out;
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
                 {{.code = "NX0102", .path = package.at("src/net/http.nex"), .line = 1U}});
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
    expect_found(result, {{.code = "NX0102", .path = first, .line = 1U},
                          {.code = "NX0105", .path = first, .line = 2U},
                          {.code = "NX0102", .path = second, .line = 1U},
                          {.code = "NX0105", .path = second, .line = 2U}});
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

    expect_found(check(package), {{.code = "NX0003", .path = package.at("nex.toml"), .line = 3U}});
}

TEST(PackageCommand, MissingSourceRootIsNx0003AtItsPath) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"records\"\nsource = \"code\"\n");

    const nex::CheckRun result = check(package);
    expect_found(result, {{.code = "NX0003", .path = package.at("code"), .line = std::nullopt}});
    EXPECT_TRUE(result.out.contains("source root does not exist")) << result.out;
}

// Windows refuses these names outright, where POSIX just has no such directory. Either way there is
// no source root.
TEST(PackageCommand, SourceRootNameThatNoDirectoryCanHaveDoesNotExist) {
    for (const std::string_view source : {"a*b", "a?b", "a<b", "x/a|b"}) {
        const Package package;
        package.put("nex.toml",
                    std::format("[package]\nname = \"records\"\nsource = \"{}\"\n", source));

        const nex::CheckRun result = check(package);
        EXPECT_TRUE(result.out.contains("NX0003")) << source << "\n" << result.out;
        EXPECT_TRUE(result.out.contains("source root does not exist")) << source << "\n"
                                                                       << result.out;
    }
}

TEST(PackageCommand, SourceRootThatIsAFileSaysItIsNotADirectory) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"records\"\nsource = \"code\"\n");
    package.put("code", "const a = 1\n");

    const nex::CheckRun result = check(package);
    expect_found(result, {{.code = "NX0003", .path = package.at("code"), .line = std::nullopt}});
    EXPECT_TRUE(result.out.contains("source root is not a directory")) << result.out;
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
    // Native code units: libstdc++ throws on a lone surrogate that it has to convert.
    const std::wstring name{L'a', static_cast<wchar_t>(0xD800), L'.', L'n', L'e', L'x'};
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

// The rules for linked folders, with symbolic links. The e2e tests nex_linked_* check them with
// junctions, which need no privilege.
TEST(PackageCommand, ASymlinkedFolderOfTheSourcePathIsNx0003) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"p\"\nsource = \"a/b\"\n");
    const fs::path outside{package.beside("outside")};
    ASSERT_TRUE(fs::create_directories(outside / "b"));
    write_bytes_at(outside / "b" / "x.nex", kSyntaxError);
    std::error_code error;
    fs::create_directory_symlink(outside, fs::path{package.at("a")}, error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_found(check(package),
                 {{.code = "NX0003", .path = package.at("a"), .line = std::nullopt}});
}

TEST(PackageCommand, ADanglingSymlinkAsTheSourceRootIsNx0003) {
    const Package package;
    std::error_code error;
    fs::create_directory_symlink(fs::path{package.beside("gone")}, fs::path{package.at("src")},
                                 error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_found(check(package),
                 {{.code = "NX0003", .path = package.at("src"), .line = std::nullopt}});
}

TEST(PackageCommand, ASymlinkCycleUnderTheSourceRootIsNotEntered) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    std::error_code error;
    fs::create_directory_symlink(fs::path{package.at("src")}, fs::path{package.at("src/loop")},
                                 error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_clean(check(package));
}

TEST(PackageCommand, ASymlinkToASourceFileIsRead) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    const fs::path outside{package.beside("outside.nex")};
    write_bytes_at(outside, kSyntaxError);
    std::error_code error;
    fs::create_symlink(outside, fs::path{package.at("src/b.nex")}, error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_found(check(package), {{.code = "NX0102", .path = package.at("src/b.nex"), .line = 1U}});
}

// The e2e tests nex_dangling_* check the same two with a directory junction, which needs no
// privilege on Windows. They are registered for Windows.
TEST(PackageCommand, DanglingManifestLinkIsNx0003AtItsPath) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    std::error_code error;
    fs::create_symlink(fs::path{package.beside("gone")}, fs::path{package.at("nex.toml")}, error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_found(check(package),
                 {{.code = "NX0003", .path = package.at("nex.toml"), .line = std::nullopt}});
}

TEST(PackageCommand, DanglingSourceLinkIsNx0001AtItsPath) {
    const Package package;
    package.put("src/a.nex", "import gone\n");
    std::error_code error;
    fs::create_symlink(fs::path{package.beside("gone")}, fs::path{package.at("src/gone.nex")},
                       error);
    if (error) {
        GTEST_SKIP() << "cannot create a symbolic link: " << error.message();
    }

    expect_found(check(package),
                 {{.code = "NX0001", .path = package.at("src/gone.nex"), .line = std::nullopt}});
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

// ----- Name resolution and the printed forms -----

// nex check with the options before the path.
[[nodiscard]] nex::CheckRun check_with(std::initializer_list<std::string_view> options,
                                       std::string_view path) {
    std::vector<std::string_view> arguments{"check"};
    arguments.insert(arguments.end(), options);
    arguments.push_back(path);
    return nex::run_check(arguments);
}

// The package of tests/conformance/pass/multi_module_decoder, without its header.
void put_decoder(const Package& package) {
    package.put("src/decode.nex", "import records\n"
                                  "\n"
                                  "fn first_len(input: View<u8>) -> usize "
                                  "throws(records.DecodeError) {\n"
                                  "    let data = records.payload(input)?\n"
                                  "    return data.len\n"
                                  "}\n"
                                  "\n"
                                  "fn describe(input: View<u8>) -> usize {\n"
                                  "    let r = records.payload(input)\n"
                                  "    return match r {\n"
                                  "        .ok(data) => data.len,\n"
                                  "        .err(_)   => 0,\n"
                                  "    }\n"
                                  "}\n");
    package.put("src/records.nex", "pub enum DecodeError {\n"
                                   "    missing_length,\n"
                                   "    truncated,\n"
                                   "}\n"
                                   "\n"
                                   "pub fn payload(input: View<u8>) -> View<u8> "
                                   "throws(DecodeError) {\n"
                                   "    if input.len == 0 {\n"
                                   "        throw .missing_length\n"
                                   "    }\n"
                                   "\n"
                                   "    let count = usize(input[0])\n"
                                   "    let body = input[1..]\n"
                                   "\n"
                                   "    if count > body.len {\n"
                                   "        throw .truncated\n"
                                   "    }\n"
                                   "\n"
                                   "    return body[..count]\n"
                                   "}\n");
}

// The corpus case private_function_other_module, without its header.
TEST(PackageCommand, PrivateFunctionAcrossFilesIsNx0302) {
    const Package package;
    package.put("src/main.nex", "import records\n"
                                "\n"
                                "fn main() {\n"
                                "    print(records.helper())\n"
                                "}\n");
    package.put("src/records.nex", "fn helper() -> u32 {\n"
                                   "    return 1\n"
                                   "}\n"
                                   "\n"
                                   "pub fn version() -> u32 {\n"
                                   "    return 2\n"
                                   "}\n");

    expect_found(check(package),
                 {{.code = "NX0302", .path = package.at("src/main.nex"), .line = 4U}});
}

// --max-errors is one limit for the semantic diagnostics of the whole package, not one per file.
TEST(PackageCommand, SemanticLimitIsOneForThePackage) {
    const Package package;
    package.put("src/a.nex", "fn f() {\n    x()\n    y()\n}\n");
    package.put("src/b.nex", "fn g() {\n    z()\n    w()\n}\n");

    const nex::CheckRun result = check_with({"--json", "--max-errors=3"}, package.root());

    const std::string first = package.at("src/a.nex");
    const std::string second = package.at("src/b.nex");
    expect_found(result, {{.code = "NX0301", .path = first, .line = 2U},
                          {.code = "NX0301", .path = first, .line = 3U},
                          {.code = "NX0301", .path = second, .line = 2U},
                          {.code = "NX0105", .path = second, .line = 3U}});
}

TEST(PackageCommand, SyntaxErrorStopsNameResolution) {
    const Package package;
    package.put("src/a.nex", kSyntaxError);
    package.put("src/b.nex", "fn f() {\n    g()\n}\n");

    expect_found(check(package), {{.code = "NX0102", .path = package.at("src/a.nex"), .line = 1U}});
}

TEST(PackageCommand, EmitInterfaceAndDepsPrintToStandardOutput) {
    const Package package;
    put_decoder(package);
    const std::string root = package.root();

    const nex::CheckRun interface = check_with({"--emit=interface"}, root);
    const nex::CheckRun deps = check_with({"--emit=deps"}, root);

    EXPECT_EQ(interface.status, 0);
    EXPECT_EQ(interface.err, "");
    EXPECT_EQ(
        interface.out,
        "module decode\n"
        "module records\n"
        "  pub enum DecodeError\n"
        "    missing_length\n"
        "    truncated\n"
        "  pub fn payload(input: View<u8>) -> View<u8> from input throws(records.DecodeError)\n");
    EXPECT_EQ(deps.status, 0);
    EXPECT_EQ(deps.err, "");
    EXPECT_EQ(deps.out, "decode -> records\nrecords\n");
}

// The origin of a returned view is printed whether it is written or inferred, for a function, a
// method and an interface signature, and across modules. A signature with none prints no `from`.
TEST(PackageCommand, EmitInterfacePrintsTheOriginOfEverySignature) {
    const Package package;
    package.put("src/a.nex",
                "pub struct Frame {\n"
                "    pub bytes: [u8; 4],\n"
                "    pub fn head() -> View<u8> { return bytes[..1] }\n"
                "    pub fn tag(other: View<u8>) -> View<u8> from other { return other }\n"
                "}\n"
                "pub interface Body {\n"
                "    fn body() -> View<u8>\n"
                "}\n"
                "pub fn label(f: Frame) -> View<u8> { return [1] }\n"
                "pub fn first(f: Frame, n: usize) -> View<u8> from f { return f.bytes[..n] }\n"
                "pub fn of<T: Body>(t: T) -> View<u8> from t { return t.body() }\n");
    package.put("src/b.nex", "import a\n"
                             "pub fn pass(v: View<a.Frame>) -> View<a.Frame> { return v }\n");

    const nex::CheckRun result = check_with({"--emit=interface"}, package.root());

    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "module a\n"
                          "  pub struct Frame\n"
                          "    pub bytes: [u8; 4]\n"
                          "    pub fn head() -> View<u8> from self\n"
                          "    pub fn tag(other: View<u8>) -> View<u8> from other\n"
                          "  pub interface Body\n"
                          "    fn body() -> View<u8> from self\n"
                          "  pub fn label(f: a.Frame) -> View<u8>\n"
                          "  pub fn first(f: a.Frame, n: usize) -> View<u8> from f\n"
                          "  pub fn of<T: a.Body>(t: T) -> View<u8> from t\n"
                          "module b\n"
                          "  pub fn pass(v: View<a.Frame>) -> View<a.Frame> from v\n");
}

// `from` on a result that holds an owner says nothing to a caller, so the checked interface has
// none; a result that holds a view says `from static`, which an implementer has to say too
// (ADR 0050, row 7).
TEST(PackageCommand, EmitInterfacePrintsFromStaticOfAViewAlone) {
    const Package package;
    package.put("src/a.nex", "pub fn heap() -> Allocator from static { return Allocator.heap() }\n"
                             "pub fn bytes() -> Vec<u8> from static { return Vec.new() }\n"
                             "pub fn name() -> str from static { return \"a\" }\n"
                             "pub interface Named {\n"
                             "    fn make() -> Vec<u8> from static\n"
                             "    fn name() -> str from static\n"
                             "}\n");

    const nex::CheckRun result = check_with({"--emit=interface"}, package.root());

    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "module a\n"
                          "  pub fn heap() -> Allocator\n"
                          "  pub fn bytes() -> Vec<u8>\n"
                          "  pub fn name() -> str from static\n"
                          "  pub interface Named\n"
                          "    fn make() -> Vec<u8>\n"
                          "    fn name() -> str from static\n");
}

// A caller in another module has the loans of the signatures, whatever the bodies do.
TEST(PackageCommand, ViewsFromAnotherModuleAreLoansOfItsSignatures) {
    const Package package;
    package.put("src/main.nex",
                "import views\n"
                "fn result(edit p: Vec<u8>) -> usize {\n"
                "    let v = views.head(p)\n"
                "    p.clear()\n"
                "    return v.len\n"
                "}\n"
                "fn named(edit scratch: Vec<u8>, edit p: Vec<u8>) -> usize {\n"
                "    let v = views.pick(scratch, p)\n"
                "    scratch.clear()\n"
                "    p.clear()\n"
                "    return v.len\n"
                "}\n"
                "fn stored(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n"
                "    let local: [u8; 1] = [1]\n"
                "    views.keep(w, local)\n"
                "    views.keep(w, p)\n"
                "    p.clear()\n"
                "}\n"
                "fn edited<T>(edit t: T) { }\n"
                "fn constrained<T: views.Bytes>(edit t: T, edit n: views.Num) -> usize {\n"
                "    let v = t.all()\n"
                "    let u = n.all()\n"
                "    edited(n)\n"
                "    edited(t)\n"
                "    return v.len + u.len\n"
                "}\n"
                "fn returned(edit scratch: Vec<u8>, input: View<u8>) -> View<u8> from scratch {\n"
                "    return views.pick(scratch, input)\n"
                "}\n");
    const auto put_views = [&package](std::string_view head, std::string_view keep) {
        package.put("src/views.nex",
                    std::format("pub fn head(v: View<u8>) -> View<u8> {{ {} }}\n"
                                "pub fn pick(edit scratch: Vec<u8>, input: View<u8>)"
                                " -> View<u8> from input {{ return input }}\n"
                                "pub fn keep(edit w: ViewMut<View<u8>>, v: View<u8>) {{ {} }}\n"
                                "pub interface Bytes {{ fn all() -> View<u8> }}\n"
                                "pub struct Num: Bytes {{\n"
                                "    pub n: u8\n"
                                "    pub fn all() -> View<u8> {{ return [] }}\n"
                                "}}\n",
                                head, keep));
    };
    put_views("return v", "w[0] = v");

    const nex::CheckRun result = check(package);

    const std::string main = package.at("src/main.nex");
    expect_found(result, {{.code = "NX0201", .path = main, .line = 4U},
                          {.code = "NX0201", .path = main, .line = 10U},
                          {.code = "NX0202", .path = main, .line = 15U},
                          {.code = "NX0201", .path = main, .line = 17U},
                          {.code = "NX0201", .path = main, .line = 24U},
                          {.code = "NX0205", .path = main, .line = 28U}});
    put_views("return []", "");
    EXPECT_EQ(check(package).out, result.out);
}

TEST(PackageCommand, EmitWithErrorsPrintsOnlyDiagnostics) {
    const Package package;
    package.put("src/a.nex", "fn f() {\n    g()\n}\n");

    const nex::CheckRun result = check_with({"--emit=deps"}, package.root());

    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with("error[NX0301]")) << result.err;
}

// The run failed, printed no form and began its text with the error of that code.
void expect_only_the_error(const nex::CheckRun& result, std::string_view code) {
    EXPECT_EQ(result.status, 1);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with(std::format("error[{}]", code))) << result.err;
}

// A syntax error stops the printing as an error in the names does: the text of the error, no form.
TEST(PackageCommand, EmitWithASyntaxErrorPrintsOnlyTheDiagnostic) {
    const Package package;
    package.put("src/a.nex", kSyntaxError);
    package.put("src/b.nex", "pub fn f() { }\n");

    for (const std::string_view form : {"--emit=interface", "--emit=deps"}) {
        SCOPED_TRACE(form);
        const nex::CheckRun result = check_with({form}, package.root());

        expect_only_the_error(result, "NX0102");
        EXPECT_TRUE(result.err.contains(package.at("src/a.nex"))) << form << ": " << result.err;
        EXPECT_FALSE(result.err.contains("module")) << form << ": " << result.err;
    }
}

TEST(PackageCommand, EmitWithABadManifestPrintsOnlyTheDiagnostic) {
    const Package package;
    package.put("nex.toml", "[package]\nname = \"records\"\nversion = \"1\"\n");
    package.put("src/a.nex", "pub fn f() { }\n");

    for (const std::string_view form : {"--emit=interface", "--emit=deps"}) {
        const nex::CheckRun result = check_with({form}, package.root());

        EXPECT_EQ(result.status, 1) << form;
        EXPECT_EQ(result.out, "") << form;
        EXPECT_TRUE(result.err.starts_with("error[NX0003]")) << form << ": " << result.err;
        EXPECT_TRUE(result.err.contains(package.at("nex.toml") + ":3:"))
            << form << ": " << result.err;
    }
}

TEST(PackageCommand, EmitWithAMissingSourceRootAndAnInvalidModulePathPrintsOnlyTheDiagnostic) {
    const Package none;
    none.put("nex.toml", "[package]\nname = \"records\"\nsource = \"code\"\n");
    const Package hyphen;
    hyphen.put("src/my-file.nex", "pub fn f() { }\n");

    const nex::CheckRun missing = check_with({"--emit=deps"}, none.root());
    EXPECT_EQ(missing.status, 1);
    EXPECT_EQ(missing.out, "");
    EXPECT_TRUE(missing.err.starts_with("error[NX0003]")) << missing.err;
    // The diagnostic is at the path of the source root, with no line.
    EXPECT_TRUE(missing.err.contains(none.at("code"))) << missing.err;
    EXPECT_FALSE(missing.err.contains(none.at("code") + ":")) << missing.err;

    const nex::CheckRun invalid = check_with({"--emit=interface"}, hyphen.root());
    EXPECT_EQ(invalid.status, 1);
    EXPECT_EQ(invalid.out, "");
    EXPECT_TRUE(invalid.err.starts_with("error[NX0306]")) << invalid.err;
    // At the path of the file, which has no line to give.
    EXPECT_TRUE(invalid.err.contains(hyphen.at("src/my-file.nex"))) << invalid.err;
    EXPECT_FALSE(invalid.err.contains(hyphen.at("src/my-file.nex") + ":")) << invalid.err;
}

TEST(PackageCommand, EmitOnAFile) {
    const TempDirectory dir;
    const std::string path = dir.file("ok.nex");
    write_bytes(path, "const answer = 42\n");

    const nex::CheckRun interface = check_with({"--emit=interface"}, path);
    const nex::CheckRun deps = check_with({"--emit=deps"}, path);

    EXPECT_EQ(interface.status, 0);
    EXPECT_EQ(interface.err, "");
    EXPECT_EQ(interface.out, "module ok\n");
    EXPECT_EQ(deps.status, 0);
    EXPECT_EQ(deps.err, "");
    EXPECT_EQ(deps.out, "ok\n");
}

// Review Focus 3: the same files give the same bytes whatever order they were created in.
TEST(PackageCommand, OutputDoesNotDependOnCreationOrder) {
    const Package forward;
    const Package backward;
    for (const std::string_view name : {"src/z.nex", "src/m.nex", "src/a.nex"}) {
        forward.put(name, "const one = 1\n");
    }
    for (const std::string_view name : {"src/a.nex", "src/m.nex", "src/z.nex"}) {
        backward.put(name, "const one = 1\n");
    }

    const nex::CheckRun first = check_with({"--emit=deps"}, forward.root());
    const nex::CheckRun again = check_with({"--emit=deps"}, forward.root());
    const nex::CheckRun reversed = check_with({"--emit=deps"}, backward.root());

    EXPECT_EQ(first.status, 0);
    EXPECT_EQ(first.out, "a\nm\nz\n");
    EXPECT_EQ(again.out, first.out);
    EXPECT_EQ(reversed.out, first.out);
}

// Creation order does not decide the order that a directory lists its entries in. These names do:
// NTFS compares them with the case folded to upper case, so it lists "a" (and what is inside it),
// "a-b.nex", "a.nex", "B.nex", "Z-1.nex" and last "_x.nex", because "_" sorts after the letters
// once they are upper case. The byte order of their paths is B.nex, Z-1.nex, _x.nex, a-b.nex,
// a.nex and a/z.nex. On a file system that lists in the byte order the test cannot tell, and it
// still passes; where the order differs, which it does on NTFS, a missing sort fails it. The
// modules are sorted again by the package, so the syntax errors, which come in the order that the
// files were read in, are what shows it.
TEST(PackageCommand, OutputDoesNotDependOnTheOrderTheFileSystemLists) {
    const Package package;
    for (const std::string_view name : {"src/a/z.nex", "src/a.nex", "src/B.nex", "src/_x.nex"}) {
        package.put(name, kSyntaxError);
    }

    expect_found(check(package),
                 {{.code = "NX0102", .path = package.at("src/B.nex"), .line = 1U},
                  {.code = "NX0102", .path = package.at("src/_x.nex"), .line = 1U},
                  {.code = "NX0102", .path = package.at("src/a.nex"), .line = 1U},
                  {.code = "NX0102", .path = package.at("src/a/z.nex"), .line = 1U}});
}

// A pin, not a test of a sort: the names stage sorts the modules again, so removing the sorts of
// stage 1 does not fail it. The syntax-error test above and the tests of in_path_order and
// in_module_order below are the ones that do.
TEST(PackageCommand, PrintedFormsDoNotDependOnTheOrderTheFileSystemLists) {
    const Package package;
    for (const std::string_view name : {"src/a/z.nex", "src/a.nex", "src/B.nex", "src/_x.nex"}) {
        package.put(name, "const one = 1\n");
    }

    const nex::CheckRun deps = check_with({"--emit=deps"}, package.root());

    EXPECT_EQ(deps.status, 0);
    EXPECT_EQ(deps.err, "");
    EXPECT_EQ(deps.out, "B\n_x\na\na.z\n");
}

// The same for stage 1: a file that is no module is NX0306, in the byte order of its path inside
// the package, whatever order the file system lists them in.
TEST(PackageCommand, ReadErrorsAreInByteOrderOfPathsWhateverTheFileSystemLists) {
    const Package package;
    for (const std::string_view name :
         {"src/a/c-d.nex", "src/a-b.nex", "src/B-1.nex", "src/_-2.nex"}) {
        package.put(name, "const one = 1\n");
    }

    expect_found(check(package),
                 {{.code = "NX0306", .path = package.at("src/B-1.nex"), .line = std::nullopt},
                  {.code = "NX0306", .path = package.at("src/_-2.nex"), .line = std::nullopt},
                  {.code = "NX0306", .path = package.at("src/a-b.nex"), .line = std::nullopt},
                  {.code = "NX0306", .path = package.at("src/a/c-d.nex"), .line = std::nullopt}});
}

// The sort steps of stage 1 on every order of their input. Whatever order a file system lists a
// directory in, the entries reach these functions in it, so feeding them each permutation shows
// what the listing cannot: that they sort. The names are chosen so that three orders differ: the
// byte order below, the case-folded order of NTFS, and the order the entries are given in first.
constexpr std::array<std::string_view, 6> kEntriesInByteOrder{"B.nex",   "Z-1.nex", "_x.nex",
                                                              "a-b.nex", "a.nex",   "a/z.nex"};

[[nodiscard]] std::vector<std::string> strings(std::span<const std::string_view> views) {
    return {views.begin(), views.end()};
}

[[nodiscard]] std::vector<nex::SourceEntry> entries_of(std::span<const std::string> names) {
    std::vector<nex::SourceEntry> entries;
    entries.reserve(names.size());
    for (const std::string& name : names) {
        entries.push_back(nex::SourceEntry{.relative = name, .file = fs::path{"root"} / name});
    }
    return entries;
}

[[nodiscard]] std::vector<std::string> relative_of(std::span<const nex::SourceEntry> entries) {
    std::vector<std::string> names;
    names.reserve(entries.size());
    for (const nex::SourceEntry& entry : entries) {
        names.push_back(entry.relative);
        // A sort moves an entry as a whole: the file stays with its path.
        EXPECT_EQ(entry.file, fs::path{"root"} / entry.relative);
    }
    return names;
}

TEST(PackageLoadOrder, EntriesAreInByteOrderOfPathsWhateverOrderTheyArriveIn) {
    const std::vector<std::string> expected = strings(kEntriesInByteOrder);
    std::vector<std::string> names = expected;
    std::size_t permutations = 0;
    // The first permutation is the byte order, then every other, in lexicographic order, so the
    // reversed order is the last.
    while (true) {
        EXPECT_EQ(relative_of(nex::in_path_order(entries_of(names))), expected)
            << "input " << permutations;
        ++permutations;
        if (!std::ranges::next_permutation(names).found) {
            break;
        }
    }
    EXPECT_EQ(permutations, 720U);
}

TEST(PackageLoadOrder, EntriesInTheOrderOfNtfsAndOfCreationAreSortedToo) {
    // The case-folded order that NTFS lists these in (probed with dir on NTFS): a directory
    // before the file of its name, its contents right after it, letters without their case, and
    // "_" after them.
    const std::vector<std::string> ntfs{"a/z.nex", "a-b.nex", "a.nex",
                                        "B.nex",   "Z-1.nex", "_x.nex"};
    const std::vector<std::string> creation{"a/z.nex", "a.nex",   "B.nex",
                                            "_x.nex",  "Z-1.nex", "a-b.nex"};
    const std::vector<std::string> expected = strings(kEntriesInByteOrder);
    std::vector<std::string> reversed_order = expected;
    std::ranges::reverse(reversed_order);
    std::vector<std::string> rotated_order = expected;
    std::ranges::rotate(rotated_order, rotated_order.begin() + 2);
    const std::vector<std::string> reversed = std::move(reversed_order);
    const std::vector<std::string> rotated = std::move(rotated_order);

    for (const std::vector<std::string>* given : {&ntfs, &creation, &reversed, &rotated}) {
        EXPECT_EQ(relative_of(nex::in_path_order(entries_of(*given))), expected);
    }
    EXPECT_NE(ntfs, expected);
    EXPECT_NE(creation, expected);
}

TEST(PackageLoadOrder, ALongListIsSortedFromReversedRotatedAndStridedOrders) {
    // 101 names that are a permutation of 0..100 under three arrangements; 7 and 101 have no
    // common factor, so the stride visits every one.
    constexpr std::size_t kCount = 101;
    std::vector<std::string> sorted;
    sorted.reserve(kCount);
    for (std::size_t index = 0; index < kCount; ++index) {
        sorted.push_back(std::format("m{:03}.nex", index));
    }
    std::vector<std::string> strided_order;
    strided_order.reserve(kCount);
    for (std::size_t index = 0; index < kCount; ++index) {
        strided_order.push_back(sorted[(index * 7U) % kCount]);
    }
    const std::vector<std::string> strided = std::move(strided_order);
    const std::vector<std::string> reversed{sorted.rbegin(), sorted.rend()};
    std::vector<std::string> rotated_order = sorted;
    std::ranges::rotate(rotated_order, rotated_order.begin() + 40);
    const std::vector<std::string> rotated = std::move(rotated_order);

    for (const std::vector<std::string>* given : {&strided, &reversed, &rotated}) {
        EXPECT_NE(*given, sorted);
        EXPECT_EQ(relative_of(nex::in_path_order(entries_of(*given))), sorted);
    }
}

[[nodiscard]] std::vector<nex::LoadedModule> modules_of(std::span<const std::string> paths) {
    std::vector<nex::LoadedModule> modules;
    modules.reserve(paths.size());
    for (std::size_t index = 0; index < paths.size(); ++index) {
        modules.push_back(nex::LoadedModule{
            .path = paths[index],
            .file = nex::FileId{.index = static_cast<std::uint32_t>(index), .revision = 1}});
    }
    return modules;
}

// The module paths of the entries above, by the rules of module_path_of: "a/z.nex" is "a.z".
constexpr std::array<std::string_view, 6> kModulesInByteOrder{"B", "Z-1", "_x", "a", "a-b", "a.z"};

// The modules of the paths as given come out in byte order, each with its own file.
void expect_modules_in_order(std::span<const std::string> paths, std::size_t input) {
    SCOPED_TRACE(input);
    const std::vector<nex::LoadedModule> sorted = nex::in_module_order(modules_of(paths));
    ASSERT_EQ(sorted.size(), paths.size());
    for (std::size_t index = 0; index < sorted.size(); ++index) {
        EXPECT_EQ(sorted[index].path, kModulesInByteOrder.at(index));
        // The file stays with its module: it was numbered by its place in the input.
        const auto given_at =
            static_cast<std::size_t>(std::ranges::find(paths, sorted[index].path) - paths.begin());
        EXPECT_EQ(sorted[index].file.index, given_at);
    }
}

TEST(PackageLoadOrder, ModulesAreInByteOrderOfPathsWhateverOrderTheyArriveIn) {
    std::vector<std::string> paths = strings(kModulesInByteOrder);
    std::size_t permutations = 0;
    while (true) {
        expect_modules_in_order(paths, permutations);
        ++permutations;
        if (!std::ranges::next_permutation(paths).found) {
            break;
        }
    }
    EXPECT_EQ(permutations, 720U);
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

// An argument and the module of the file it names.
struct Stem {
    std::string_view argument;
    std::string_view module;
};

constexpr std::array<Stem, 5> kDriveRelativeStems{{
    {.argument = "C:stem.nex", .module = "stem"},
    {.argument = "c:a.b.nex", .module = "a.b"},
    {.argument = "C:.nex", .module = ".nex"},
    {.argument = R"(C:dir\stem.nex)", .module = "stem"},
    {.argument = "C:dir/stem.nex", .module = "stem"},
}};

// Where a colon is not after the letter of a drive, the module is the same on every system.
constexpr std::array<Stem, 3> kStemsOfEverySystem{{
    {.argument = R"(C:\dir\stem.nex)", .module = "stem"},
    {.argument = "ab:stem.nex", .module = "ab:stem"},
    {.argument = "1:stem.nex", .module = "1:stem"},
}};

void expect_stems(std::span<const Stem> stems) {
    for (const auto& [argument, module] : stems) {
        EXPECT_EQ(nex::standalone_module_path(argument), module) << argument;
    }
}

// A drive-relative argument names a file in the current directory of its drive, so the drive is no
// part of the file name. On other systems a colon is a character like any other.
TEST(PackageCommand, StandaloneModulePathLeavesTheDriveOut) {
    if constexpr (fs::path::preferred_separator == '\\') {
        expect_stems(kDriveRelativeStems);
    } else {
        EXPECT_EQ(nex::standalone_module_path("C:stem.nex"), "C:stem");
    }
    expect_stems(kStemsOfEverySystem);
}

// Puts the working directory back when a test that moved it ends.
class WorkingDirectory {
public:
    explicit WorkingDirectory(const fs::path& to) : previous_{fs::current_path()} {
        fs::current_path(to);
    }

    ~WorkingDirectory() {
        std::error_code error;
        fs::current_path(previous_, error);
    }

    WorkingDirectory(const WorkingDirectory&) = delete;
    WorkingDirectory& operator=(const WorkingDirectory&) = delete;
    WorkingDirectory(WorkingDirectory&&) = delete;
    WorkingDirectory& operator=(WorkingDirectory&&) = delete;

private:
    fs::path previous_;
};

// "C:stem.nex" names the file of that name in the current directory of drive C. The diagnostic
// path stays the argument as it was typed.
TEST(PackageCommand, DriveRelativeFileIsTheModuleOfItsStem) {
    if constexpr (fs::path::preferred_separator != '\\') {
        GTEST_SKIP() << "a drive is a part of a Windows path";
    }
    const TempDirectory directory;
    write_bytes(directory.file("stem.nex"), "pub const x = 1\n");
    write_bytes(directory.file("bad.nex"), kSyntaxError);
    const fs::path here{directory.file("")};
    const std::string drive = here.root_name().string();
    ASSERT_FALSE(drive.empty());
    const WorkingDirectory moved{here};

    const std::string relative = drive + "stem.nex";
    const nex::CheckRun typed = check_with({"--emit=interface"}, relative);
    const nex::CheckRun dotted = check_with({"--emit=interface"}, R"(.\stem.nex)");
    EXPECT_EQ(typed.status, dotted.status);
    EXPECT_EQ(typed.out, dotted.out);
    EXPECT_TRUE(typed.out.starts_with("module stem\n")) << typed.out;
    EXPECT_EQ(typed.err, "");

    const nex::CheckRun broken = check_with({"--json"}, drive + "bad.nex");
    EXPECT_EQ(found_in(broken.out),
              (std::vector<Found>{{.code = "NX0102", .path = drive + "bad.nex", .line = 1U}}));
}

}  // namespace

// A separator at the end of the argument, as tab completion adds one, is not doubled.
TEST(PackageCommand, TrailingSeparatorsOfTheArgumentAreNotKeptInPaths) {
    const Package package;
    package.put("src/a.nex", kSyntaxError);
    std::vector<std::string_view> endings{"/", "//"};
    if constexpr (fs::path::preferred_separator == '\\') {
        endings.insert(endings.end(), {"\\", "\\/"});
    }

    for (const std::string_view ending : endings) {
        const std::string argument = package.root() + std::string{ending};
        expect_found(check_with({"--json"}, argument),
                     {{.code = "NX0102", .path = package.at("src/a.nex"), .line = 1U}});
    }
}

TEST(PackageCommand, APathInsideAFolderKeepsItsRoot) {
    EXPECT_EQ(nex::path_inside("pkg", "nex.toml"), "pkg/nex.toml");
    EXPECT_EQ(nex::path_inside("pkg/", "src"), "pkg/src");
    EXPECT_EQ(nex::path_inside("pkg\\/", "src"), "pkg/src");
    EXPECT_EQ(nex::path_inside("/", "src"), "/src");
    EXPECT_EQ(nex::path_inside("//", "src"), "/src");
    EXPECT_EQ(nex::path_inside("C:\\", "src"), "C:\\src");
    EXPECT_EQ(nex::path_inside("C:/", "src"), "C:/src");
    EXPECT_EQ(nex::path_inside(".", "src"), "./src");
}

TEST(PackageCommand, ManifestThatIsNotAFileIsNx0003AtItsPath) {
    const Package package;
    package.put("src/a.nex", "const a = 1\n");
    ASSERT_TRUE(fs::create_directory(fs::path{package.at("nex.toml")}));

    expect_found(check(package),
                 {{.code = "NX0003", .path = package.at("nex.toml"), .line = std::nullopt}});
}

// nex check reports an @export that breaks a rule (ADR 0035), and not one that is only not built
// yet. No form is printed for a package with such a report.
TEST(PackageCommand, AnExportThatBreaksARuleIsReported) {
    const Package package;
    package.put("src/lib.nex", "@export(C)\npub fn later(x: bool) {}\n");
    expect_clean(check(package));

    package.put("src/lib.nex", "@export(C)\nfn hidden() {}\n");
    expect_found(check(package),
                 {{.code = "NX1004", .path = package.at("src/lib.nex"), .line = 2U}});

    for (const std::string_view form : {"--emit=interface", "--emit=ir"}) {
        SCOPED_TRACE(form);
        expect_only_the_error(check_with({form}, package.root()), "NX1004");
    }
}
