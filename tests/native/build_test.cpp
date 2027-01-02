// nex build as a user runs it: the nex binary in a process of its own, with the real lld-link and
// nex_rt, and the programs and libraries that come out.
#include "ir/c_header.hpp"
#include "nex/process.hpp"
#include "repo_root.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <processenv.h>
#include <winnls.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nex {
namespace {

namespace fs = std::filesystem;

using Arguments = std::vector<std::wstring>;
using Names = std::set<fs::path>;

constexpr std::uint32_t kTrapped = 0xC0000409;

constexpr std::string_view kProgram{"fn main() -> i32 { return 7 }\n"};
constexpr std::string_view kLibrary{"pub fn double(n: u32) -> u32 { return n + n }\n"};
constexpr std::string_view kExport{"@export(C)\npub fn size(x: u32) -> u32 { return x }\n"};
constexpr std::string_view kTrap{"fn next(x: u8) -> u8 { return x + 1 }\n"
                                 "fn main() { _ = next(255) }\n"};

// An argument travels in the active code page, so it has a space and a letter that the pages of
// Western Europe hold. A folder that no argument names may have any letters.
constexpr std::wstring_view kSpaced{L"a \u00E9"};
constexpr std::wstring_view kAnyLetters{L"a \u00E9\u0436 \u65E5\u672C"};

[[nodiscard]] std::string read_text(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.is_open()) << path;
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

// Makes the folders above the file too.
void write_text(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    ASSERT_FALSE(file.fail());
}

[[nodiscard]] Names names_in(const fs::path& folder) {
    Names names;
    for (const fs::directory_entry& entry : fs::directory_iterator{folder}) {
        names.insert(entry.path().filename());
    }
    return names;
}

// The files of a folder with their bytes. A folder in it is not expected.
[[nodiscard]] std::map<fs::path, std::string> files_in(const fs::path& folder) {
    std::map<fs::path, std::string> files;
    for (const fs::path& name : names_in(folder)) {
        files.emplace(name, read_text(folder / name));
    }
    return files;
}

[[nodiscard]] fs::path corpus_file(std::string_view name) {
    return nex_test::repo_root() / "tests" / "conformance" / "pass" / name;
}

void expect_end(const fs::path& program, const Arguments& arguments, std::uint32_t status,
                std::string_view output) {
    const auto ended = run_process(program, arguments, program.parent_path());
    ASSERT_TRUE(ended.has_value()) << ended.error();
    EXPECT_EQ(ended->status, status);
    EXPECT_EQ(ended->output, output);
}

class NativeBuild : public testing::Test {
protected:
    void SetUp() override {
        fs::create_directories(work());
        fs::create_directories(temporary_);
        set(L"NEX_LINKER", fs::path{NEX_NATIVE_LINKER}.native());
        set(L"TMP", temporary_.native());
        set(L"TEMP", temporary_.native());
    }

    // Whatever a run does, it leaves no file of its own behind.
    void TearDown() override {
        EXPECT_EQ(names_in(temporary_), Names{});
        for (const auto& [name, value] : before_) {
            SetEnvironmentVariableW(name.c_str(), value ? value->c_str() : nullptr);
        }
    }

    // Sets a variable for the processes that the test starts.
    void set(const std::wstring& name, const std::wstring& value) {
        before_.try_emplace(name, environment_variable(name));
        ASSERT_NE(SetEnvironmentVariableW(name.c_str(), value.c_str()), 0);
    }

    // The folder that nex runs in.
    [[nodiscard]] fs::path work() const { return root_ / "work"; }

    // Another folder of the test.
    [[nodiscard]] fs::path beside(const fs::path& name) const { return root_ / name; }

    // Runs nex build in the folder of the test.
    [[nodiscard]] Ended build(Arguments arguments, const fs::path& nex = NEX_NATIVE_NEX) const {
        arguments.insert(arguments.begin(), L"build");
        const auto ended = run_process(nex, arguments, work());
        if (!ended) {
            ADD_FAILURE() << ended.error();
            return {};
        }
        return *ended;
    }

    void expect_built(const Arguments& arguments) const {
        const Ended ended = build(arguments);
        EXPECT_EQ(ended.status, 0U);
        EXPECT_EQ(ended.output, "");
    }

