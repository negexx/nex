// What the native backend reports as not supported (NAT-SCOPE, and NAT-LAYOUT for what is too
// large). Sources are lowered as for nex build.
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

using lower_fixture::Made;
using lower_fixture::made_one;
using Strings = std::vector<std::string>;

[[nodiscard]] Made built(std::string source) {
    Made made = made_one(std::move(source), {.for_build = true});
    EXPECT_EQ(lower_fixture::reports(made), Strings{});
    return made;
}

// Each report as "NX1002 'source': message".
[[nodiscard]] Strings reports_of(const Made& made) {
    Strings all;
    for (const Diagnostic& one : unsupported(made.lowered.module)) {
        EXPECT_EQ(one.severity, Severity::error);
        const auto* span = std::get_if<Span>(&one.primary);
        all.push_back(std::format("{} '{}': {}", one.code.text(),
                                  span != nullptr ? lower_fixture::source_of(made, *span) : "",
                                  one.message));
    }
    return all;
}

[[nodiscard]] Strings reports_of(std::string source) {
    return reports_of(built(std::move(source)));
}

[[nodiscard]] std::string said(std::string_view source, std::string_view what) {
    return std::format("NX1002 '{}': {} is not supported in native code yet: a limit of this "
                       "compiler, not a rule of the language",
                       source, what);
}

[[nodiscard]] bool emits(const Made& made) {
    return emit(made.lowered.module, made.typed.checked.map, {.path_prefix = {}, .probes = {}})
        .has_value();
}

// ----- String -----

struct Refused {
    std::string_view source;
    std::string_view at;  // the source of the report
    std::string_view what;
    bool by_emit{};  // emit refuses it too: it only passes a String on
};

// A parameter or a result is reported at the whole function, and a local where it is first used.
TEST(NativeUnsupported, AStringInASignatureOrALocal) {
    const std::vector<Refused> all{
        {.source = "fn f(take s: String) {}",
         .at = "fn f(take s: String) {}",
         .what = "a String",
         .by_emit = true},
        {.source = "fn f(take b: Vec<String>) {}",
         .at = "fn f(take b: Vec<String>) {}",
         .what = "a String",
         .by_emit = true},
        {.source = "fn f() -> Option<String> { return .none }",
         .at = "fn f() -> Option<String> { return .none }",
         .what = "a String"},
        {.source = "fn f() { let a: Option<String> = .none }",
         .at = "let a: Option<String> = .none",
         .what = "a String",
         .by_emit = true},
    };
    for (const auto& [source, at, what, by_emit] : all) {
        const Made made = built(std::string{source} + "\n");
        EXPECT_EQ(reports_of(made), Strings{said(at, what)}) << source;
        EXPECT_EQ(emits(made), !by_emit) << source;
    }
}

// emit passes these as an address, so it would build them; the report is stricter.
TEST(NativeUnsupported, AStringThatIsOnlyLent) {
    EXPECT_EQ(reports_of("fn f(edit s: String) {}\n"),
              Strings{said("fn f(edit s: String) {}", "a String")});
    // Through a view, an array and a Vec.
    EXPECT_EQ(reports_of("fn f(v: View<String>) {}\n"),
              Strings{said("fn f(v: View<String>) {}", "a String")});
    EXPECT_EQ(reports_of("fn f(read a: [String; 2]) {}\n"),
              Strings{said("fn f(read a: [String; 2]) {}", "a String")});
    EXPECT_EQ(reports_of("fn f(read a: Vec<Vec<String>>) {}\n"),
              Strings{said("fn f(read a: Vec<Vec<String>>) {}", "a String")});
}

// ----- Vec -----

TEST(NativeUnsupported, AVecAndAnAllocatorAreBuilt) {
    EXPECT_EQ(reports_of("fn f(take b: Vec<u8>, mem: Allocator) -> Option<Vec<u8>> {\n"
                         "    return .some(b)\n"
                         "}\n"),
              Strings{});
}

