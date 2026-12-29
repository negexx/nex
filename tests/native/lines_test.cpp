// The line tables of a debug build: CodeView in the objects, and a PDB beside a program. nex runs
// as a user runs it, and llvm-pdbutil and llvm-readobj of the pinned LLVM read what it made.
#include "nex/link.hpp"
#include "nex/process.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <processenv.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace nex {
namespace {

namespace fs = std::filesystem;

using Arguments = std::vector<std::wstring>;
using Names = std::set<fs::path>;

constexpr std::uint32_t kTrapped = 0xC0000409;

// The addition is on line 4 and the call of it on line 7.
constexpr std::string_view kTrap{"\n\nfn next(x: u8) -> u8 {\n    return x + 1\n}\n"
                                 "fn main() {\n    _ = next(255)\n}\n"};
constexpr std::string_view kTrapLine{"nex: trap: overflow at t.nex:4:12-4:17\n"};
constexpr std::string_view kProgram{"fn main() -> i32 { return 7 }\n"};
constexpr std::string_view kLibrary{"pub fn double(n: u32) -> u32 {\n    return n + n\n}\n"};

// Both returns are behind one block that drops the file, if there is one, and returns. The closing
// brace is on line 6, and on line 7 after an import.
constexpr std::string_view kTwoReturns{"fn pick(c: bool) -> u32 {\n    if c {\n        return 1\n"
                                       "    }\n    return 2\n}\n"};
constexpr std::string_view kTwoReturnsWithFile{
    "import std.fs.{File}\n"
    "fn pick(take f: File, c: bool) -> u32 {\n    if c {\n        return 1\n"
    "    }\n    return 2\n}\n"};
constexpr std::string_view kOneReturnWithFile{
    "import std.fs.{File}\n"
    "fn pick(take f: File) -> u32 {\n\n    return 2\n}\n"};

// The lines of the instructions of the LLVM IR that hold the text.
[[nodiscard]] std::set<int> lines_at(const std::string& ir, std::string_view text) {
    std::map<std::string, int> locations;
    const std::regex location{R"(^(![0-9]+) = !DILocation\(line: ([0-9]+))"};
    std::vector<std::string> wanted;
    std::size_t at = 0;
    while (at < ir.size()) {
        const std::size_t end = std::min(ir.find('\n', at), ir.size());
        std::string line = ir.substr(at, end - at);
        at = end + 1;
        if (line.ends_with('\r')) {
            line.pop_back();
        }
        std::smatch found;
        if (std::regex_search(line, found, location)) {
            locations.emplace(found[1].str(), std::stoi(found[2].str()));
        } else if (line.contains(text) && line.contains("!dbg ")) {
            wanted.push_back(line.substr(line.rfind("!dbg ") + 5));
        }
    }
    std::set<int> lines;
    for (const std::string& name : wanted) {
        lines.insert(locations.at(name));
    }
    return lines;
}

// The first bytes of a PDB.
constexpr std::string_view kPdbMagic{"Microsoft C/C++ MSF 7.00"};

[[nodiscard]] std::string read_bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.is_open()) << path.filename();
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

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

// The lines that have code in the source file of this name, from "llvm-pdbutil dump -l".
[[nodiscard]] std::set<int> lines_of(const std::string& dump, std::string_view source) {
    std::set<int> lines;
    bool within = false;
    const std::regex entry{R"(\s(\d+) [0-9A-F]{8})"};
    std::size_t at = 0;
    while (at < dump.size()) {
        const std::size_t end = std::min(dump.find('\n', at), dump.size());
        const std::string line = dump.substr(at, end - at);
        at = end + 1;
        if (line.contains(".nex (")) {
            within = line.contains(std::string{"\\"} + std::string{source} + " (");
        } else if (line.starts_with("Mod ")) {
            within = false;
        } else if (within) {
            for (std::sregex_iterator found{line.begin(), line.end(), entry}, none; found != none;
                 ++found) {
                lines.insert(std::stoi((*found)[1].str()));
            }
        }
    }
    return lines;
}

// The two builds gave these bytes, which name no folder of either.
void expect_one_build(const std::vector<std::string>& built, const std::string& folder) {
    EXPECT_TRUE(built.front() == built.back());
    EXPECT_FALSE(built.front().contains(folder));
    EXPECT_FALSE(built.front().contains("the second one"));
}

