// How many heap allocations the lowering and the verifier make on small programs (slice 7 refactor,
// step 1).
//
// This test is its own executable because it replaces the global allocation functions to count them
// (alloc_counter.cpp). The two are counted apart: visit_graphs, which gives each graph away to be
// freed, and then verify, in resolved mode, of every graph of the package, which are kept. The
// package is parsed, resolved and typed before either.
//
// The limits began as the counts of the baseline, a0de373. A performance step of
// docs/plans/2026-12-29-slice-7-refactor.md lowers the limits to its own counts, and none of them
// may raise one.
#include "alloc_counter.hpp"
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <memory_resource>
#include <print>
#include <string>
#include <utility>
#include <vector>

// The verifier has lists that std::pmr gives memory to. With the DLL of the standard library, the
// default resource and new_delete_resource are objects of that DLL and use its operator new, which
// alloc_counter.cpp does not replace. So new_delete_resource is defined here too: the linker takes
// a definition of the program before that of the DLL. The library writes the class in its header,
// so this object of it allocates by the operator new of this program. The static library needs none
// of this, as it has the one operator new of the program.
//
// To define a reserved name of the library is a deliberate exception, for this one test program:
// nothing else reaches what the DLL allocates. TheVerifierIsCountedThroughTheLibrary fails where it
// does not take effect.
#if defined(__clang__) && defined(_MSVC_STL_VERSION) && defined(_DLL)
std::pmr::_Aligned_new_delete_resource_impl* std::pmr::_Aligned_new_delete_resource() noexcept {
    static std::pmr::_Aligned_new_delete_resource_impl counted;
    return &counted;
}
#endif

namespace {

namespace flow = nex::analysis::flow;
using analysis_fixture::Typed;

// A build whose counts were not recorded has no limit, as in analysis_alloc_test.cpp.
#if defined(__clang__) && defined(_MSVC_STL_VERSION)
constexpr bool kRecordedCompiler = sizeof(std::vector<int>) == 3 * sizeof(void*);
#else
constexpr bool kRecordedCompiler = false;
#endif

class FlowAllocations : public testing::Test {
protected:
    // The default resource is an object of the DLL as well, and is replaced by the counted one.
    void SetUp() override {
        before_ = std::pmr::set_default_resource(std::pmr::new_delete_resource());
    }

    void TearDown() override { std::pmr::set_default_resource(before_); }

private:
    std::pmr::memory_resource* before_{};
};

struct Counts {
    std::uint64_t lowering{};
    std::uint64_t verification{};