    // The build fails with the status, says this among other things, and changes no file.
    void expect_refused(Arguments arguments, std::string_view said, std::uint32_t status = 1,
                        const fs::path& nex = NEX_NATIVE_NEX) const {
        write_text(work() / "kept.out", "before");
        const Names before = names_in(work());
        arguments.insert(arguments.begin(), {L"-o", L"kept.out"});
        const Ended ended = build(arguments, nex);
        EXPECT_EQ(ended.status, status);
        EXPECT_TRUE(ended.output.contains(said)) << said << " is not in: " << ended.output;
        EXPECT_EQ(read_text(work() / "kept.out"), "before");
        EXPECT_EQ(names_in(work()), before);
    }

    // The same without -o, where no file is there before.
    void expect_nothing_made(const Arguments& arguments) const {
        const Names before = names_in(work());
        EXPECT_NE(build(arguments).status, 0U);
        EXPECT_EQ(names_in(work()), before);
    }

    // The build fails with the status, says this among other things, and leaves every file of the
    // folder as it was. The output is where the arguments say.
    void expect_unchanged(const Arguments& arguments, std::string_view said,
                          std::uint32_t status) const {
        const std::map<fs::path, std::string> before = files_in(work());
        const Ended ended = build(arguments);
        EXPECT_EQ(ended.status, status);
        EXPECT_TRUE(ended.output.contains(said)) << said << " is not in: " << ended.output;
        EXPECT_TRUE(files_in(work()) == before);
    }

private:
    nex_test::TempDirectory directory_;
    fs::path root_{directory_.file("")};
    fs::path temporary_{root_ / kAnyLetters};
    std::map<std::wstring, std::optional<std::wstring>> before_;
};

// ----- Programs and libraries -----

TEST_F(NativeBuild, TheCounterProgramRuns) {
    fs::copy_file(corpus_file("counter_main.nex"), work() / "counter_main.nex");
    expect_built({L"counter_main.nex"});
    EXPECT_EQ(names_in(work()),
              (Names{"counter_main.nex", "counter_main.exe", "counter_main.pdb"}));
    expect_end(work() / "counter_main.exe", {}, 1, "nex: error: IoError.failed\n");
    write_text(work() / "records.bin", "record");
    expect_end(work() / "counter_main.exe", {}, 0, "");
}

// About 1 MiB of local arrays, which with the frames is more than the stack that Windows gives by
// default.
[[nodiscard]] std::string large_locals() {
    std::string source{"fn main() -> i32 {\n    let a0: [u64; 8] = [1, 1, 1, 1, 1, 1, 1, 1]\n"};
    for (int at = 1; at <= 13; ++at) {
        source += std::format("    let a{} = [..a{}, ..a{}]\n", at, at - 1, at - 1);
    }
    return source + "    if a13[65535] != 1 { return 1 }\n    return 3\n}\n";
}

TEST_F(NativeBuild, LargeLocalsRunInBothProfiles) {
    write_text(work() / "big.nex", large_locals());
    expect_built({L"-o", L"debug.exe", L"big.nex"});
    expect_end(work() / "debug.exe", {}, 3, "");
    expect_built({L"--release", L"-o", L"release.exe", L"big.nex"});
    expect_end(work() / "release.exe", {}, 3, "");
}

// The program above runs on less than the 8 MiB that nex reserves, so the header is read too.
TEST_F(NativeBuild, AProgramReserves8MiBOfStack) {
    write_text(work() / "small.nex", kProgram);
    expect_built({L"-o", L"debug.exe", L"small.nex"});
    expect_built({L"--release", L"-o", L"release.exe", L"small.nex"});
    for (const wchar_t* const program : {L"debug.exe", L"release.exe"}) {
        const auto read =
            run_process(NEX_NATIVE_READOBJ, Arguments{L"--file-headers", program}, work());
        ASSERT_TRUE(read.has_value()) << read.error();
        EXPECT_EQ(read->status, 0U);
        EXPECT_TRUE(read->output.contains("SizeOfStackReserve: 8388608")) << read->output;
    }
}

TEST_F(NativeBuild, AnExportForCHasItsPlainNameInTheLibrary) {
    write_text(work() / "lib.nex", "@export(C)\npub fn size(x: u32) -> u32 { return x }\n");
    for (const Arguments& options : {Arguments{}, Arguments{L"--release"}}) {
        Arguments arguments = options;
        arguments.emplace_back(L"lib.nex");
        expect_built(arguments);
        const auto read =
            run_process(NEX_NATIVE_READOBJ, Arguments{L"--symbols", L"lib.lib"}, work());
        ASSERT_TRUE(read.has_value()) << read.error();
        EXPECT_EQ(read->status, 0U);
        EXPECT_TRUE(std::regex_search(read->output,
                                      std::regex(R"re(Name: size\s[^}]*StorageClass: External)re")))
            << read->output;
    }
}

// The programs of Nex.md, as the corpus has them, each with a main that gives a status of its own
// for each thing that is wrong. print has no lowering, so the status is all that a program says.
constexpr std::string_view kPayloadMain{
    "fn score(input: View<u8>) -> i32 {\n"
    "    let bytes = payload(input) catch |err| {\n"
    "        return match err { .missing_length => 101, .truncated => 102 }\n"
    "    }\n"
    "    var sum: i32 = 0\n"
    "    for i in 0..bytes.len { sum += i32(bytes[i]) }\n"
    "    return sum\n"
    "}\n"
    // The rows of the table in Nex.md. 78, 101 and 120 are "Nex".
    "fn main() -> i32 {\n"
    "    if score([]) != 101 { return 1 }\n"
    "    if score([0]) != 0 { return 2 }\n"
    "    if score([3, 78, 101, 120, 255]) != 299 { return 3 }\n"
    "    if score([3, 78, 101]) != 102 { return 4 }\n"
    "    return 42\n"
    "}\n"};

// The Vec is emptied only where its payload is there, and the caller keeps it either way.
constexpr std::string_view kInspectMain{
    "fn packet_of(bytes: View<u8>) -> Vec<u8> throws(AllocError) {\n"
    "    var packet: Vec<u8> = Vec.new()\n"
    "    packet.extend(bytes)?\n"
    "    return packet\n"
    "}\n"
    "fn size_of(edit packet: Vec<u8>) -> usize {\n"
    "    return inspect(packet) catch 99\n"
    "}\n"
    "fn check() -> i32 throws(AllocError) {\n"
    "    var whole = packet_of([3, 78, 101, 120, 255])?\n"
    "    if size_of(whole) != 3 { return 1 }\n"
    "    if whole.len != 0 { return 2 }\n"
    "    var cut = packet_of([3, 78, 101])?\n"
    "    if size_of(cut) != 99 { return 3 }\n"
    "    if cut.len != 3 { return 4 }\n"
    "    return 42\n"
    "}\n"
    "fn main() -> i32 {\n"
    "    return check() catch 5\n"
    "}\n"};

TEST_F(NativeBuild, ThePayloadAndInspectProgramsRunInBothProfiles) {
    struct Row {
        std::string_view file;
        std::string_view main;
    };

    for (const auto& [file, main] :
         {Row{.file = "payload_decoder.nex", .main = kPayloadMain},
          Row{.file = "inspect_save_length.nex", .main = kInspectMain}}) {
        SCOPED_TRACE(file);
        write_text(work() / "program.nex", read_text(corpus_file(file)) + std::string{main});
        expect_built({L"-o", L"debug.exe", L"program.nex"});
        expect_end(work() / "debug.exe", {}, 42, "");
        expect_built({L"--release", L"-o", L"release.exe", L"program.nex"});
        expect_end(work() / "release.exe", {}, 42, "");
    }
}

// The file has test blocks, whose built-ins have no native code.
TEST_F(NativeBuild, ACProgramCallsThePayloadDecoder) {
    fs::copy_file(corpus_file("payload_decoder.nex"), work() / "payload_decoder.nex");
    expect_built({L"payload_decoder.nex"});
    EXPECT_EQ(names_in(work()), (Names{"payload_decoder.nex", "payload_decoder.lib"}));

    const Arguments link{L"/nologo",
                         L"/out:host.exe",
                         L"/subsystem:console",
                         fs::path{NEX_NATIVE_LIB_HOST}.native(),
                         L"payload_decoder.lib",
                         (fs::path{NEX_NATIVE_NEX}.parent_path() / "nex_rt.lib").native(),
                         L"kernel32.lib"};
    const auto linked = run_process(fs::path{NEX_NATIVE_LINKER}, link, work());
    ASSERT_TRUE(linked.has_value()) << linked.error();
    ASSERT_EQ(linked->status, 0U) << linked->output;
    const fs::path host = work() / "host.exe";
    expect_end(host, {}, 1, "missing_length\r\n");
    expect_end(host, {L"0"}, 0, "0 at 1:\r\n");
    expect_end(host, {L"2", L"78", L"101", L"120"}, 0, "2 at 1: 78 101\r\n");
    expect_end(host, {L"3", L"78", L"101"}, 1, "truncated\r\n");
}

// The path in a trap starts at the folder of the package, or is the name of a file on its own, so
// where they are does not matter.
TEST_F(NativeBuild, ATrapNamesThePathInThePackage) {
    write_text(work() / "in" / "t.nex", kTrap);
    write_text(beside("pkg") / "src" / "tools" / "t.nex", kTrap);
    for (const std::wstring_view path : {L"in/t.nex", LR"(in\t.nex)"}) {
        expect_built({L"-o", L"t.exe", std::wstring{path}});
        expect_end(work() / "t.exe", {}, kTrapped, "nex: trap: overflow at t.nex:1:31-1:36\n");
    }
    for (const std::wstring_view path : {L"../pkg", L"../pkg//"}) {
        expect_built({L"-o", L"t.exe", std::wstring{path}});
        expect_end(work() / "t.exe", {}, kTrapped,
                   "nex: trap: overflow at src/tools/t.nex:1:31-1:36\n");
    }
}

TEST_F(NativeBuild, TheSameSourceGivesTheSameBytes) {
    for (const bool executable : {true, false}) {
        const std::string_view text = executable ? kTrap : kLibrary;
        const std::string extension = executable ? ".exe" : ".lib";
        write_text(work() / "a" / "src" / "one.nex", text);
        write_text(work() / "b c" / "src" / "one.nex", text);
        // The same name in another folder, as a program names its PDB.
        fs::create_directory(work() / "other");
        expect_built({L"a"});
        expect_built({L"-o", L"other/" + std::wstring{executable ? L"a.exe" : L"a.lib"}, L"b c"});
        EXPECT_TRUE(read_text(work() / ("a" + extension)) ==
                    read_text(work() / "other" / ("a" + extension)));
        fs::remove_all(work() / "other");
    }
}

// ----- Where the output goes -----

TEST_F(NativeBuild, TheOutputIsNamedAfterThePackage) {
    write_text(beside("in") / "a.b.nex", kProgram);
    write_text(beside("in") / "util", kLibrary);
    write_text(beside("unnamed.d") / "src" / "main.nex", kProgram);
    write_text(beside("named") / "src" / "lib.nex", kLibrary);
    write_text(beside("named") / "nex.toml", "[package]\nname = \"records\"\n");

    struct Row {
        std::wstring_view argument;
        std::string_view output;
    };

    constexpr std::array kRows{
        Row{.argument = L"../in/a.b.nex", .output = "a.b.exe"},
        Row{.argument = L"../in/util", .output = "util.lib"},
        Row{.argument = L"../unnamed.d", .output = "unnamed.d.exe"},
        Row{.argument = L"../unnamed.d/", .output = "unnamed.d.exe"},
        Row{.argument = L"../unnamed.d/src/..", .output = "unnamed.d.exe"},
        Row{.argument = L"../named", .output = "records.lib"},
    };
    for (const auto& [argument, output] : kRows) {
        expect_built({std::wstring{argument}});
        // A program comes with its PDB.
        const fs::path pdb = fs::path{output}.replace_extension(".pdb");
        const bool is_program = fs::path{output}.extension() == ".exe";
        EXPECT_EQ(names_in(work()), is_program ? (Names{output, pdb}) : Names{output});
        fs::remove(work() / output);
        fs::remove(work() / pdb);
    }
}

TEST_F(NativeBuild, AFolderMayHaveAnyLetters) {
    const fs::path here = work() / kAnyLetters;
    write_text(here / "src" / "main.nex", kProgram);
    const auto ended = run_process(fs::path{NEX_NATIVE_NEX}, Arguments{L"build", L"."}, here);
    ASSERT_TRUE(ended.has_value()) << ended.error();
    EXPECT_EQ(ended->output, "");
    const fs::path program = here / (std::wstring{kAnyLetters} + L".exe");
    ASSERT_TRUE(fs::exists(program));
    expect_end(program, {}, 7, "");
}

TEST_F(NativeBuild, AnArgumentMayHaveSpacesAndLetters) {
    const std::wstring name{kSpaced};
    write_text(work() / (name + L".nex"), kProgram);
    expect_built({name + L".nex"});
    expect_end(work() / (name + L".exe"), {}, 7, "");
    fs::create_directory(work() / name);
    expect_built({L"-o", name + L"/" + name, name + L".nex"});
    EXPECT_EQ(names_in(work() / name), (Names{name, name + L".pdb"}));
}

// Windows gives nex its arguments in the code page, and would put a like letter for one that the
// page lacks: the Latin A with a line above arrives as a plain A, the name of another file.
TEST_F(NativeBuild, ALetterThatTheCodePageLacksIsRefused) {
    if (GetACP() != 1252) {
        GTEST_SKIP() << "the letter is chosen for code page 1252";
    }
    write_text(work() / "a.nex", kProgram);
    write_text(work() / "A.exe", "another file");
    const Names before = names_in(work());
    const Ended ended = build({L"-o", L"\u0100.exe", L"a.nex"});
    EXPECT_EQ(ended.status, 2U);
    EXPECT_TRUE(ended.output.starts_with("nex: an argument has a character that the code page"))
        << ended.output;
    EXPECT_EQ(read_text(work() / "A.exe"), "another file");
    EXPECT_EQ(names_in(work()), before);
}

// The name of the output is as it is given, whatever it looks like.
TEST_F(NativeBuild, AnEarlierOutputIsReplaced) {
    write_text(work() / "a.nex", kProgram);
    write_text(work() / "-o.lib", "before");
    expect_built({L"-o", L"-o.lib", L"a.nex"});
    EXPECT_EQ(names_in(work()), (Names{"a.nex", "-o.lib", "-o.pdb"}));
    EXPECT_TRUE(read_text(work() / "-o.lib").starts_with("MZ"));
}

// ----- The header of a library with exports -----

// The header of kExport.
void expect_header_of_size(const std::string& header) {
    EXPECT_TRUE(header.starts_with(std::string{ir::kCHeaderMarker} + "\n")) << header;
    EXPECT_TRUE(header.contains("\nuint32_t size(uint32_t x);\n")) << header;
    EXPECT_FALSE(header.contains('\r'));
}

TEST_F(NativeBuild, ALibraryWithExportsComesWithAHeader) {
    write_text(work() / "a.nex", kExport);
    for (const Arguments& options : {Arguments{}, Arguments{L"--release"}}) {
        Arguments arguments = options;
        arguments.emplace_back(L"a.nex");
        expect_built(arguments);
        EXPECT_EQ(names_in(work()), (Names{"a.nex", "a.lib", "a.h"}));
        expect_header_of_size(read_text(work() / "a.h"));
    }
    // The next build replaces it.
    write_text(work() / "a.nex", "@export(C)\npub fn other() {}\n");
    expect_built({L"a.nex"});
    const std::string header = read_text(work() / "a.h");
    EXPECT_TRUE(header.contains("other(")) << header;
    EXPECT_FALSE(header.contains("size(")) << header;
}

TEST_F(NativeBuild, TheHeaderHasTheNameOfTheLibrary) {
    write_text(work() / "pkg" / "src" / "lib.nex", kExport);
    write_text(work() / "pkg" / "nex.toml", "[package]\nname = \"records\"\n");
    fs::create_directory(work() / "out");
    expect_built({L"pkg"});
    expect_built({L"-o", L"out/x.y.lib", L"pkg"});
    expect_built({L"-o", L"out/plain", L"pkg"});
    EXPECT_EQ(names_in(work()), (Names{"pkg", "out", "records.lib", "records.h"}));
    EXPECT_EQ(names_in(work() / "out"), (Names{"x.y.lib", "x.y.h", "plain", "plain.h"}));
}

TEST_F(NativeBuild, TheSameExportsGiveTheSameHeader) {
    for (const std::wstring_view name : {L"first", L"second one"}) {
        const fs::path in = work() / name;
        write_text(in / "src" / "lib.nex", kExport);
        fs::create_directory(in / "out");
        expect_built({L"-o", std::wstring{name} + L"/out/a.lib", std::wstring{name}});
    }
    const auto first = files_in(work() / "first" / "out");
    EXPECT_EQ(first.size(), 2U);
    EXPECT_TRUE(first == files_in(work() / "second one" / "out"));
}

TEST_F(NativeBuild, AFileThatIsNoHeaderOfNexIsNotReplaced) {
    write_text(work() / "a.nex", kExport);
    write_text(work() / "a.h", "int size(void);\n");
    expect_unchanged({L"a.nex"}, "a.h is no header of nex build and is not replaced", 1);
    write_text(work() / "a.lib", "before");
    expect_unchanged({L"a.nex"}, "a.h is no header of nex build and is not replaced", 1);
}

// A file on its own may have any name.
TEST_F(NativeBuild, AHeaderThatWouldReplaceASourceIsRefused) {
    write_text(work() / "x.h", kExport);
    expect_unchanged({L"x.h"}, "nex: the header would replace a source: ", 2);
    expect_unchanged({L"-o", L"../work/X.lib", L"x.h"},
                     "nex: the header would replace a source: ", 2);
    expect_built({L"-o", L"y.lib", L"x.h"});
    EXPECT_EQ(names_in(work()), (Names{"x.h", "y.h", "y.lib"}));
}

// A host that finds it first would lose the header of the C library, which the header includes.
TEST_F(NativeBuild, AHeaderWithTheNameOfOneOfCIsRefused) {
    write_text(work() / "stdint.nex", kExport);
    expect_unchanged({L"stdint.nex"}, "stdint.h", 2);
    for (const std::wstring_view output :
         {L"stddef.lib", L"STDINT.LIB", L"StdDef", L"stdint.x", L"../work/stddef.lib."}) {
        expect_unchanged({L"-o", std::wstring{output}, L"stdint.nex"},
                         "nex: the header would hide one of C: ", 2);
    }
    expect_built({L"-o", L"stdint2.lib", L"stdint.nex"});
    // Without a header there is nothing to refuse.
    write_text(work() / "stdint.nex", kLibrary);
    expect_built({L"stdint.nex"});
}

TEST_F(NativeBuild, ALibraryWithTheNameOfItsHeaderIsRefused) {
    write_text(work() / "a.nex", kExport);
    for (const std::wstring_view output : {L"a.h", L"A.H", L"a.h."}) {
        expect_unchanged({L"-o", std::wstring{output}, L"a.nex"},
                         "nex: the library would be its own header, so name it without .h: ", 2);
    }
}

// A stream holds its file so that it cannot be renamed or replaced.
TEST_F(NativeBuild, ALibraryOrHeaderThatIsHeldChangesNeither) {
    write_text(work() / "a.nex", kExport);
    expect_built({L"a.nex"});
    write_text(work() / "a.nex", "@export(C)\npub fn other() {}\n");
    for (const std::string_view name : {"a.h", "a.lib"}) {
        const std::ifstream held(work() / name, std::ios::binary);
        ASSERT_TRUE(held.is_open());
        expect_unchanged({L"a.nex"}, std::format("{} cannot be written", name), 1);
    }
    expect_built({L"a.nex"});
}

TEST_F(NativeBuild, AHeaderLeftBesideALibraryWithoutExportsIsKept) {
    write_text(work() / "a.nex", kExport);
    expect_built({L"a.nex"});
    const std::string header = read_text(work() / "a.h");
    const std::string library = read_text(work() / "a.lib");
    write_text(work() / "a.nex", kLibrary);
    const Ended ended = build({L"a.nex"});
    EXPECT_EQ(ended.status, 0U);
    EXPECT_TRUE(ended.output.starts_with("nex: warning: ")) << ended.output;
    EXPECT_TRUE(ended.output.contains("a.h ")) << ended.output;
    EXPECT_EQ(read_text(work() / "a.h"), header);
    EXPECT_FALSE(read_text(work() / "a.lib") == library);
}

// Nor does a printed form look at what a header would replace.
TEST_F(NativeBuild, APrintedFormWritesNoHeader) {
    write_text(work() / "stdint.h", kExport);
    for (const std::wstring_view form : {L"--emit=ir", L"--emit=asm", L"--emit=llvm-ir"}) {
        expect_unchanged({std::wstring{form}, L"stdint.h"}, "size", 0);
    }
}

// A block that traps shows that it ran, at its place among the others: the status is that of the
// first that fails its check.
TEST_F(NativeBuild, AProgramRunsItsDropBlocks) {
    constexpr std::string_view kBlocks{"struct Last {\n"
                                       "    n: u8\n"
                                       "    drop { assert(n != 2) }\n"
                                       "}\n"
                                       "fn run(n: u8) { let last = Last { n: n } }\n"
                                       "fn main() -> i32 {\n"
                                       "    run(1)\n"
                                       "    return 7\n"
                                       "}\n"};
    for (const Arguments& arguments : {Arguments{L"a.nex"}, Arguments{L"--release", L"a.nex"}}) {
        write_text(work() / "a.nex", kBlocks);
        expect_built(arguments);
        expect_end(work() / "a.exe", {}, 7, "");
        std::string second{kBlocks};
        second.replace(second.find("run(1)"), 6, "run(2)");
        write_text(work() / "a.nex", second);
        expect_built(arguments);
        expect_end(work() / "a.exe", {}, kTrapped, "nex: trap: assertion at a.nex:3:12-3:26\n");
    }
}

// ----- Packages that are not built -----

TEST_F(NativeBuild, APackageWithADiagnosticIsNotBuilt) {
    struct Row {
        std::string_view text;
        std::string_view said;
    };

    constexpr std::array kRows{
        Row{.text = "const = 1\n", .said = "error[NX0102]: "},
        Row{.text = "fn main() { gone() }\n", .said = "error[NX0301]: "},
        Row{.text = "fn main() {}\nfn same<T>(x: T) {}\n", .said = "error[NX1001]: "},
        // No drop block is left out without a word: of a generic struct, or of a constant.
        Row{.text = "struct Box<T> { v: T, drop { } }\nfn main() { _ = Box { v: true } }\n",
            .said = "error[NX1001]: "},
        Row{.text = "struct Box { v: i32, drop { } }\nconst n: i32 = Box { v: 1 }.v\n"
                    "fn main() -> i32 { return n }\n",
            .said = "error[NX0701]: "},
        Row{.text = "fn main() -> u8 { return 1 }\n", .said = "error[NX1003]: "},
    };
    for (const auto& [text, said] : kRows) {
        write_text(work() / "a.nex", text);
        expect_nothing_made({L"a.nex"});
        expect_refused({L"a.nex"}, said);
        fs::remove(work() / "kept.out");
    }
    expect_refused({L"none.nex"}, "error[NX0001]: ");
}

TEST_F(NativeBuild, AStringIsReportedWhereItIsUsed) {
    write_text(work() / "a.nex", "fn main() {\n"
                                 "    let a: Option<String> = .none\n"
                                 "}\n");
    expect_nothing_made({L"a.nex"});
    expect_refused({L"a.nex"},
                   "error[NX1002]: a String is not supported in native code yet: a limit of this "
                   "compiler, not a rule of the language\n"
                   " --> a.nex:2:5\n"
                   "  |\n"
                   "2 |     let a: Option<String> = .none\n"
                   "  |     ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^\n");
}

// So many functions with one report each, one on a line.
[[nodiscard]] std::string string_functions(std::size_t count) {
    std::string text;
    for (std::size_t at = 0; at < count; ++at) {
        std::format_to(std::back_inserter(text), "fn f{}(take s: String) {{}}\n", at);
    }
    return text;
}

[[nodiscard]] std::size_t count_of(std::string_view text, std::string_view part) {
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string_view::npos;
         at = text.find(part, at + part.size())) {
        ++count;
    }
    return count;
}

