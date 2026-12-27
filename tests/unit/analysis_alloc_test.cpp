// How many heap allocations analyze makes on four small programs (slice 5 refactor, step 1).
//
// This test is its own executable because it replaces the global allocation functions to count
// them (alloc_counter.cpp). What is counted is the call of analyze alone: the package is parsed and
// resolved before it, and the Analysis that it returns is alive when the count is read.
//
// The limits began as the counts of the baseline, 765a180. Each performance step of
// docs/plans/2026-12-26-slice-5-refactor.md lowers the limits to its own counts, and none of them
// may raise one.
#include "alloc_counter.hpp"
#include "analysis/analysis.hpp"
#include "analysis/persistent_arrays.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

// A build whose counts were not recorded has no limit: a debug standard library gives every
// container an allocation of its own, another library grows its containers otherwise, and a
// compiler may or may not drop an allocation that nothing observes.
#if defined(__clang__) && defined(_MSVC_STL_VERSION)
constexpr bool kRecordedCompiler = sizeof(std::vector<int>) == 3 * sizeof(void*);
#else
constexpr bool kRecordedCompiler = false;
#endif

constexpr std::size_t kUnits = 40;

// Ordinary code: a struct with a method, an enum, a match, a generic function, views and loops.
[[nodiscard]] std::string mixed() {
    std::string text;
    for (std::size_t k = 0; k < kUnits; ++k) {
        text +=
            std::format("enum DecodeError{0} {{ missing_length, truncated }}\n"
                        "struct Id{0} {{ value: u64 }}\n"
                        "enum Lookup{0} {{ found(Id{0}), missing }}\n"
                        "const limit{0}: u8 = 80\n"
                        "fn largest{0}<T: Ordered + Copy>(a: T, b: T) -> T {{\n"
                        "    if a < b {{\n        return b\n    }}\n    return a\n}}\n"
                        "fn payload{0}(input: View<u8>) -> View<u8> throws(DecodeError{0}) {{\n"
                        "    if input.len == 0 {{\n        throw .missing_length\n    }}\n"
                        "    let count = usize(input[0])\n"
                        "    let body = input[1..]\n"
                        "    if count > body.len {{\n        throw .truncated\n    }}\n"
                        "    return body[..count]\n}}\n"
                        "fn code{0}(take result: Lookup{0}) -> u8 {{\n"
                        "    return match result {{\n        .found(_) => 0,\n"
                        "        .missing => largest{0}(limit{0}, 1),\n    }}\n}}\n"
                        "fn sum{0}(input: View<u8>) -> usize throws(DecodeError{0}) {{\n"
                        "    var total: usize = 0\n"
                        "    let body = payload{0}(input)?\n"
                        "    for i in 0..body.len {{\n        total += usize(body[i])\n    }}\n"
                        "    return total + usize(code{0}(.found(Id{0} {{ value: {0} }})))\n}}\n",
                        k);
    }
    return text;
}

// Many functions that call each other.
[[nodiscard]] std::string functions() {
    std::string text{"fn f0(a: u32, b: u32, flag: bool) -> u32 { return a }\n"};
    for (std::size_t k = 0; k < kUnits * 4; ++k) {
        text += std::format("fn f{}(a: u32, b: u32, flag: bool) -> u32 {{\n"
                            "    let x = a / 3 + b\n    var y = x\n"
                            "    if flag {{\n        y += f{}(x, a, false)\n"
                            "    }} else {{\n        y = y - b\n    }}\n"
                            "    for k in 0..4 {{\n        y += b / 2\n    }}\n    return y\n}}\n",
                            k + 1, k);
    }
    return text;
}

// Many nominal and array types, and a generic struct.
[[nodiscard]] std::string types() {
    std::string text{"struct S0 { a: u32, b: u64 }\nstruct Pair<A, B> { a: A, b: B }\n"};
    for (std::size_t k = 0; k < kUnits * 2; ++k) {
        text += std::format("struct S{0} {{\n    a: u32,\n    b: Option<u64>,\n    c: S{1},\n"
                            "    d: [u16; {2}],\n    e: Pair<S{1}, [u8; {2}]>,\n\n"
                            "    fn total() -> u32 {{\n        return a + c.a\n    }}\n}}\n"
                            "enum E{0} {{ p(S{0}), q(u32), r }}\n"
                            "fn m{0}(take e: E{0}) -> u32 {{\n    return match e {{\n"
                            "        .p(_) => 1,\n        .q(v) => v,\n        .r => 0,\n"
                            "    }}\n}}\n",
                            k + 1, k / 2, (k % 50) + 1);
    }
    return text;
}