class NativeLines : public testing::Test {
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

    void set(const std::wstring& name, const std::wstring& value) {
        before_.try_emplace(name, environment_variable(name));
        ASSERT_NE(SetEnvironmentVariableW(name.c_str(), value.c_str()), 0);
    }

    [[nodiscard]] fs::path work() const { return root_ / "work"; }

    [[nodiscard]] fs::path beside(const fs::path& name) const { return root_ / name; }

    // The name of the folder of this test, which no other folder of the system has.
    [[nodiscard]] std::string own_name() const { return root_.parent_path().filename().string(); }

    [[nodiscard]] static Ended run(const fs::path& program, const Arguments& arguments,
                                   const fs::path& directory) {
        const auto ended = run_process(program, arguments, directory);
        if (!ended) {
            ADD_FAILURE() << ended.error();
            return {};
        }
        return *ended;
    }

    // Runs nex build in the folder.
    [[nodiscard]] static Ended build(Arguments arguments, const fs::path& in) {
        arguments.insert(arguments.begin(), L"build");
        return run(NEX_NATIVE_NEX, arguments, in);
    }

    // A program of a package and a library, in a folder that this makes.
    static void build_both_in(const fs::path& in) {
        write_text(in / "pkg" / "src" / "t.nex", kTrap);
        write_text(in / "lib.nex", kLibrary);
        expect_built({L"-o", L"t.exe", L"pkg"}, in);
        expect_built({L"-o", L"l.lib", L"lib.nex"}, in);
    }

    void expect_built(const Arguments& arguments) const { expect_built(arguments, work()); }

    static void expect_built(const Arguments& arguments, const fs::path& in) {
        const Ended ended = build(arguments, in);
        EXPECT_EQ(ended.status, 0U);
        EXPECT_EQ(ended.output, "");
    }

    void expect_refused(const Arguments& arguments, std::uint32_t status,
                        std::string_view said) const {
        const Names before = names_in(work());
        const Ended ended = build(arguments, work());
        EXPECT_EQ(ended.status, status) << ended.output;
        EXPECT_TRUE(ended.output.contains(said)) << said << " is not in: " << ended.output;
        EXPECT_EQ(names_in(work()), before);
    }

    [[nodiscard]] std::string lines_dump(const fs::path& pdb) const {
        const Ended ended = run(NEX_NATIVE_PDBUTIL, {L"dump", L"-l", pdb.native()}, work());
        EXPECT_EQ(ended.status, 0U) << ended.output;
        return ended.output;
    }

    void expect_trap(const fs::path& program) const {
        const Ended ended = run(program, {}, work());
        EXPECT_EQ(ended.status, kTrapped);
        EXPECT_EQ(ended.output, kTrapLine);
    }

private:
    nex_test::TempDirectory directory_;
    fs::path root_{directory_.file("")};
    fs::path temporary_{root_ / L"a \u00E9\u0436 \u65E5\u672C"};
    std::map<std::wstring, std::optional<std::wstring>> before_;
};

TEST_F(NativeLines, AReturnThatTwoExitsShareIsOnTheClosingBrace) {
    write_text(work() / "lib.nex", kTwoReturns);
    const Ended ir = build({L"--emit=llvm-ir", L"lib.nex"}, work());
    ASSERT_EQ(ir.status, 0U) << ir.output;
    EXPECT_EQ(lines_at(ir.output, " ret i32 "), std::set{6});
}

TEST_F(NativeLines, ADropThatTwoExitsShareIsOnTheClosingBrace) {
    write_text(work() / "lib.nex", kTwoReturnsWithFile);
    const Ended ir = build({L"--emit=llvm-ir", L"lib.nex"}, work());
    ASSERT_EQ(ir.status, 0U) << ir.output;
    EXPECT_EQ(lines_at(ir.output, "@nex_rt_file_drop"), std::set{7});
    EXPECT_EQ(lines_at(ir.output, " ret i32 "), std::set{7});
}

TEST_F(NativeLines, TheDropOfTheOnlyReturnIsOnItsLine) {
    write_text(work() / "lib.nex", kOneReturnWithFile);
    const Ended ir = build({L"--emit=llvm-ir", L"lib.nex"}, work());
    ASSERT_EQ(ir.status, 0U) << ir.output;
    EXPECT_EQ(lines_at(ir.output, "@nex_rt_file_drop"), std::set{4});
    EXPECT_EQ(lines_at(ir.output, " ret i32 "), std::set{4});
}

