// The demonstration of the exports for C (slice 11): what nex build makes of
// tests/conformance/pass/payload_export.nex and export_shapes.nex, linked with the C hosts of this
// folder in both profiles and run as processes, and what the library and its LLVM IR hold.
#include "nex/process.hpp"
#include "repo_root.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <ranges>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nex {
namespace {

namespace fs = std::filesystem;

using Arguments = std::vector<std::wstring>;
using Names = std::set<std::string>;

constexpr std::uint32_t kTrapped = 0xC0000409;

// The bytes of Result<View<u8>, DecodeError>: a tag, and the pointer and the length at 8.
constexpr std::size_t kResultSize = 24;

[[nodiscard]] fs::path corpus_file(std::string_view name) {
    return nex_test::repo_root() / "tests" / "conformance" / name;
}

// What the program printed. Its end must have the status.
[[nodiscard]] std::string output_of(const fs::path& program, const Arguments& arguments,
                                    const fs::path& folder, std::uint32_t status) {
    const auto ended = run_process(program, arguments, folder);
    if (!ended) {
        ADD_FAILURE() << ended.error();
        return {};
    }
    EXPECT_EQ(ended->status, status) << ended->output;
    return ended->output;
}

// Gives the check the folder of the libraries and hosts of each profile, and the options of nex
// build for it.
void in_both_profiles(const std::function<void(const fs::path&, const Arguments&)>& check) {
    for (const std::string_view profile : {"debug", "release"}) {
        SCOPED_TRACE(profile);
        check(fs::path{NEX_NATIVE_EXPORTS} / profile,
              profile == "release" ? Arguments{L"--release"} : Arguments{});
    }
}

// A host whose own checks all hold.
void expect_done(std::string_view host) {
    in_both_profiles([host](const fs::path& folder, const Arguments&) {
        EXPECT_EQ(output_of(folder / host, {}, folder, 0), "done\r\n");
    });
}

TEST(NativeExportDemo, ACProgramGetsWhatTheHeaderSays) { expect_done("export_host.exe"); }

TEST(NativeExportDemo, TheBodyOfAnInputIsNotRead) { expect_done("zero_copy_host.exe"); }

TEST(NativeExportDemo, NoCallOfTheDecoderAllocates) { expect_done("alloc_host.exe"); }

TEST(NativeExportDemo, ACppProgramCanUseTheHeader) {
    in_both_profiles([](const fs::path& folder, const Arguments&) {
        EXPECT_EQ(output_of(folder / "export_header.exe", {}, folder, 0), "");
    });
}

// That the line is on standard error is in the tests that CMakeLists.txt adds.
TEST(NativeExportDemo, NothingRunsAfterATrap) {
    in_both_profiles([](const fs::path& folder, const Arguments&) {
        const fs::path host = folder / "export_trap_host.exe";
        EXPECT_EQ(output_of(host, {L"254"}, folder, 0), "returned 255\r\nat exit\r\n");
        EXPECT_EQ(output_of(host, {L"255"}, folder, kTrapped),
                  "nex: trap: overflow at export_shapes.nex:30:12-30:17\n");
    });
}

// ----- What the library and the LLVM IR hold -----

// The first group of the pattern in each place of the text where it matches.
[[nodiscard]] std::vector<std::string> all_of(const std::string& text, const std::string& pattern) {
    const std::regex expression{pattern};
    return std::ranges::subrange(std::sregex_iterator{text.begin(), text.end(), expression},
                                 std::sregex_iterator{}) |
           std::views::transform([](const std::smatch& match) { return match[1].str(); }) |
           std::ranges::to<std::vector>();
}

[[nodiscard]] Names undefined_symbols(const fs::path& library) {
    const std::string symbols =
        output_of(NEX_NATIVE_READOBJ, {L"--symbols", library.native()}, library.parent_path(), 0);
    EXPECT_TRUE(symbols.contains("Name: nex_payload_size\n") ||
                symbols.contains("Name: nex_payload_size\r\n"))
        << symbols;
    return all_of(symbols,
                  R"re(Name: (\S+)\r?\n\s*Value: \S+\r?\n\s*Section: IMAGE_SYM_UNDEFINED)re") |
           std::ranges::to<Names>();
}

// The one name is that of the traps, which a release build shows to be out of reach. No name of an
// allocator, of a copy of the C library or of a file is there.
TEST(NativeExportDemo, TheLibraryNeedsNothingButTheTrap) {
    in_both_profiles([](const fs::path& folder, const Arguments& options) {
        EXPECT_EQ(undefined_symbols(folder / "payload_export.lib"),
                  options.empty() ? Names{"nex_rt_trap"} : Names{});
    });
}

// The sizes of the copies in LLVM IR, in order of size. One without a constant size fails.
[[nodiscard]] std::vector<std::size_t> copy_sizes(const std::string& ir) {
    const std::vector<std::string> calls =
        all_of(ir, R"re((call [^\n]*@llvm\.mem(?:cpy|move|set)[^\n]*))re");
    std::vector<std::size_t> sizes;
    for (const std::string& call : calls) {
        const std::vector<std::string> size = all_of(call, R"re(, i64 (\d+), i1 )re");
        EXPECT_EQ(size.size(), 1U) << call;
        for (const std::string& digits : size) {
            std::size_t value = 0;
            std::from_chars(digits.data(), std::to_address(digits.end()), value);
            sizes.push_back(value);
        }
    }
    std::ranges::sort(sizes);
    return sizes;
}

[[nodiscard]] std::string llvm_ir(Arguments options, const fs::path& source) {
    options.insert(options.begin(), L"build");
    options.append_range(Arguments{L"--emit=llvm-ir", source.filename().native()});
    return output_of(NEX_NATIVE_NEX, options, source.parent_path(), 0);
}

// The largest copy of a debug build is that of the result.
void expect_copy_sizes(const std::string& ir, bool release) {
    const std::vector<std::size_t> sizes = copy_sizes(ir);
    if (release) {
        // The optimizer has made scalars of them all.
        EXPECT_EQ(sizes, std::vector<std::size_t>{}) << ir;
    } else {
        ASSERT_FALSE(sizes.empty());
        EXPECT_EQ(sizes.back(), kResultSize) << ir;
    }
}

void expect_known_calls(const std::string& ir) {
    const Names called =
        all_of(ir, R"re(call [^@\n]*@("[^"]+"|[\w.$]+)\()re") | std::ranges::to<Names>();
    const Names known{"nex_rt_trap", "llvm.trap", "llvm.memmove.p0.p0.i64",
                      "\"nex$payload_export$payload\"", "\"nex$payload_export$nex_payload_size\""};
    EXPECT_TRUE(std::ranges::includes(known, called)) << ir;
}

void expect_scalar_moves(const std::string& ir) {
    const Names moved = all_of(ir, R"re((?:= load|store) ([^\s,]+))re") | std::ranges::to<Names>();
    EXPECT_FALSE(moved.empty());
    EXPECT_TRUE(std::ranges::includes(Names{"i8", "i64", "ptr"}, moved)) << ir;
}

// Not a copy of the body, however it is made: an intrinsic, a call of a function, or a load and a
// store of more than one scalar.
TEST(NativeExportDemo, TheLlvmIrCopiesNothingLargerThanTheResult) {
    in_both_profiles([](const fs::path&, const Arguments& options) {
        const std::string ir = llvm_ir(options, corpus_file("pass/payload_export.nex"));
        ASSERT_TRUE(ir.contains("@nex_payload_size(")) << ir;
        expect_copy_sizes(ir, !options.empty());
        expect_known_calls(ir);
        expect_scalar_moves(ir);
    });
}

// The control of the test above: it sees a copy that is larger.
TEST(NativeExportDemo, ALargerCopyIsSeenInTheLlvmIr) {
    const nex_test::TempDirectory directory;
    const fs::path source{directory.file("a.nex")};
    nex_test::write_bytes(source.string(),
                          "pub fn same(take x: [u8; 64]) -> [u8; 64] { return x }\n");
    const std::vector<std::size_t> sizes = copy_sizes(llvm_ir({}, source));
    ASSERT_FALSE(sizes.empty());
    EXPECT_EQ(sizes.back(), 64U);
}

// ----- The program that is rejected -----

// Why a live view prevents the change, with the three places. The code and the line of the same
// case are also checked by nex_corpus.
TEST(NativeExportDemo, AClearWhileAViewIsLiveIsExplained) {
    EXPECT_EQ(output_of(NEX_NATIVE_NEX, {L"check", L"inspect_clear_while_view_live.nex"},
                        corpus_file("fail"), 1),
              "error[NX0201]: `packet` is edited while `bytes` holds a view of it\n"
              "  --> inspect_clear_while_view_live.nex:27:5\n"
              "   |\n"
              "27 |     packet.clear()\n"
              "   |     ^^^^^^^^^^^^\n"
              "note: the view starts here\n"
              "  --> inspect_clear_while_view_live.nex:26:25\n"
              "   |\n"
              "26 |     let bytes = payload(packet)?\n"
              "   |                         ^^^^^^\n"
              "note: `bytes` is last used here\n"
              "  --> inspect_clear_while_view_live.nex:28:12\n"
              "   |\n"
              "28 |     return bytes.len\n"
              "   |            ^^^^^^^^^\n");
}

}  // namespace
}  // namespace nex
