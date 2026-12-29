// The exports for C (ADR 0035) as a C program calls them: each library is emitted in both profiles,
// linked as a DLL and called through pointers that GetProcAddress finds by the plain name. No call
// here ends in a trap, which would end the test.
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "nex/process.hpp"
#include "temp_directory.hpp"

#include <gtest/gtest.h>
#include <libloaderapi.h>
#include <minwindef.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace nex::native {
namespace {

namespace fs = std::filesystem;

constexpr std::array kProfiles{Profile::debug, Profile::release};

// Status codes of the error E of the sources below.
constexpr std::int32_t kSuccess = 0;
constexpr std::int32_t kMissing = 1;
constexpr std::int32_t kTruncated = 2;
constexpr std::int32_t kInvalidArgument = 3;

constexpr std::string_view kErrors{"pub enum E { missing, truncated }\n"};

struct FreeLibraryOf {
    void operator()(HMODULE library) const noexcept { FreeLibrary(library); }
};

using Library = std::unique_ptr<std::remove_pointer_t<HMODULE>, FreeLibraryOf>;

// Null, and a failed test, where the source does not build.
[[nodiscard]] Library build(const std::string& source, const std::vector<std::wstring>& symbols,
                            Profile profile, const fs::path& folder) {
    const lower_fixture::Made made = lower_fixture::made_one(source, {.for_build = true});
    EXPECT_EQ(lower_fixture::reports(made), std::vector<std::string>{});
    const auto object =
        emit(made.lowered.module, made.typed.checked.map,
             {.profile = profile, .form = Form::object, .path_prefix = "src/", .probes = {}});
    if (!object) {
        ADD_FAILURE() << object.error();
        return nullptr;
    }
    std::string bytes(object->size(), '\0');
    std::ranges::copy(*object, std::as_writable_bytes(std::span{bytes}).begin());
    nex_test::write_bytes((folder / "library.obj").string(), bytes);
    std::vector<std::wstring> arguments{L"@" + fs::path{NEX_NATIVE_LINK_OPTIONS}.native(),
                                        L"library.obj", L"/out:library.dll"};
    for (const std::wstring& symbol : symbols) {
        arguments.push_back(L"/export:" + symbol);
    }
    const auto linked = run_process(fs::path{NEX_NATIVE_LINKER}, arguments, folder);
    if (!linked || linked->status != 0) {
        ADD_FAILURE() << (linked ? linked->output : linked.error());
        return nullptr;
    }
    Library library{LoadLibraryW((folder / "library.dll").make_preferred().c_str())};
    EXPECT_NE(library, nullptr);
    return library;
}

// Builds the source in each profile and gives the library to the check.
void in_both_profiles(const std::string& source, const std::vector<std::wstring>& symbols,
                      const std::function<void(HMODULE)>& check) {
    for (const Profile profile : kProfiles) {
        SCOPED_TRACE(profile == Profile::debug ? "debug" : "release");
        const nex_test::TempDirectory directory;
        if (const Library library = build(source, symbols, profile, directory.file("")); library) {
            check(library.get());
        }
    }
}

// The function of a name, as C declares it. Call is a pointer to a function.
template <typename Call> [[nodiscard]] Call function_of(HMODULE library, const char* symbol) {
    const auto found =
        std::bit_cast<Call>(std::bit_cast<std::uintptr_t>(GetProcAddress(library, symbol)));
    EXPECT_NE(found, nullptr) << symbol;
    return found;
}

// size of the source of the first test.
using Size = std::int32_t (*)(const std::uint8_t*, std::size_t, std::size_t*);

constexpr std::array<std::uint8_t, 3> kSizeInput{7, 8, 9};
constexpr std::size_t kUntouched = 77;
constexpr std::size_t kLargest = std::numeric_limits<std::ptrdiff_t>::max();

void expect_size_stored(Size size) {
    std::size_t out = kUntouched;
    EXPECT_EQ(size(kSizeInput.data(), 3, &out), kSuccess);
    EXPECT_EQ(out, 3U);
}

void expect_size_throws(Size size, std::size_t& out) {
    EXPECT_EQ(size(kSizeInput.data(), 0, &out), kMissing);
    EXPECT_EQ(size(nullptr, 0, &out), kMissing);
    EXPECT_EQ(size(kSizeInput.data(), 1, &out), kTruncated);
}

void expect_size_refuses(Size size, std::size_t& out) {
    EXPECT_EQ(size(nullptr, 1, &out), kInvalidArgument);
    EXPECT_EQ(size(nullptr, 2, &out), kInvalidArgument);
    EXPECT_EQ(size(kSizeInput.data(), kLargest + 1, &out), kInvalidArgument);
    EXPECT_EQ(size(kSizeInput.data(), std::numeric_limits<std::size_t>::max(), &out),
              kInvalidArgument);
}

void expect_size_needs_out(Size size) {
    EXPECT_EQ(size(kSizeInput.data(), 3, nullptr), kInvalidArgument);
    EXPECT_EQ(size(kSizeInput.data(), 0, nullptr), kInvalidArgument);
}

// The function reads the length alone.
void expect_size_of_largest(Size size) {
    std::size_t out = kUntouched;
    EXPECT_EQ(size(kSizeInput.data(), kLargest, &out), kSuccess);
    EXPECT_EQ(out, kLargest);
}

void check_size(HMODULE library) {
    const auto size = function_of<Size>(library, "size");
    ASSERT_NE(size, nullptr);
    expect_size_stored(size);
    std::size_t out = kUntouched;
    expect_size_throws(size, out);
    expect_size_refuses(size, out);
    EXPECT_EQ(out, kUntouched);
    expect_size_needs_out(size);
    expect_size_of_largest(size);
}

TEST(NativeExports, AStatusSaysHowTheCallEnded) {
    const std::string source = std::string{kErrors} +
                               "@export(C)\n"
                               "pub fn size(input: View<u8>) -> usize throws(E) {\n"
                               "    if input.len == 0 { throw .missing }\n"
                               "    if input.len == 1 { throw .truncated }\n"
                               "    return input.len\n"
                               "}\n";
    in_both_profiles(source, {L"size"}, check_size);
}

// check of the source of the next test.
using Check = std::int32_t (*)(const std::uint8_t*, std::size_t, std::uint8_t, const std::uint8_t*,
                               std::size_t);

constexpr std::array<std::uint8_t, 1> kFirst{4};
constexpr std::array<std::uint8_t, 2> kSecond{8, 9};

void expect_views_read(Check check) {
    EXPECT_EQ(check(kFirst.data(), 1, 5, kSecond.data(), 2), kSuccess);
    EXPECT_EQ(check(kFirst.data(), 1, 6, kSecond.data(), 2), kMissing);
    EXPECT_EQ(check(kFirst.data(), 1, 5, kSecond.data(), 1), kTruncated);
    EXPECT_EQ(check(kFirst.data(), 1, 5, nullptr, 0), kTruncated);
}

void expect_views_refused(Check check) {
    EXPECT_EQ(check(nullptr, 1, 5, kSecond.data(), 2), kInvalidArgument);
    EXPECT_EQ(check(kFirst.data(), 1, 5, nullptr, 2), kInvalidArgument);
    EXPECT_EQ(check(kFirst.data(), 1, 5, kSecond.data(), std::size_t{1} << 63U), kInvalidArgument);
}

void check_views(HMODULE library) {
    const auto check = function_of<Check>(library, "check");
    ASSERT_NE(check, nullptr);
    expect_views_read(check);
    expect_views_refused(check);
}

TEST(NativeExports, EachViewIsCheckedAndPassedInItsPlace) {
    const std::string source = std::string{kErrors} +
                               "@export(C)\n"
                               "pub fn check(a: View<u8>, by: u8, b: View<u8>) throws(E) {\n"
                               "    if a.len != 1 || by != 5 { throw .missing }\n"
                               "    if b.len != 2 || b[1] != 9 { throw .truncated }\n"
                               "}\n";
    in_both_profiles(source, {L"check"}, check_views);
}

void check_small_integers(HMODULE library) {
    using Registers = std::int64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t,
                                       std::uint64_t, std::uint64_t);
    const auto wrong = function_of<Registers>(library, "wrong");
    ASSERT_NE(wrong, nullptr);
    // 0xC8 is 200, 0xFD is -3, 0xEA60 is 60000, 0xFED4 is -300, 0xC9 is 201 and 0xFC is -4.
    for (const std::uint64_t above : {0ULL, 0x5A5A'5A5A'5A5A'0000ULL, ~0xFFFFULL}) {
        const std::uint64_t byte_above = above | (above >> 16U & 0xFF00U);
        EXPECT_EQ(wrong(byte_above | 0xC8U, byte_above | 0xFDU, above | 0xEA60U, above | 0xFED4U,
                        byte_above | 0xC9U, byte_above | 0xFCU),
                  0);
    }
    const auto same = function_of<std::int8_t (*)(std::uint64_t)>(library, "same");
    ASSERT_NE(same, nullptr);
    EXPECT_EQ(same(0x5A5A'5AFDU), -3);
}

// A register and a place on the stack have 64 bits, and C leaves what is above a small integer as
// it is. The last two are on the stack.
TEST(NativeExports, TheBitsAboveASmallIntegerDoNotMatter) {
    const std::string source = "@export(C)\n"
                               "pub fn wrong(a: u8, b: i8, c: u16, d: i16, e: u8, f: i8) -> i64 {\n"
                               "    if i64(a) != 200 { return 1 }\n"
                               "    if i64(b) != -3 { return 2 }\n"
                               "    if i64(c) != 60000 { return 3 }\n"
                               "    if i64(d) != -300 { return 4 }\n"
                               "    if i64(e) != 201 { return 5 }\n"
                               "    if i64(f) != -4 { return 6 }\n"
                               "    return 0\n"
                               "}\n"
                               "@export(C)\n"
                               "pub fn same(x: i8) -> i8 { return x }\n";
    in_both_profiles(source, {L"wrong", L"same"}, check_small_integers);
}

// The function of a name stores the value in the middle cell alone.
template <typename Value>
void expect_stored_whole(HMODULE library, const char* symbol, Value value) {
    const auto call = function_of<std::int32_t (*)(Value, Value*)>(library, symbol);
    ASSERT_NE(call, nullptr);
    std::array<Value, 3> cells{1, 2, 3};
    EXPECT_EQ(call(value, &cells.at(1)), kSuccess);
    EXPECT_EQ(cells, (std::array<Value, 3>{1, value, 3}));
    EXPECT_EQ(call(Value{0}, &cells.at(1)), kTruncated);
    EXPECT_EQ(call(value, nullptr), kInvalidArgument);
    EXPECT_EQ(cells, (std::array<Value, 3>{1, value, 3}));
}

void check_widths(HMODULE library) {
    expect_stored_whole(library, "byte", std::int8_t{-100});
    expect_stored_whole(library, "word", std::uint16_t{0xABCD});
    expect_stored_whole(library, "wide", std::uint64_t{0x1234'5678'9ABC'DEF0});
}

// The value is where the layout of the Result has it, and no byte beside `out` is written.
TEST(NativeExports, AValueOfEachWidthIsStoredWhole) {
    const std::string source = std::string{kErrors} + "@export(C)\n"
                                                      "pub fn byte(x: i8) -> i8 throws(E) {\n"
                                                      "    if x == 0 { throw .truncated }\n"
                                                      "    return x\n"
                                                      "}\n"
                                                      "@export(C)\n"
                                                      "pub fn word(x: u16) -> u16 throws(E) {\n"
                                                      "    if x == 0 { throw .truncated }\n"
                                                      "    return x\n"
                                                      "}\n"
                                                      "@export(C)\n"
                                                      "pub fn wide(x: u64) -> u64 throws(E) {\n"
                                                      "    if x == 0 { throw .truncated }\n"
                                                      "    return x\n"
                                                      "}\n";
    in_both_profiles(source, {L"byte", L"word", L"wide"}, check_widths);
}

// An enum of so many cases, c0 and on.
[[nodiscard]] std::string enum_of(std::string_view name, int cases) {
    std::string source = "pub enum " + std::string{name} + " {";
    for (int at = 0; at < cases; ++at) {
        source += " c" + std::to_string(at) + ",";
    }
    return source + " }\n";
}

// A case past 127 would turn negative if its tag were extended with its sign, and a case past 255
// would be lost if the tag were read as one byte.
TEST(NativeExports, TheStatusOfAHighCaseIsItsIndexAndOne) {
    const std::string source = enum_of("Byte", 200) + enum_of("Word", 257) +
                               "@export(C)\n"
                               "pub fn byte() throws(Byte) { throw .c128 }\n"
                               "@export(C)\n"
                               "pub fn word() throws(Word) { throw .c256 }\n";
    in_both_profiles(source, {L"byte", L"word"}, [](HMODULE library) {
        using Call = std::int32_t (*)();
        const auto byte = function_of<Call>(library, "byte");
        const auto word = function_of<Call>(library, "word");
        ASSERT_NE(byte, nullptr);
        ASSERT_NE(word, nullptr);
        EXPECT_EQ(byte(), 129);
        EXPECT_EQ(word(), 257);
    });
}

}  // namespace
}  // namespace nex::native