// The limit of nex check, with the note that the other stages give.
TEST_F(NativeBuild, TheReportsOfTheBackendAreLimited) {
    struct Row {
        std::size_t functions;
        std::string_view note;
    };

    constexpr std::array kRows{
        Row{.functions = 1000, .note = ""},
        Row{.functions = 1001,
            .note = "note[NX0105]: 1 further error was not reported\n    --> a.nex:1001:1\n"},
        Row{.functions = 1003,
            .note = "note[NX0105]: 3 further errors were not reported\n    --> a.nex:1001:1\n"},
    };
    for (const auto& [functions, note] : kRows) {
        write_text(work() / "a.nex", string_functions(functions));
        const Ended ended = build({L"a.nex"});
        EXPECT_EQ(ended.status, 1U);
        EXPECT_EQ(count_of(ended.output, "error[NX1002]"), 1000U);
        EXPECT_EQ(count_of(ended.output, "NX0105"), note.empty() ? 0U : 1U);
        EXPECT_TRUE(ended.output.contains(note)) << functions;
    }
}

// ----- Builds that fail -----

TEST_F(NativeBuild, AMissingLinkerIsAnError) {
    write_text(work() / "a.nex", kProgram);
    set(L"NEX_LINKER", (work() / "none.exe").native());
    expect_refused({L"a.nex"}, "nex: NEX_LINKER names no file: ");
    expect_nothing_made({L"a.nex"});
}