    friend bool operator==(const Counts&, const Counts&) = default;
};

// The allocations of one lowering of the package and of one verification of its graphs.
[[nodiscard]] Counts counts_of(const Typed& typed) {
    std::size_t graphs = 0;
    const std::uint64_t start = nex_test::alloc_stats().allocations;
    flow::visit_graphs(typed.checked.map, typed.checked.package, typed.checked.resolution,
                       typed.analysis, [&graphs](const flow::Graph& /*graph*/) { ++graphs; });
    const std::uint64_t lowered = nex_test::alloc_stats().allocations;

    const flow::GraphSet kept = flow::build_graphs(typed.checked.map, typed.checked.package,
                                                   typed.checked.resolution, typed.analysis);
    EXPECT_EQ(kept.graphs.size(), graphs);
    std::size_t problems = 0;
    const std::uint64_t built = nex_test::alloc_stats().allocations;
    for (const flow::Graph& graph : kept.graphs) {
        problems += flow::verify(graph, typed.analysis.types, flow::VerifyMode::resolved).size();
    }
    const std::uint64_t verified = nex_test::alloc_stats().allocations;
    EXPECT_EQ(problems, 0U);
    return {.lowering = lowered - start, .verification = verified - built};
}

[[nodiscard]] Typed typed(std::string source) {
    Typed made = analysis_fixture::type_check({{.path = "main", .text = std::move(source)}});
    EXPECT_EQ(names_fixture::reported_of(made.checked, made.analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    return made;
}

void expect_at_most(std::string source, Counts limit) {
    const Typed package = typed(std::move(source));
    ASSERT_TRUE(package.checked.resolution.diagnostics.empty());
    ASSERT_TRUE(package.analysis.diagnostics.empty());
    // The first run also makes what is made once for the process.
    static_cast<void>(counts_of(package));
    const Counts first = counts_of(package);
    EXPECT_EQ(first, counts_of(package));
    std::println("lowering made {} allocations, limit {}; verification {}, limit {}",
                 first.lowering, limit.lowering, first.verification, limit.verification);
    if (!kRecordedCompiler) {
        GTEST_SKIP() << "no limit is recorded for this build";
    }
    EXPECT_LE(first.lowering, limit.lowering);
    EXPECT_LE(first.verification, limit.verification);
}

// One allocation of the resource is counted, and its bytes are until it is freed.
void expect_counted(std::pmr::memory_resource* memory) {
    const nex_test::AllocStats before = nex_test::alloc_stats();
    {
        const std::pmr::vector<std::uint64_t> list(100, memory);
        const nex_test::AllocStats during = nex_test::alloc_stats();
        EXPECT_EQ(list.size(), 100U);
        EXPECT_EQ(during.allocations - before.allocations, 1U);
        EXPECT_EQ(during.live_bytes - before.live_bytes, 800);
    }
    EXPECT_EQ(nex_test::alloc_stats().live_bytes, before.live_bytes);
}

// Both heaps of std::pmr, by the memory that they give and by the count.
TEST_F(FlowAllocations, TheMemoryOfAResourceIsCounted) {
    if (!kRecordedCompiler) {
        GTEST_SKIP() << "no limit is recorded for this build";
    }
    {
        SCOPED_TRACE("new_delete_resource");
        expect_counted(std::pmr::new_delete_resource());
    }
    {
        SCOPED_TRACE("get_default_resource");
        expect_counted(std::pmr::get_default_resource());
    }
}

// The same of the calls that verify makes, which are of another library: the definition above has
// to replace those too. The lists of what each instruction mentions are given their memory by
// std::pmr and hold more than 16 bytes for one. All that verify keeps on the plain heap, for a
// graph with few blocks beside its instructions, is about 4 bytes for one.
TEST_F(FlowAllocations, TheVerifierIsCountedThroughTheLibrary) {
    if (!kRecordedCompiler) {
        GTEST_SKIP() << "no limit is recorded for this build";
    }
    constexpr std::size_t kInstructions = 100'000;
    constexpr std::int64_t kLeastBytes = 16 * std::int64_t{kInstructions};
    // Up to 256 blocks the default resource is used, and over that new_delete_resource.
    for (const std::size_t blocks : {1U, 300U}) {
        SCOPED_TRACE(blocks);
        nex::analysis::TypeTable types;
        flow_fixture::Draft draft;
        const flow::LocalId local = draft.add_local(flow::LocalKind::binding, "x",
                                                    types.of(nex::analysis::TypeKind::boolean));
        const flow::TempId value =
            draft.add_temp(types.of(nex::analysis::TypeKind::boolean), false);
        const flow::BlockId first = draft.add_block();
        draft.emit(first, flow::Const{.result = value, .value = true});
        for (std::size_t at = 1; at < kInstructions; ++at) {
            draft.emit(first, flow::Init{.local = local, .value = value});
        }
        flow::BlockId last = first;
        for (std::size_t at = 1; at < blocks; ++at) {
            const flow::BlockId next = draft.add_block();
            draft.end(last, flow::Jump{.target = next});
            last = next;
        }
        draft.end(last, flow::ReturnTerminator{});
        const flow::Graph graph = draft.take();

        nex_test::reset_peak();
        const std::int64_t before = nex_test::alloc_stats().live_bytes;
        EXPECT_TRUE(flow::verify(graph, types, flow::VerifyMode::resolved).empty());
        const std::int64_t peak = nex_test::alloc_stats().peak_live_bytes - before;
        std::println("verification of {} blocks holds {} bytes", blocks, peak);
        EXPECT_GE(peak, kLeastBytes);
    }
}

constexpr std::size_t kUnits = 40;

// Ordinary code: a struct with a default and a method, an enum, a match, a generic function, views,
// errors and loops.
[[nodiscard]] std::string mixed() {
    std::string text;
    for (std::size_t k = 0; k < kUnits; ++k) {
        text +=
            std::format("enum DecodeError{0} {{ missing_length, truncated }}\n"
                        "struct Id{0} {{ value: u64 }}\n"
                        "enum Lookup{0} {{ found(Id{0}), missing }}\n"
                        "const limit{0}: u8 = 80\n"
                        "struct Report{0} {{\n    peak: Option<u8> = .none,\n    alerts: u32 = 0,\n"
                        "\n    edit fn record(celsius: u8) {{\n"
                        "        let next = match peak {{\n            .none => celsius,\n"
                        "            .some(previous) => largest{0}(previous, celsius),\n"
                        "        }}\n        peak = .some(next)\n"
                        "        if celsius > limit{0} && next > 1 {{\n            alerts += 1\n"
                        "        }}\n    }}\n}}\n"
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
                        "    var report = Report{0} {{ alerts: 1 }}\n    report.record(3)\n"
                        "    return total + usize(code{0}(.found(Id{0} {{ value: {0} }})))\n}}\n",
                        k);
    }
    return text;
}

// Many small functions that call each other.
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

// One function so large that the verifier takes its lists from the heap and not from the stack.
[[nodiscard]] std::string one_function() {
    std::string text{"fn fresh() -> Buffer<u8> => fresh()\nfn look(v: View<u8>) {}\n"
                     "fn consume(take b: Buffer<u8>) {}\nfn g(flag: bool) {\n"};
    for (std::size_t k = 0; k < kUnits * 5; ++k) {
        text += std::format("    let b{0} = fresh()\n    let v{0} = b{0}[..]\n    look(v{0})\n"
                            "    if flag {{\n        look(b{0})\n    }}\n    consume(b{0})\n",
                            k);
    }
    return text + "}\n";
}

// Arms that bind, and errors that are caught or leave.
[[nodiscard]] std::string matches() {
    std::string text{"enum E { bad }\nfn t(a: u32) -> u32 throws(E) { return a }\n"
                     "fn g(a: u32) -> u32 throws(E) {\n    var y = a\n"};
    for (std::size_t k = 0; k < kUnits; ++k) {
        text +=
            std::format("    let r{0} = t(y)\n    y += match r{0} {{\n        .ok(v) => v,\n"
                        "        .err(_) => 0,\n    }}\n    y += t(y)?\n    y += t(y) catch 0\n",
                        k);
    }
    return text + "    return y\n}\n";
}

// Calls and literals with many operands.
[[nodiscard]] std::string operands() {
    std::string text{"struct S { a: u8, b: u8, c: u8, d: u8 = 1, e: u8 = 2 }\n"
                     "enum E { four(u8, u8, u8, u8) }\n"
                     "fn f(a: u8, b: u8, c: u8, d: u8, e: u8, f: u8) {}\nfn g(n: u8) {\n"};
    for (std::size_t k = 0; k < kUnits; ++k) {
        text += "    f(n, n, n, n, n, n)\n    _ = S { a: n, b: n, c: n }\n"
                "    _ = [n, n, n, n, n, n, n]\n    _ = E.four(n, n, n, n)\n";
    }
    return text + "}\n";
}

// Small functions that each move the payload of a result, so that the verifier numbers places in
// each of them.
[[nodiscard]] std::string payload_moves() {
    std::string text{"enum E { bad }\n"
                     "fn make(take b: Buffer<u8>) -> Buffer<u8> throws(E) { return b }\n"};
    for (std::size_t k = 0; k < kUnits; ++k) {
        text += std::format("fn m{}(take b: Buffer<u8>) -> Buffer<u8> throws(E) {{\n"
                            "    let made = make(b)?\n    return made\n}}\n",
                            k);
    }
    return text;
}

TEST_F(FlowAllocations, OrdinaryCode) {
    expect_at_most(mixed(), {.lowering = 9557, .verification = 2760});
}

TEST_F(FlowAllocations, ManyFunctions) {
    expect_at_most(functions(), {.lowering = 7898, .verification = 1927});
}

TEST_F(FlowAllocations, OneLargeFunction) {
    expect_at_most(one_function(), {.lowering = 4227, .verification = 108});
}

TEST_F(FlowAllocations, ManyMatchesAndErrors) {
    expect_at_most(matches(), {.lowering = 1983, .verification = 74});
}

TEST_F(FlowAllocations, ManyOperands) {
    expect_at_most(operands(), {.lowering = 383, .verification = 54});
}

TEST_F(FlowAllocations, ManySmallMovesOfAPayload) {
    expect_at_most(payload_moves(), {.lowering = 1465, .verification = 850});
}

}  // namespace