// Result handling in many bodies.
[[nodiscard]] std::string results() {
    std::string text{"enum E { bad }\nfn g() -> u8 throws(E) { return 0 }\n"};
    for (std::size_t k = 0; k < kUnits * 2; ++k) {
        text += std::format("fn h{}(c: bool) {{\n    let r = g()\n    var s = g()\n    _ = s\n"
                            "    if c {{\n        _ = r\n    }} else {{\n        _ = r\n    }}\n"
                            "    s = g()\n    _ = s catch 0\n}}\n",
                            k);
    }
    return text;
}

// The allocations of one analyze of the package.
[[nodiscard]] std::uint64_t allocations_of(const names_fixture::Checked& checked) {
    const std::uint64_t before = nex_test::alloc_stats().allocations;
    const nex::analysis::Analysis analysis =
        nex::analysis::analyze(checked.map, checked.package, checked.resolution);
    const std::uint64_t after = nex_test::alloc_stats().allocations;
    EXPECT_TRUE(analysis.diagnostics.empty());
    return after - before;
}

void expect_at_most(const std::string& source, std::uint64_t limit) {
    const names_fixture::Checked checked = names_fixture::check({{.path = "main", .text = source}});
    ASSERT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
    // The first run also makes what is made once for the process.
    static_cast<void>(allocations_of(checked));
    const std::uint64_t first = allocations_of(checked);
    const std::uint64_t second = allocations_of(checked);
    EXPECT_EQ(first, second);
    std::println("analyze made {} allocations, limit {}", first, limit);
    if (!kRecordedCompiler) {
        GTEST_SKIP() << "no limit is recorded for this build";
    }
    EXPECT_LE(first, limit);
}

TEST(AnalysisAllocations, OrdinaryCode) { expect_at_most(mixed(), 12962); }

TEST(AnalysisAllocations, ManyFunctions) { expect_at_most(functions(), 6245); }

TEST(AnalysisAllocations, ManyTypes) { expect_at_most(types(), 13226); }

TEST(AnalysisAllocations, ManyResults) { expect_at_most(results(), 1378); }

// How many more allocations analyze makes for the second program than for the first.
[[nodiscard]] std::uint64_t added_allocations(const std::string& smaller,
                                              const std::string& larger) {
    std::array<std::uint64_t, 2> counts{};
    for (const auto& [source, count] : std::views::zip(std::array{smaller, larger}, counts)) {
        const names_fixture::Checked checked =
            names_fixture::check({{.path = "main", .text = source}});
        EXPECT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
        static_cast<void>(allocations_of(checked));
        count = allocations_of(checked);
    }
    std::println("{} allocations, then {}", counts.front(), counts.back());
    return counts.back() - counts.front();
}

// The first of the two sizes that a growth test compares, and what the growth of the vectors of the
// whole package may add from it to the second, twice as large.
constexpr std::size_t kSmaller = 1000;
constexpr std::uint64_t kGrowth = 64;
// What the rules on views (view_headers.cpp) allocate for each written type that they ask about.
constexpr std::uint64_t kForViews = 2;

// A type with no parts, such as a scalar or a struct, is typed with nothing on the heap. There are
// two fields for each of the count.
TEST(AnalysisAllocations, AFieldOfATypeWithNoParts) {
    const auto fields = [](std::size_t count) {
        std::string text{"struct T { x: u8 }\nstruct S {\n"};
        for (std::size_t k = 0; k < count; ++k) {
            text += std::format("    a{0}: u32,\n    b{0}: T,\n", k);
        }
        return text + "}\n";
    };
    EXPECT_LE(added_allocations(fields(kSmaller), fields(2 * kSmaller)),
              (2 * kSmaller * kForViews) + kGrowth);
}