// The operations of a Vec that have no native code yet, each at its call.
TEST(NativeUnsupported, TheOperationsOfAVecThatAreNotEmittedYet) {
    struct Row {
        std::string_view before;
        std::string_view call;
        std::string_view what;
    };

    const std::vector<Row> rows{
        {.before = "", .call = "v.clear()", .what = "Vec.clear"},
        {.before = "_ = ", .call = "v.push(1)", .what = "Vec.push"},
        {.before = "_ = ", .call = "v.reserve(1)", .what = "Vec.reserve"},
        {.before = "", .call = "v.push_reserved(1)", .what = "Vec.push_reserved"},
        {.before = "_ = ", .call = "v.clone(mem)", .what = "Vec.clone"},
        {.before = "_ = ", .call = "v.insert(0, 1)", .what = "Vec.insert"},
        {.before = "_ = ", .call = "v.remove(0)", .what = "Vec.remove"},
        {.before = "_ = ", .call = "v.extend(more)", .what = "Vec.extend"},
        {.before = "_ = ", .call = "v.pop()", .what = "Vec.pop"},
    };
    for (const auto& [before, call, what] : rows) {
        const Made made = built(std::format("fn f(edit v: Vec<u8>, mem: Allocator, more: View<u8>)"
                                            " {{\n    {}{}\n}}\n",
                                            before, call));
        EXPECT_EQ(reports_of(made), Strings{said(call, what)}) << call;
    }
}

// The lowering keeps the slots of code on no path, but not its instructions.
TEST(NativeUnsupported, ALocalThatNoInstructionNames) {
    const std::string_view source = "fn f() { return\n    let a: Option<String> = .none }";
    EXPECT_EQ(reports_of(std::string{source} + "\n"), Strings{said(source, "a String")});
}

TEST(NativeUnsupported, ATypeThatHoldsOneCountsWhereItIsUsed) {
    constexpr std::string_view kTypes = "struct S { text: String, n: u8 }\n"
                                        "enum E { plain, held(Vec<String>) }\n";
    EXPECT_EQ(reports_of(std::string{kTypes} + "fn f() {}\n"), Strings{});
    EXPECT_EQ(reports_of(std::string{kTypes} + "fn f(read s: S) -> u8 { return s.n }\n"),
              Strings{said("fn f(read s: S) -> u8 { return s.n }", "a String")});
    EXPECT_EQ(reports_of(std::string{kTypes} + "fn f() { let e = E.plain }\n"),
              Strings{said("let e = E.plain", "a String")});
}

TEST(NativeUnsupported, OneForEachFunctionAtTheFirstInItsSource) {
    EXPECT_EQ(
        reports_of("fn f() {\n"
                   "    let a: Option<String> = .none\n"
                   "    let b: Option<Vec<String>> = some_buffer()\n"
                   "}\n"
                   "fn some_buffer() -> Option<Vec<String>> { return .none }\n"
                   "fn fine() -> u8 { return 1 }\n"),
        (Strings{said("let a: Option<String> = .none", "a String"),
                 said("fn some_buffer() -> Option<Vec<String>> { return .none }", "a String")}));
}

// ----- Tests -----

// Only a lowering that keeps the test blocks has these.
TEST(NativeUnsupported, ExpectAndTheFailureOfATest) {
    const Made expecting = made_one("test \"t\" { expect.equal(1 + 1, 2) }\n");
    EXPECT_EQ(reports_of(expecting), Strings{said("expect.equal(1 + 1, 2)", "expect.equal")});
    EXPECT_FALSE(emits(expecting));

    const Made of_error = made_one("enum E { bad }\n"
                                   "fn check() throws(E) { throw E.bad }\n"
                                   "test \"t\" { expect.error(check(), .bad) }\n");
    EXPECT_EQ(reports_of(of_error), Strings{said("expect.error(check(), .bad)", "expect.error")});
    EXPECT_FALSE(emits(of_error));

    const Made failing = made_one("enum E { bad }\n"
                                  "fn check() throws(E) { throw E.bad }\n"
                                  "test \"t\" { check()? }\n");
    EXPECT_EQ(reports_of(failing), Strings{said("check()?", "a test that fails by an error")});
    EXPECT_FALSE(emits(failing));
}