// A copy of nex has no library beside it. One in the folder that it runs in does not count.
TEST_F(NativeBuild, TheRuntimeIsBesideNex) {
    const fs::path copy = beside("alone") / "nex.exe";
    fs::create_directory(copy.parent_path());
    fs::copy_file(NEX_NATIVE_NEX, copy);
    const fs::path runtime = fs::path{NEX_NATIVE_NEX}.parent_path() / "nex_rt.lib";
    fs::copy_file(runtime, work() / "nex_rt.lib");
    write_text(work() / "a.nex", kProgram);
    expect_refused({L"a.nex"}, "nex: the runtime library was not found: ", 1, copy);

    fs::copy_file(runtime, copy.parent_path() / "nex_rt.lib");
    EXPECT_EQ(build({L"a.nex"}, copy).status, 0U);
    expect_end(work() / "a.exe", {}, 7, "");
}

// lld-link looks for the system's libraries in the folder of the object first.
TEST_F(NativeBuild, ALibraryThatLiesAroundIsNotLinked) {
    write_text(work() / "a.nex", kProgram);
    const fs::path temporary = fs::path{environment_variable(L"TMP").value_or(L"")};
    for (const fs::path& folder : {work(), temporary}) {
        write_text(folder / "libcmt.lib", "no library");
        write_text(folder / "kernel32.lib", "no library");
    }
    expect_built({L"a.nex"});
    EXPECT_EQ(names_in(temporary), (Names{"libcmt.lib", "kernel32.lib"}));
    fs::remove(temporary / "libcmt.lib");
    fs::remove(temporary / "kernel32.lib");
}