// Nor does one with parts allocate once its parts and the type are known.
TEST(AnalysisAllocations, AFieldOfAKnownTypeWithParts) {
    const auto fields = [](std::size_t count) {
        std::string text{"struct S {\n"};
        for (std::size_t k = 0; k < count; ++k) {
            text += std::format("    a{0}: Option<u64>,\n    b{0}: Result<Option<u8>, bool>,\n", k);
        }
        return text + "}\n";
    };
    EXPECT_LE(added_allocations(fields(kSmaller), fields(2 * kSmaller)),
              (2 * kSmaller * kForViews) + kGrowth);
}

// The lists of a signature are made at their size: what each parameter adds is its binding.
TEST(AnalysisAllocations, AParameterOfASignature) {
    const auto function = [](std::size_t count) {
        std::string text{"fn f("};
        for (std::size_t k = 0; k < count; ++k) {
            text += std::format("{}a{}: u32", k == 0 ? "" : ", ", k);
        }
        return text + ") {}\n";
    };
    EXPECT_LE(added_allocations(function(kSmaller), function(2 * kSmaller)),
              (kSmaller * (1 + kForViews)) + kGrowth);
}

// A program whose function has the statement count times.
[[nodiscard]] std::string repeated(std::string_view before, std::string_view statement,
                                   std::size_t count) {
    std::string text{before};
    for (std::size_t k = 0; k < count; ++k) {
        text += statement;
    }
    return text + "}\n";
}

// The segments of a path are written where they are kept, however many it has.
TEST(AnalysisAllocations, APathOfAValue) {
    constexpr std::string_view kBefore{"struct Inner { x: u32 }\nstruct Outer { inner: Inner }\n"
                                       "fn f(a: u32, outer: Outer) {\n"};
    for (const std::string_view statement : {"    _ = a\n", "    _ = outer.inner.x\n"}) {
        SCOPED_TRACE(statement);
        EXPECT_LE(added_allocations(repeated(kBefore, statement, kSmaller),
                                    repeated(kBefore, statement, 2 * kSmaller)),
                  kGrowth);
    }
}

// Those of a path to a case are too.
TEST(AnalysisAllocations, APathOfACase) {
    constexpr std::string_view kBefore{"enum E { a, b }\nfn f() {\n"};
    constexpr std::string_view kStatement{"    _ = E.b\n"};
    EXPECT_LE(added_allocations(repeated(kBefore, kStatement, kSmaller),
                                repeated(kBefore, kStatement, 2 * kSmaller)),
              kGrowth);
}

// Where the type of an operator comes from is found with nothing on the heap: what decides it is
// kept in storage that the next operator uses again. Typing a literal reads its exact value, which
// allocates once.
TEST(AnalysisAllocations, TheSourcesOfOperands) {
    struct Case {
        std::string_view statement;
        std::size_t literals{};
    };

    constexpr std::string_view kBefore{"struct P { n: u32 }\n"
                                       "fn g(a: u32) -> u32 { return a }\n"
                                       "fn f(a: u32, p: P) {\n"};
    for (const auto& [statement, literals] : {
             Case{.statement = "    _ = a + a\n", .literals = 0},
             Case{.statement = "    _ = a * (p.n - (a + a)) + p.n\n", .literals = 0},
             Case{.statement = "    _ = (a + a) < (a * a)\n", .literals = 0},
             Case{.statement = "    _ = a + g(a)\n", .literals = 0},
             Case{.statement = "    _ = a + 1\n", .literals = 1},
             Case{.statement = "    _ = 2 * (a - (1 + a))\n", .literals = 2},
         }) {
        SCOPED_TRACE(statement);
        EXPECT_LE(added_allocations(repeated(kBefore, statement, kSmaller),
                                    repeated(kBefore, statement, 2 * kSmaller)),
                  (literals * kSmaller) + kGrowth);
    }
}