TEST_F(NativeLines, ADebugProgramHasAPdbWithItsLines) {
    write_text(work() / "t.nex", kTrap);
    expect_built({L"t.nex"});
    EXPECT_EQ(names_in(work()), (Names{"t.nex", "t.exe", "t.pdb"}));
    EXPECT_TRUE(read_bytes(work() / "t.pdb").starts_with(kPdbMagic));
    // The program names its PDB without a folder.
    const std::string program = read_bytes(work() / "t.exe");
    EXPECT_TRUE(program.contains(std::string_view{"t.pdb\0", 6}));
    EXPECT_FALSE(program.contains("\\t.pdb"));
    const std::set<int> lines = lines_of(lines_dump(work() / "t.pdb"), "t.nex");
    EXPECT_TRUE(lines.contains(4));
    EXPECT_TRUE(lines.contains(7));
    expect_trap(work() / "t.exe");
}

TEST_F(NativeLines, ReleaseHasNoDebugInformation) {
    write_text(work() / "t.nex", kTrap);
    write_text(work() / "lib.nex", kLibrary);
    expect_built({L"--release", L"t.nex"});
    expect_built({L"--release", L"-o", L"l.lib", L"lib.nex"});
    EXPECT_EQ(names_in(work()), (Names{"t.nex", "lib.nex", "t.exe", "l.lib"}));
    const std::string program = read_bytes(work() / "t.exe");
    EXPECT_FALSE(program.contains("RSDS"));
    EXPECT_FALSE(program.contains(".pdb"));
    EXPECT_FALSE(read_bytes(work() / "l.lib").contains(".debug$S"));
    const Ended release = build({L"--release", L"--emit=llvm-ir", L"t.nex"}, work());
    EXPECT_EQ(release.status, 0U);
    EXPECT_FALSE(release.output.contains("!dbg"));
    EXPECT_FALSE(release.output.contains("!DI"));
    const Ended debug = build({L"--emit=llvm-ir", L"t.nex"}, work());
    EXPECT_EQ(debug.status, 0U);
    EXPECT_TRUE(debug.output.contains("!DISubprogram(name: \"t.next\""));
    EXPECT_TRUE(debug.output.contains("!DILocation(line: 4, column: 12"));
}

// The folders differ in their names, and the folder that nex links in is new each time.
TEST_F(NativeLines, TheSameSourceGivesTheSameBytes) {
    std::vector<std::string> programs;
    std::vector<std::string> tables;
    std::vector<std::string> libraries;
    for (const std::string_view name : {"first", "the second one"}) {
        // The time that a linker writes counts seconds.
        std::this_thread::sleep_for(std::chrono::milliseconds{programs.empty() ? 0 : 1100});
        const fs::path in = beside(name);
        build_both_in(in);
        programs.push_back(read_bytes(in / "t.exe"));
        tables.push_back(read_bytes(in / "t.pdb"));
        libraries.push_back(read_bytes(in / "l.lib"));
    }
    for (const std::vector<std::string>* const built : {&programs, &tables, &libraries}) {
        expect_one_build(*built, own_name());
    }
}

TEST_F(NativeLines, ALibraryHoldsItsLines) {
    write_text(work() / "lib.nex", kLibrary);
    expect_built({L"-o", L"l.lib", L"lib.nex"});
    EXPECT_EQ(names_in(work()), (Names{"lib.nex", "l.lib"}));
    const Ended read = run(NEX_NATIVE_READOBJ, {L"--codeview", L"l.lib"}, work());
    EXPECT_EQ(read.status, 0U);
    EXPECT_TRUE(read.output.contains("FunctionLineTable"));
    EXPECT_TRUE(read.output.contains(".\\lib.nex"));
    EXPECT_TRUE(read.output.contains("LineNumberStart: 2"));
}

// A file on its own has any name, and an argument is in the code page.
TEST_F(NativeLines, APathMayHaveLettersOutsideAscii) {
    write_text(work() / L"\u00E9.nex", kTrap);
    expect_built({L"-o", L"\u00E9 b.exe", L"\u00E9.nex"});
    EXPECT_EQ(names_in(work()), (Names{L"\u00E9.nex", L"\u00E9 b.exe", L"\u00E9 b.pdb"}));
    const std::set<int> lines = lines_of(lines_dump(work() / L"\u00E9 b.pdb"), "\xC3\xA9.nex");
    EXPECT_TRUE(lines.contains(4));
}