TEST_F(NativeBuild, WhatTheLinkerSaysIsShown) {
    write_text(work() / "a.nex", kProgram);
    set(L"LIB", work().native());
    expect_refused({L"a.nex"}, "could not open 'libcmt.lib'");
    EXPECT_TRUE(build({L"a.nex"}).output.ends_with("or unset it\n"));
}

TEST_F(NativeBuild, AFolderThatIsNotThereIsAnError) {
    write_text(work() / "a.nex", kProgram);
    const Ended ended = build({L"-o", L"none/a.exe", L"a.nex"});
    EXPECT_EQ(ended.status, 1U);
    EXPECT_TRUE(ended.output.contains("none/a.exe cannot be written")) << ended.output;
    EXPECT_EQ(names_in(work()), Names{"a.nex"});
}

TEST_F(NativeBuild, ATemporaryFolderThatIsNotThereIsAnError) {
    write_text(work() / "a.nex", kProgram);
    const fs::path none = beside("none");
    set(L"TMP", none.native());
    set(L"TEMP", none.native());
    expect_refused({L"a.nex"}, "nex: no temporary folder: ");
}

// A file on its own may have any name, so also the one that its program would get.
TEST_F(NativeBuild, TheSourceIsNotReplaced) {
    write_text(work() / "a.exe", kProgram);
    for (const Arguments& arguments :
         {Arguments{L"a.exe"}, Arguments{L"-o", L"../work/A.EXE", L"a.exe"}}) {
        const Ended ended = build(arguments);
        EXPECT_EQ(ended.status, 2U);
        EXPECT_TRUE(ended.output.starts_with("nex: the output would replace a source: "))
            << ended.output;
        EXPECT_EQ(read_text(work() / "a.exe"), kProgram);
    }
}