// ----- Too large -----

// "const A0: [u8; 2] = [1, 2]" and each next one twice the one before, up to 2^(last + 1) bytes.
[[nodiscard]] std::string doubled(unsigned last) {
    std::string text = "const A0: [u8; 2] = [1, 2]\n";
    for (unsigned at = 1; at <= last; ++at) {
        text += std::format("const A{0}: [u8; {1}] = [..A{2}, ..A{2}]\n", at,
                            std::uint64_t{2} << at, at - 1);
    }
    return text;
}

// 2^40 elements: this ends at once only where nothing is expanded.
TEST(NativeUnsupported, AConstantOfManySpreads) {
    EXPECT_EQ(reports_of(doubled(39) + "fn f(i: usize) -> u8 { return A39[i] }\n"),
              Strings{said("A39", "a constant larger than 67108864 bytes")});
}

TEST(NativeUnsupported, AConstantOfTheMostBytesAndOfOneMore) {
    // A25 is 2^26 bytes.
    EXPECT_EQ(reports_of(doubled(25) + "fn f(i: usize) -> u8 { return A25[i] }\n"), Strings{});
    EXPECT_EQ(reports_of(doubled(25) + "const B: [u8; 67108865] = [..A25, 1]\n"
                                       "fn f(i: usize) -> u8 { return B[i] }\n"),
              Strings{said("B", "a constant larger than 67108864 bytes")});
    // What no function uses is in no program.
    EXPECT_EQ(reports_of(doubled(30) + "fn f() {}\n"), Strings{});
}

// Lent, so that the value is no slot of the function.
TEST(NativeUnsupported, AValueOfTheMostBytesAndOfOneMore) {
    EXPECT_EQ(reports_of("fn f(read a: [u8; 2147483647]) {}\n"), Strings{});
    EXPECT_EQ(
        reports_of("fn f(read a: [u8; 2147483648]) {}\n"),
        Strings{said("fn f(read a: [u8; 2147483648]) {}", "a value larger than 2147483647 bytes")});
    // More bytes than a u64 counts.
    const std::string_view huge = "fn f(read a: [[u64; 4294967296]; 4294967296]) {}";
    EXPECT_EQ(reports_of(std::string{huge} + "\n"),
              Strings{said(huge, "a value larger than 2147483647 bytes")});
}

// 2^28 bytes twice is 2^29, which is 512 MiB.
TEST(NativeUnsupported, TheSlotsOfAFunction) {
    EXPECT_EQ(reports_of("fn f(take a: [u8; 268435456], take b: [u8; 268435456]) {}\n"), Strings{});
    const std::string_view more =
        "fn f(take a: [u8; 268435456], take b: [u8; 268435456], c: u8) {}";
    EXPECT_EQ(reports_of(std::string{more} + "\n"),
              Strings{said(more, "a function with more than 536870912 bytes of local values")});
}

// ----- What is supported -----

TEST(NativeUnsupported, WhatIsBuiltIsNotReported) {
    const Made made = built("import std.fs.{File, IoError}\n"
                            "struct P { a: u8 }\n"
                            "enum E { none_of_them, one(P) }\n"
                            "const T: [u8; 3] = [1, 2, 3]\n"
                            "fn pick(v: View<u8>, i: usize) -> Option<u8> { return v.get(i) }\n"
                            "fn open(path: str) throws(IoError) {\n"
                            "    let file = File.open(path)?\n"
                            "    file.close()?\n"
                            "}\n"
                            "fn make() -> E { return E.one(P { a: T[0] }) }\n"
                            "fn name() -> str { return \"x\" }\n");
    EXPECT_EQ(reports_of(made), Strings{});
    EXPECT_TRUE(emits(made));
}

}  // namespace
}  // namespace nex::native