TEST_F(NativeLines, AnEarlierPdbIsReplaced) {
    write_text(work() / "t.nex", kProgram);
    expect_built({L"t.nex"});
    write_text(work() / "t.nex", kTrap);
    expect_built({L"t.nex"});
    EXPECT_EQ(names_in(work()), (Names{"t.nex", "t.exe", "t.pdb"}));
    EXPECT_TRUE(lines_of(lines_dump(work() / "t.pdb"), "t.nex").contains(4));
    expect_trap(work() / "t.exe");
}

TEST_F(NativeLines, APdbThatWouldReplaceASourceIsRefused) {
    write_text(work() / "x.pdb", kProgram);
    expect_refused({L"-o", L"x.exe", L"x.pdb"}, 2, "would replace a source");
    EXPECT_EQ(read_bytes(work() / "x.pdb"), kProgram);
    expect_built({L"--release", L"-o", L"x.exe", L"x.pdb"});
    EXPECT_EQ(read_bytes(work() / "x.pdb"), kProgram);
}

// The program and its PDB would be one file.
TEST_F(NativeLines, AProgramWithTheNameOfAPdbIsRefused) {
    write_text(work() / "t.nex", kProgram);
    for (const std::wstring_view name : {L"t.pdb", L"t.PDB", L"t.pdb.", L"t.Pdb "}) {
        expect_refused({L"-o", std::wstring{name}, L"t.nex"}, 2, ".pdb");
    }
}

TEST_F(NativeLines, AFileThatIsNoPdbIsNotReplaced) {
    write_text(work() / "t.nex", kProgram);
    write_text(work() / "t.pdb", "notes");
    expect_refused({L"t.nex"}, 1, "t.pdb is no PDB");
    EXPECT_EQ(read_bytes(work() / "t.pdb"), "notes");
    fs::remove(work() / "t.pdb");
    fs::create_directory(work() / "t.pdb");
    expect_refused({L"t.nex"}, 1, "t.pdb is no PDB");
}

// A stream holds its file so that it cannot be renamed, as a debugger does.
TEST_F(NativeLines, APdbThatIsHeldIsNamed) {
    write_text(work() / "t.nex", kProgram);
    expect_built({L"t.nex"});
    const std::string program = read_bytes(work() / "t.exe");
    write_text(work() / "t.nex", kTrap);
    const std::ifstream held(work() / "t.pdb", std::ios::binary);
    ASSERT_TRUE(held.is_open());
    expect_refused({L"t.nex"}, 1, "t.pdb cannot be written");
    EXPECT_TRUE(read_bytes(work() / "t.exe") == program);
}

// The path is made absolute once, which drops a dot or a space at the end of a name.
TEST_F(NativeLines, AnOutputIsCheckedAsItIsWritten) {
    write_text(work() / "t.nex", kProgram);
    expect_refused({L"-o", L"t.pdb/.", L"t.nex"}, 2, ".pdb");
    expect_built({L"-o", L"x.foo.", L"t.nex"});
    EXPECT_EQ(names_in(work()), (Names{"t.nex", "x.foo", "x.pdb"}));
    write_text(work() / "y.pdb", kProgram);
    expect_refused({L"-o", L"y.foo.", L"y.pdb"}, 2, "would replace a source");
}

// ----- Putting a program and its PDB in place -----

// The files of a replacement, with the earlier two there and the new two staged.
[[nodiscard]] Replacement replacement_in(const fs::path& folder) {
    Replacement files{.staged_output = folder / "new.exe",
                      .output = folder / "a.exe",
                      .staged_companion = folder / "new.pdb",
                      .companion = folder / "a.pdb",
                      .aside = folder / "a.old",
                      .kind = "PDB"};
    write_text(files.staged_output, "new program");
    write_text(files.output, "old program");
    write_text(files.staged_companion, "new pdb");
    write_text(files.companion, "old pdb");
    return files;
}