// Neither is a file of a package: a module, one in a folder, or the manifest, however it is
// spelled.
TEST_F(NativeBuild, NoFileOfThePackageIsReplaced) {
    const std::wstring package{kSpaced};
    const std::map<fs::path, std::string_view> files{
        {"src/main.nex", kProgram},
        {"src/tools/deep.nex", kLibrary},
        {"nex.toml", "[package]\nname = \"records\"\n"}};
    for (const auto& [name, text] : files) {
        write_text(work() / package / name, text);
    }
    for (const std::wstring_view output :
         {L"a \u00E9/src/main.nex", L"a \u00E9/src/tools/deep.nex", L"a \u00E9/nex.toml",
          LR"(.\A )"
          L"\u00C9"
          LR"(\SRC\tools\..\Main.NEX)"}) {
        const Ended ended = build({L"-o", std::wstring{output}, package});
        EXPECT_EQ(ended.status, 2U);
        EXPECT_TRUE(ended.output.starts_with("nex: the output would replace a source: "))
            << ended.output;
        for (const auto& [name, text] : files) {
            EXPECT_EQ(read_text(work() / package / name), text);
        }
    }
    // Any other file of the folder may be replaced.
    write_text(work() / package / "src" / "main.exe", "before");
    expect_built({L"-o", package + L"/src/main.exe", package});
    expect_end(work() / package / "src" / "main.exe", {}, 7, "");
}

}  // namespace
}  // namespace nex
