// The line tables of a debug build: CodeView in the objects, and a PDB beside a program. nex runs
// as a user runs it, and llvm-pdbutil and llvm-readobj of the pinned LLVM read what it made.
#include "nex/process.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <processenv.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