// The bodies of tests, whose handling is read one after another in storage that is kept: what each
// adds is its bindings, the exact values of its literals and nothing for its handling.
TEST(AnalysisAllocations, TheHandlingOfABodyLikeTheOneBefore) {
    struct Case {
        std::string_view body;
        std::size_t others{};  // the bindings and the literals
    };

    const auto tests = [](std::string_view body, std::size_t count) {
        std::string text{"enum E { bad }\nfn g() -> u8 throws(E) { return 0 }\n"};
        for (std::size_t k = 0; k < count; ++k) {
            text += std::format("test \"t{}\" {{\n{}}}\n", k, body);
        }
        return text;
    };
    for (const auto& [body, others] : {
             Case{.body = "", .others = 0},
             Case{.body = "    let a = true\n    if a {\n        _ = a\n    }\n", .others = 1},
             Case{.body = "    let r = g()\n    _ = r\n", .others = 1},
             Case{.body = "    let r = g()\n    if true {\n        let s = r\n        _ = s\n"
                          "    } else {\n        _ = r\n    }\n",
                  .others = 2},
             Case{.body = "    var r = g()\n    var s = g()\n    for i in 0..1 {\n"
                          "        for k in 0..1 {\n            _ = r\n            r = g()\n"
                          "        }\n        _ = s\n        s = g()\n    }\n"
                          "    _ = r\n    _ = s\n",
                  .others = 8},
         }) {
        SCOPED_TRACE(body);
        EXPECT_LE(added_allocations(tests(body, kSmaller), tests(body, 2 * kSmaller)),
                  (others * kSmaller) + kGrowth);
    }
}

// The most bytes that are live at once inside one analyze of the program, over those before it.
[[nodiscard]] std::int64_t peak_of(const std::string& source) {
    const names_fixture::Checked checked = names_fixture::check({{.path = "main", .text = source}});
    EXPECT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
    static_cast<void>(allocations_of(checked));
    nex_test::reset_peak();
    const std::int64_t before = nex_test::alloc_stats().live_bytes;
    static_cast<void>(allocations_of(checked));
    return nex_test::alloc_stats().peak_live_bytes - before;
}

// What is kept for an expression while bodies are typed is its record and two bytes of marks: the
// log of typed expressions holds those of one body. Parentheses record nothing but their type.
TEST(AnalysisAllocations, TheStateOfAnExpression) {
    constexpr std::size_t kDepth = 60;
    constexpr std::size_t kStatements = 4;
    const auto functions = [](std::size_t count) {
        const std::string statement =
            "    _ = " + std::string(kDepth, '(') + "a" + std::string(kDepth, ')') + "\n";
        std::string text;
        for (std::size_t k = 0; k < count; ++k) {
            text += repeated(std::format("fn f{}(a: u32) {{\n", k), statement, kStatements);
        }
        return text;
    };
    constexpr std::size_t kFunctions = 200;
    constexpr std::size_t kAdded = kFunctions * kStatements * (kDepth + 1);
    const std::int64_t added = peak_of(functions(2 * kFunctions)) - peak_of(functions(kFunctions));
    const double each = static_cast<double>(added) / static_cast<double>(kAdded);
    std::println("{:.2f} bytes of peak for each added expression", each);
    if (!kRecordedCompiler) {
        GTEST_SKIP() << "no limit is recorded for this build";
    }
    EXPECT_LE(each, 30.0);
}

// A list of one node is looked up from the stack. That the list is known leaves only what the
// lookup itself would allocate.
TEST(AnalysisAllocations, AKnownListOfOneNode) {
    nex::analysis::TypeTable types;
    const std::vector<nex::analysis::TypeRef> all(nex::analysis::kFanout,
                                                  types.of(nex::analysis::TypeKind::u8));
    for (const std::size_t count : {0U, 1U, 2U, 16U}) {
        SCOPED_TRACE(count);
        const std::span arguments = std::span{all}.first(count);
        const nex::analysis::ListRef made = types.list(arguments);
        const std::uint64_t before = nex_test::alloc_stats().allocations;
        const nex::analysis::ListRef again = types.list(arguments);
        const std::uint64_t after = nex_test::alloc_stats().allocations;
        EXPECT_EQ(again, made);
        EXPECT_EQ(after - before, 0U);
    }
}

}  // namespace