// The system's actions, but a rename of one of the files and a removal of another fail.
[[nodiscard]] FileActions failing(const std::vector<fs::path>& renames,
                                  const std::vector<fs::path>& removals) {
    FileActions actions = file_actions();
    actions.rename = [renames = renames, real = actions.rename](const fs::path& from,
                                                                const fs::path& to) {
        return std::ranges::contains(renames, from)
                   ? std::make_error_code(std::errc::permission_denied)
                   : real(from, to);
    };
    actions.remove = [removals = removals, real = actions.remove](const fs::path& file) {
        return std::ranges::contains(removals, file)
                   ? std::make_error_code(std::errc::permission_denied)
                   : real(file);
    };
    return actions;
}

[[nodiscard]] std::string error_of(const std::expected<std::string, std::string>& done) {
    return done ? std::string{} : done.error();
}

TEST_F(NativeLines, AnEarlierPdbThatCannotBePutBackIsNamed) {
    const Replacement files = replacement_in(work());
    const std::string error =
        error_of(replace_together(files, failing({files.staged_output, files.aside}, {})));
    EXPECT_TRUE(error.contains("a.exe cannot be written")) << error;
    EXPECT_TRUE(error.contains("the earlier PDB is in ")) << error;
    EXPECT_TRUE(error.contains("a.old")) << error;
    EXPECT_EQ(read_bytes(files.aside), "old pdb");
    EXPECT_EQ(read_bytes(files.output), "old program");

    // The same where the PDB did not get to its place.
    const Replacement again = replacement_in(beside("again"));
    const std::string second =
        error_of(replace_together(again, failing({again.staged_companion, again.aside}, {})));
    EXPECT_TRUE(second.contains("a.pdb cannot be written")) << second;
    EXPECT_TRUE(second.contains("a.old")) << second;
    EXPECT_EQ(read_bytes(again.aside), "old pdb");
}

TEST_F(NativeLines, ANewPdbThatCannotBeRemovedIsNamed) {
    const Replacement files = replacement_in(work());
    fs::remove(files.companion);
    const std::string error =
        error_of(replace_together(files, failing({files.staged_output}, {files.companion})));
    EXPECT_TRUE(error.contains("a.exe cannot be written")) << error;
    EXPECT_TRUE(error.contains("the new PDB stays at ")) << error;
    EXPECT_TRUE(error.contains("a.pdb")) << error;
}

TEST_F(NativeLines, ALeftoverOfAReplacementIsReported) {
    const Replacement files = replacement_in(work());
    const auto done = replace_together(files, failing({}, {files.aside}));
    ASSERT_TRUE(done.has_value()) << done.error();
    EXPECT_TRUE(done->contains("a.old")) << *done;
    EXPECT_EQ(read_bytes(files.output), "new program");
    EXPECT_EQ(read_bytes(files.companion), "new pdb");

    const Replacement clean = replacement_in(beside("clean"));
    const auto quiet = replace_together(clean, file_actions());
    ASSERT_TRUE(quiet.has_value()) << quiet.error();
    EXPECT_EQ(*quiet, "");
    EXPECT_EQ(names_in(beside("clean")), (Names{"a.exe", "a.pdb"}));
}

TEST_F(NativeLines, AFailedBuildKeepsBothEarlierOutputs) {
    write_text(work() / "t.nex", kProgram);
    expect_built({L"t.nex"});
    const std::string program = read_bytes(work() / "t.exe");
    const std::string table = read_bytes(work() / "t.pdb");
    write_text(work() / "t.nex", kTrap);

    // The program cannot be put in its place after the PDB was.
    fs::create_directory(work() / "d.exe");
    write_text(work() / "d.pdb", table);
    expect_refused({L"-o", L"d.exe", L"t.nex"}, 1, "d.exe");
    EXPECT_TRUE(read_bytes(work() / "d.pdb") == table);

    // There was no PDB before, so none is left.
    fs::remove(work() / "d.pdb");
    expect_refused({L"-o", L"d.exe", L"t.nex"}, 1, "d.exe");

    fs::create_directory(beside("empty"));
    set(L"LIB", beside("empty").native());
    expect_refused({L"t.nex"}, 1, "libcmt.lib");
    EXPECT_TRUE(read_bytes(work() / "t.exe") == program);
    EXPECT_TRUE(read_bytes(work() / "t.pdb") == table);
}

}  // namespace
}  // namespace nex
