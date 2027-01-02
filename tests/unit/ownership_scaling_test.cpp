// The move checker costs what the graph costs, up to a logarithm and one bit for each moved value
// and block. The assertion on time is the CTest TIMEOUT: at these sizes work that is quadratic in
// the uses or the moves of one value takes minutes and linear work takes seconds.
//
// The loan checker looks at 64 holders, loans or owners at a time, and each batch may walk the
// whole graph, so some of its families are quadratic by design, with a small constant. Each of them
// is checked at a size and at twice that size, and the second time is held to a multiple of the
// first.
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/cleanup.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/parser_depth.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace {

namespace ownership = nex::analysis::ownership;
using analysis_fixture::type_check;
using analysis_fixture::Typed;
using names_fixture::Reported;

// Two lines, before each program.
constexpr std::string_view kHelpers{"fn consume(take packet: Vec<u8>) { }\n"
                                    "fn peek(packet: Vec<u8>) { }\n"};

// Type checks the program, then checks its moves, and records how long the latter took. The result
// is what the move checker reports.
[[nodiscard]] std::vector<Reported> checked_in_time(std::string_view program) {
    const Typed typed =
        type_check({{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    if (!typed.analysis.diagnostics.empty()) {
        return {};
    }
    const auto before = std::chrono::steady_clock::now();
    const auto found =
        ownership::check(typed.checked.map, typed.checked.package, typed.checked.resolution,
                         typed.analysis, nex::kDefaultMaxDiagnostics);
    const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - before;
    const std::string seconds = std::format("{:.2f}", taken.count());
    testing::Test::RecordProperty("check_seconds", seconds);
    std::println("check: {} s", seconds);
    if (!found) {
        ADD_FAILURE() << found.error();
        return {};
    }
    return names_fixture::reported_of(typed.checked, *found);
}

// Every value is followed past all the branches after its move.
TEST(OwnershipScaling, ManyBindingsEachMovedOnABranch) {
    constexpr std::size_t kBindings = 20'000;
    std::string text = "fn g(flag: bool";
    for (std::size_t at = 0; at < kBindings; ++at) {
        std::format_to(std::back_inserter(text), ", take p{}: Vec<u8>", at);
    }
    text += ") {\n";
    for (std::size_t at = 0; at < kBindings; ++at) {
        std::format_to(std::back_inserter(text),
                       "    if flag {{\n        consume(take p{})\n    }}\n", at);
    }
    text += "}\n";
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

TEST(OwnershipScaling, ManyTakeArguments) {
    constexpr std::size_t kArguments = 10'000;
    std::string text = "fn fresh() -> Vec<u8> => fresh()\nfn eat(";
    for (std::size_t at = 0; at < kArguments; ++at) {
        std::format_to(std::back_inserter(text), "{}take p{}: Vec<u8>", at == 0 ? "" : ", ", at);
    }
    text += ") { }\nfn g(flag: bool) {\n";
    for (std::size_t at = 0; at < kArguments; ++at) {
        std::format_to(std::back_inserter(text), "    let x{} = fresh()\n", at);
    }
    // The branch puts the uses in a later block than the writes, so that every value is followed.
    text += "    if flag {\n    }\n    eat(";
    for (std::size_t at = 0; at < kArguments; ++at) {
        std::format_to(std::back_inserter(text), "{}take x{}", at == 0 ? "" : ", ", at);
    }
    text += ")\n}\n";
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

// The deepest nest of loops that the parser takes, and that nest again and again. Each level moves
// its var before the loops inside it and restores it after them, so that the moved value is
// followed through all of them. The body of the function is a level, and so are the call that moves
// and its argument.
TEST(OwnershipScaling, LoopsNestedToTheDepthLimit) {
    constexpr std::size_t kDeep = nex::kMaxDepth - 3;
    constexpr std::size_t kNests = 100;
    std::string text = "fn fresh() -> Vec<u8> => fresh()\nfn g(n: usize) {\n";
    for (std::size_t nest = 0; nest < kNests; ++nest) {
        for (std::size_t at = 0; at < kDeep; ++at) {
            std::format_to(std::back_inserter(text),
                           "var x{0}_{1} = fresh()\nfor _ in 0..n {{\nconsume(take x{0}_{1})\n",
                           nest, at);
        }
        for (std::size_t at = kDeep; at-- > 0;) {
            std::format_to(std::back_inserter(text), "x{}_{} = fresh()\n}}\n", nest, at);
        }
    }
    text += "}\n";
    std::println("depth: {}", kDeep);
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

// One report, at the first use in the source.
TEST(OwnershipScaling, OneMoveBeforeManyBranchesThatUseIt) {
    constexpr std::size_t kUses = 50'000;
    std::string text = "fn g(flag: bool, take p: Vec<u8>) {\n    consume(take p)\n";
    for (std::size_t at = 0; at < kUses; ++at) {
        text += "    if flag {\n        peek(p)\n    }\n";
    }
    text += "}\n";
    // The two lines of the helpers, then fn, consume and the first if.
    EXPECT_EQ(checked_in_time(text),
              (std::vector<Reported>{{.code = "NX0203", .module = "main", .line = 6}}));
}

// Every arm moves, and all the moves reach the one use: one report, there.
TEST(OwnershipScaling, ManyMovesOfOneValueInALongElseIfChain) {
    constexpr std::size_t kArms = 50'000;
    std::string text =
        "fn g(n: u32, take p: Vec<u8>) {\n    if n == 0 {\n        consume(take p)\n";
    for (std::size_t at = 1; at < kArms; ++at) {
        std::format_to(std::back_inserter(text),
                       "    }} else if n == {} {{\n        consume(take p)\n", at);
    }
    text += "    }\n    peek(p)\n}\n";
    // The two lines of the helpers and fn, two lines for each arm, the closing brace, the use.
    EXPECT_EQ(
        checked_in_time(text),
        (std::vector<Reported>{{.code = "NX0203", .module = "main", .line = (2 * kArms) + 5}}));
}

// ----- The loan checker -----

// Before each program of its families, after the lines of kHelpers.
constexpr std::string_view kViews{"fn look(v: View<u8>) { }\n"
                                  "fn fresh() -> Vec<u8> => fresh()\n"
                                  "fn empty_out(edit packet: Vec<u8>) -> usize { return 0 }\n"};

// How much longer twice the size may take: 2 for linear work and 4 for quadratic work, each with
// room for a logarithm, the cache and a busy machine. Cubic work takes 8.
constexpr double kLinear = 3.2;
constexpr double kQuadratic = 6.0;
// A shorter time is mostly noise.
constexpr double kShortest = 0.02;
constexpr int kRuns = 5;

// A program after the helpers, and what the checker says of it.
class Program {
public:
    template <class... Args> void add(std::format_string<Args...> format, Args&&... args) {
        std::format_to(std::back_inserter(text_), format, std::forward<Args>(args)...);
    }

    // The line that is added next is refused.
    void refuse(std::string_view code) {
        const auto before = std::ranges::count(kHelpers, '\n') + std::ranges::count(kViews, '\n') +
                            std::ranges::count(text_, '\n');
        expected_.push_back({.code = std::string{code},
                             .module = "main",
                             .line = static_cast<std::uint64_t>(before) + 1});
    }

    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    [[nodiscard]] const std::vector<Reported>& expected() const noexcept { return expected_; }

private:
    std::string text_;
    std::vector<Reported> expected_;
};

// The program must be refused as it says. Where a limit is given, it is refused more often than
// that, and only the number of diagnostics is compared: the limit and the note.
void expect_found(const Typed& typed, const std::vector<nex::Diagnostic>& found,
                  const Program& program, std::optional<std::size_t> limit) {
    if (limit) {
        EXPECT_EQ(found.size(), *limit + 1);
    } else {
        EXPECT_EQ(names_fixture::reported_of(typed.checked, found), program.expected());
    }
}

// The shortest of a few checks of the program, as one may run on a slower core than another.
[[nodiscard]] double seconds_to_check(const Program& program, std::optional<std::size_t> limit) {
    const Typed typed = type_check(
        {{.path = "main", .text = std::format("{}{}{}", kHelpers, kViews, program.text())}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    if (!typed.analysis.diagnostics.empty()) {
        return 0;
    }
    double shortest = std::numeric_limits<double>::max();
    for (int run = 0; run < kRuns; ++run) {
        const auto before = std::chrono::steady_clock::now();
        const auto found =
            ownership::check(typed.checked.map, typed.checked.package, typed.checked.resolution,
                             typed.analysis, limit.value_or(nex::kDefaultMaxDiagnostics));
        const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - before;
        shortest = std::min(shortest, taken.count());
        if (!found) {
            ADD_FAILURE() << found.error();
            return 0;
        }
        expect_found(typed, *found, program, limit);
    }
    return shortest;
}

// Checks a family at the size and at twice the size.
void expect_growth(const std::function<Program(std::size_t)>& family, std::size_t size, double most,
                   std::optional<std::size_t> limit = std::nullopt) {
    const double once = seconds_to_check(family(size), limit);
    const double twice = seconds_to_check(family(2 * size), limit);
    const double ratio = twice / std::max(once, kShortest);
    testing::Test::RecordProperty("check_seconds", std::format("{:.3f} {:.3f}", once, twice));
    std::println("check: {:.3f} s at {}, {:.3f} s at {}, ratio {:.2f}", once, size, twice, 2 * size,
                 ratio);
    EXPECT_LE(ratio, most);
}

// `p0: Vec<u8>` and on, each after a comma.
void add_parameters(Program& program, std::size_t count, std::string_view mode) {
    for (std::size_t at = 0; at < count; ++at) {
        program.add(", {}p{}: Vec<u8>", mode, at);
    }
}

// Every view is live across a branch for each of those after it, so each batch of views walks the
// blocks of all: quadratic by design.
[[nodiscard]] Program many_views_of_one_owner(std::size_t views) {
    Program program;
    program.add("fn g(flag: bool, take p: Vec<u8>) {{\n");
    for (std::size_t at = 0; at < views; ++at) {
        program.add("    let v{} = p[..]\n    if flag {{\n    }}\n", at);
    }
    program.refuse("NX0201");
    program.add("    p.clear()\n");
    for (std::size_t at = 0; at < views; ++at) {
        program.add("    look(v{})\n", at);
    }
    program.add("    p.clear()\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyViewsOfOneOwner) {
    expect_growth(many_views_of_one_owner, 8'000, kQuadratic);
}

[[nodiscard]] Program many_owners_joined_into_one_view(std::size_t owners) {
    Program program;
    program.add("enum K {{ c0");
    for (std::size_t at = 1; at < owners; ++at) {
        program.add(", c{}", at);
    }
    program.add(" }}\nfn g(k: K");
    add_parameters(program, owners, "take ");
    program.add(") {{\n    let v: View<u8> = match k {{\n");
    for (std::size_t at = 0; at < owners; ++at) {
        program.add("        .c{0} => p{0}[..],\n", at);
    }
    program.add("    }}\n");
    program.refuse("NX0201");
    program.add("    p{}.clear()\n    look(v)\n", owners / 2);
    for (std::size_t at = 0; at < owners; ++at) {
        program.add("    p{}.clear()\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ManyOwnersJoinedIntoOneView) {
    expect_growth(many_owners_joined_into_one_view, 8'000, kQuadratic);
}

// The last argument has a branch, and edits what all the others are lent.
[[nodiscard]] Program many_arguments_of_one_root(std::size_t arguments) {
    Program program;
    program.add("fn eat(");
    for (std::size_t at = 0; at < arguments; ++at) {
        program.add("p{}: Vec<u8>, ", at);
    }
    program.add("n: usize) {{ }}\nfn g(o: Option<u8>, take p: Vec<u8>) {{\n    eat(");
    for (std::size_t at = 0; at < arguments; ++at) {
        program.add("p, ");
    }
    program.refuse("NX0204");
    program.add("match o {{ .some(_) => empty_out(p), .none => 0 }})\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyArgumentsOfOneRootWithABranchInTheLast) {
    expect_growth(many_arguments_of_one_root, 80'000, kLinear);
}

[[nodiscard]] Program many_arguments_of_many_roots(std::size_t arguments) {
    Program program;
    program.add("fn eat(");
    for (std::size_t at = 0; at < arguments; ++at) {
        program.add("p{}: Vec<u8>, ", at);
    }
    program.add("n: usize) {{ }}\nfn g(o: Option<u8>");
    add_parameters(program, arguments, "take ");
    program.add(") {{\n    eat(");
    for (std::size_t at = 0; at < arguments; ++at) {
        program.add("p{}, ", at);
    }
    program.refuse("NX0204");
    program.add("match o {{ .some(_) => empty_out(p0), .none => 0 }})\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyArgumentsOfManyRootsWithABranchInTheLast) {
    expect_growth(many_arguments_of_many_roots, 40'000, kLinear);
}

// Nests of loops to the depth that the parser takes. Each level views a var, and gives the view
// again after the loops inside it, so that versions of it meet at the head of its loop. The size is
// the number of nests, each of which is apart from the others.
[[nodiscard]] Program loops_of_views(std::size_t nests) {
    constexpr std::size_t kDeep = nex::kMaxDepth - 3;
    Program program;
    program.add("fn g(n: usize) {{\n");
    for (std::size_t nest = 0; nest < nests; ++nest) {
        for (std::size_t at = 0; at < kDeep; ++at) {
            program.add("var x{0}_{1} = fresh()\nvar v{0}_{1} = x{0}_{1}[..]\n"
                        "for _ in 0..n {{\nlook(v{0}_{1})\n",
                        nest, at);
        }
        for (std::size_t at = kDeep; at-- > 0;) {
            program.add("x{0}_{1}.clear()\nv{0}_{1} = x{0}_{1}[..]\n}}\n", nest, at);
        }
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ViewsInLoopsNestedToTheDepthLimit) {
    expect_growth(loops_of_views, 50, kLinear);
}

// Each view holds what the one before holds and one owner more. What a batch of them has is found
// by walking back along the chain: quadratic by design.
[[nodiscard]] Program chain_of_views(std::size_t links) {
    Program program;
    program.add("fn g(o: Option<u8>");
    add_parameters(program, links, "take ");
    program.add(") {{\n    let h0 = p0[..]\n");
    for (std::size_t at = 1; at < links; ++at) {
        program.add("    let h{0} = match o {{ .some(_) => h{1}, .none => p{0}[..] }}\n", at,
                    at - 1);
    }
    program.refuse("NX0201");
    program.add("    p0.clear()\n    look(h{})\n", links - 1);
    for (std::size_t at = 0; at < links; ++at) {
        program.add("    p{}.clear()\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, AChainWhereEachViewAddsAnOwner) {
    expect_growth(chain_of_views, 8'000, kQuadratic);
}

// One binding with a view of each owner on a branch of its own, used, then each owner cleared.
// Each version holds what the one before holds: quadratic by design.
[[nodiscard]] Program one_binding_of_many_owners(std::size_t owners) {
    Program program;
    program.add("fn g(flag: bool");
    add_parameters(program, owners, "take ");
    program.add(") {{\n    var v = p0[..]\n");
    for (std::size_t at = 1; at < owners; ++at) {
        program.add("    if flag {{\n        v = p{}[..]\n    }}\n", at);
    }
    program.add("    look(v)\n");
    for (std::size_t at = 0; at < owners; ++at) {
        program.add("    p{}.clear()\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, OneViewGivenEachOwnerOnABranchThenEachCleared) {
    expect_growth(one_binding_of_many_owners, 8'000, kQuadratic);
}

// Each store makes a version, and each branch another where they meet, all of which hold what the
// ones before hold, as a store through a ViewMut releases nothing: quadratic by design. The caller
// is left with both views, so each clear is refused.
[[nodiscard]] Program stores_on_branches(std::size_t stores) {
    Program program;
    program.add("fn g(flag: bool, edit h: ViewMut<View<u8>>, edit p: Vec<u8>,"
                " edit q: Vec<u8>) {{\n    h[0] = p[..]\n");
    for (std::size_t at = 0; at < stores; ++at) {
        program.add("    if flag {{\n        h[0] = q[..]\n    }}\n");
    }
    program.refuse("NX0201");
    program.add("    q.clear()\n    look(h[0])\n");
    program.refuse("NX0201");
    program.add("    p.clear()\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyStoresThroughOneViewMutOnBranches) {
    expect_growth(stores_on_branches, 4'000, kQuadratic);
}

// Each local is an owner that ends with the function, so it is spread towards what is returned.
[[nodiscard]] Program many_returns(std::size_t returns) {
    Program program;
    program.add("fn g(flag: bool, p: Vec<u8>) -> View<u8> {{\n");
    for (std::size_t at = 0; at < returns; ++at) {
        program.add("    let x{0} = fresh()\n    look(x{0}[..])\n    let v{0} = p[..]\n"
                    "    if flag {{\n        return v{0}\n    }}\n",
                    at);
    }
    program.add("    return p[..]\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyReturns) { expect_growth(many_returns, 8'000, kLinear); }

// Every return is refused, each for an owner of its own. Only those up to the limit are explained,
// which is linear in the graph for each.
[[nodiscard]] Program many_returns_of_local_views(std::size_t returns) {
    Program program;
    program.add("fn g(flag: bool, p: Vec<u8>) -> View<u8> {{\n");
    for (std::size_t at = 0; at < returns; ++at) {
        program.add("    let x{0} = fresh()\n    if flag {{\n        return x{0}[..]\n    }}\n",
                    at);
    }
    program.add("    return p[..]\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyReturnsOfViewsOfLocals) {
    constexpr std::size_t kReports = 10;
    expect_growth(many_returns_of_local_views, 8'000, kLinear, kReports);
}

// Every return gives views of parameters that are not the origin, more of them at each.
[[nodiscard]] Program many_returns_of_another_origin(std::size_t returns) {
    Program program;
    program.add("fn g(flag: bool, v: View<u8>");
    add_parameters(program, returns, "");
    program.add(") -> View<u8> from v {{\n    var w = v\n");
    for (std::size_t at = 0; at < returns; ++at) {
        program.add("    if flag {{\n        w = p{}[..]\n    }}\n    if flag {{\n"
                    "        return w\n    }}\n",
                    at);
    }
    program.add("    return v\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyReturnsOfAnotherOrigin) {
    constexpr std::size_t kReports = 10;
    expect_growth(many_returns_of_another_origin, 8'000, kLinear, kReports);
}

[[nodiscard]] Program many_block_ends(std::size_t blocks) {
    Program program;
    program.add("fn g(flag: bool) {{\n");
    for (std::size_t at = 0; at < blocks; ++at) {
        program.add("    if flag {{\n        let x = fresh()\n        let v = x[..]\n"
                    "        look(v)\n    }}\n");
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ManyBlockEnds) { expect_growth(many_block_ends, 8'000, kLinear); }

// Each block ends an owner that the outer view may have, and the next use of that view is found
// from each end, 64 at a time: quadratic by design. They share that use, so it is reported once.
[[nodiscard]] Program many_block_ends_under_one_view(std::size_t blocks) {
    Program program;
    program.add("fn g(flag: bool, p: Vec<u8>) {{\n    var v = p[..]\n");
    for (std::size_t at = 0; at < blocks; ++at) {
        program.add("    if flag {{\n        let x = fresh()\n        v = x[..]\n    }}\n");
    }
    program.refuse("NX0202");
    program.add("    look(v)\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyBlockEndsUnderOneView) {
    expect_growth(many_block_ends_under_one_view, 4'000, kQuadratic);
}

// Each new value of the var is made of the one before, in a row and in a loop after that. Each
// holds what the first one views, through all between: quadratic by design, as any chain is.
[[nodiscard]] Program many_values_of_one_view_mut(std::size_t values) {
    Program program;
    program.add("fn rows(edit w: ViewMut<Vec<u8>>) -> ViewMut<Vec<u8>> {{ return rows(w) }}\n"
                "fn g(edit w: ViewMut<Vec<u8>>, n: usize) {{\n    var x = rows(w)\n");
    for (std::size_t at = 0; at < values; ++at) {
        program.add("    x = rows(x)\n    x[0].clear()\n");
    }
    program.add("    for _ in 0..n {{\n");
    for (std::size_t at = 0; at < values; ++at) {
        program.add("    x[0].clear()\n    x = rows(x)\n");
    }
    program.add("    }}\n    x[0].clear()\n}}\n");
    return program;
}

// The steps grow by 4 at every size, but a larger graph leaves the cache at twice the size, and
// each step then takes longer. So this size is small.
TEST(OwnershipScaling, ManyValuesOfOneViewMut) {
    expect_growth(many_values_of_one_view_mut, 1'000, kQuadratic);
}

// The calls of the families below.
constexpr std::string_view kSame{"fn same(v: View<u8>) -> View<u8> { return v }\n"};

// Every result is live across a branch for each of those after it: quadratic by design, as views
// are.
[[nodiscard]] Program many_call_results_of_one_owner(std::size_t results) {
    Program program;
    program.add("{}fn g(flag: bool, take p: Vec<u8>) {{\n", kSame);
    for (std::size_t at = 0; at < results; ++at) {
        program.add("    let v{} = same(p[..])\n    if flag {{\n    }}\n", at);
    }
    program.refuse("NX0201");
    program.add("    p.clear()\n");
    for (std::size_t at = 0; at < results; ++at) {
        program.add("    look(v{})\n", at);
    }
    program.add("    p.clear()\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyCallResultsOfOneOwner) {
    expect_growth(many_call_results_of_one_owner, 8'000, kQuadratic);
}

// Each result is of the one before or of one owner more: quadratic by design, as any chain is.
[[nodiscard]] Program chain_of_calls(std::size_t links) {
    Program program;
    program.add("{}fn g(o: Option<u8>", kSame);
    add_parameters(program, links, "take ");
    program.add(") {{\n    let h0 = same(p0[..])\n");
    for (std::size_t at = 1; at < links; ++at) {
        program.add("    let h{0} = same(match o {{ .some(_) => h{1}, .none => p{0}[..] }})\n", at,
                    at - 1);
    }
    program.refuse("NX0201");
    program.add("    p0.clear()\n    look(h{})\n", links - 1);
    for (std::size_t at = 0; at < links; ++at) {
        program.add("    p{}.clear()\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, AChainOfCalls) { expect_growth(chain_of_calls, 8'000, kQuadratic); }

// As ManyStoresThroughOneViewMutOnBranches, with a call that may store in place of each store.
[[nodiscard]] Program storing_calls_on_branches(std::size_t calls) {
    Program program;
    program.add("fn store(edit w: ViewMut<View<u8>>, v: View<u8>) {{ w[0] = v }}\n"
                "fn g(flag: bool, edit h: ViewMut<View<u8>>, edit p: Vec<u8>,"
                " edit q: Vec<u8>) {{\n    store(h, p[..])\n");
    for (std::size_t at = 0; at < calls; ++at) {
        program.add("    if flag {{\n        store(h, q[..])\n    }}\n");
    }
    program.refuse("NX0201");
    program.add("    q.clear()\n    look(h[0])\n");
    program.refuse("NX0201");
    program.add("    p.clear()\n}}\n");
    return program;
}

TEST(OwnershipScaling, ManyStoringCallsOnBranches) {
    expect_growth(storing_calls_on_branches, 4'000, kQuadratic);
}

// Any of the sources may be stored in any of the targets.
[[nodiscard]] Program one_call_of_many_targets_and_sources(std::size_t count) {
    Program program;
    program.add("fn fill(");
    for (std::size_t at = 0; at < count; ++at) {
        program.add("{0}edit t{1}: ViewMut<View<u8>>, s{1}: View<u8>", at == 0 ? "" : ", ", at);
    }
    program.add(") {{ }}\nfn g(flag: bool");
    for (std::size_t at = 0; at < count; ++at) {
        program.add(", edit h{0}: ViewMut<View<u8>>, edit p{0}: Vec<u8>", at);
    }
    program.add(") {{\n    fill(");
    for (std::size_t at = 0; at < count; ++at) {
        program.add("{0}h{1}, p{1}[..]", at == 0 ? "" : ", ", at);
    }
    program.add(")\n");
    program.refuse("NX0201");
    program.add("    p{}.clear()\n}}\n", count / 2);
    return program;
}

TEST(OwnershipScaling, OneCallWithManyTargetsAndSources) {
    expect_growth(one_call_of_many_targets_and_sources, 10'000, kLinear);
}

// A ViewMut that no binding names goes through calls nested as deep as the parser takes: quadratic
// in that depth, which is bounded. The size is the number of such statements.
[[nodiscard]] Program unnamed_chains_of_view_mut_calls(std::size_t chains) {
    constexpr std::size_t kDeep = (nex::kMaxDepth - 6) / 2;
    std::string chain = "w";
    for (std::size_t at = 0; at < kDeep; ++at) {
        chain = std::format("rows({})[..]", chain);
    }
    Program program;
    program.add("fn rows(edit w: ViewMut<Vec<u8>>) -> ViewMut<Vec<u8>> {{ return rows(w) }}\n"
                "fn row(edit w: ViewMut<Vec<u8>>) -> View<u8> {{ return row(w) }}\n"
                "fn g(edit w: ViewMut<Vec<u8>>) {{\n");
    for (std::size_t at = 0; at < chains; ++at) {
        program.add("    look(row({}))\n", chain);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, UnnamedViewMutCallChainsToTheDepthLimit) {
    expect_growth(unnamed_chains_of_view_mut_calls, 100, kLinear);
}

// Each var view is given the next one in a loop, so every view has, in the end, what each other has
// and there is one cycle through them all. A batch must spread what its views have gathered
// together: were each to go round the cycle on its own, this would take minutes.
TEST(OwnershipScaling, ViewsGivenToEachOtherInALoop) {
    constexpr std::size_t kViewCount = 32'000;
    std::string text = "fn look(v: View<u8>) { }\nfn g(take p: Vec<u8>, m: usize) {\n";
    for (std::size_t at = 0; at < kViewCount; ++at) {
        std::format_to(std::back_inserter(text), "    var v{} = p[..]\n", at);
    }
    text += "    for _ in 0..m {\n";
    for (std::size_t at = 0; at < kViewCount; ++at) {
        std::format_to(std::back_inserter(text), "        look(v{0})\n        v{0} = v{1}[..]\n",
                       at, (at + 1) % kViewCount);
    }
    text += "    }\n    consume(take p)\n}\n";
    EXPECT_EQ(checked_in_time(text), std::vector<Reported>{});
}

// ----- The cleanup plan -----

// Before each program of its families, after the lines of kHelpers.
constexpr std::string_view kMade{"enum Fault { bad }\n"
                                 "enum Side { left, right }\n"
                                 "fn fresh() -> Vec<u8> => fresh()\n"
                                 "fn open() -> Vec<u8> throws(Fault) { return fresh() }\n"
                                 "enum Lost { lost(Vec<u8>) }\n"
                                 "fn risky() -> Vec<u8> throws(Lost) { return fresh() }\n"
                                 "fn pass(take x: Vec<u8>) -> Vec<u8> => x\n"
                                 "fn pick(x: Vec<u8>, take y: Vec<u8>) -> Vec<u8> => y\n"};

// A plan takes buffers of many megabytes, which glibc gives back to the system when they are freed.
// Each run of the larger size would then fault its pages in again and those of the smaller would
// not, so the ratio would measure the memory and not the planner.
void keep_freed_memory() {
#ifdef __GLIBC__
    EXPECT_EQ(mallopt(M_MMAP_MAX, 0), 1);
    EXPECT_EQ(mallopt(M_TRIM_THRESHOLD, -1), 1);
#endif
}

// The shortest of a few runs that plan every graph of the program, which must have as many flags
// as it says.
[[nodiscard]] double seconds_to_plan(const Program& program, std::size_t flags) {
    const Typed typed = type_check(
        {{.path = "main", .text = std::format("{}{}{}", kHelpers, kMade, program.text())}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    if (!typed.analysis.diagnostics.empty()) {
        return 0;
    }
    const nex::analysis::flow::GraphSet set = nex::analysis::flow::build_graphs(
        typed.checked.map, typed.checked.package, typed.checked.resolution, typed.analysis);
    keep_freed_memory();
    double shortest = std::numeric_limits<double>::max();
    for (int run = 0; run < kRuns; ++run) {
        const auto before = std::chrono::steady_clock::now();
        ownership::CleanupTypes types{typed.checked.resolution, typed.analysis};
        std::size_t found = 0;
        for (const nex::analysis::flow::Graph& graph : set.graphs) {
            found +=
                ownership::plan_cleanup(graph, types, {.with_drop_block = {}}).flagged().size();
        }
        const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - before;
        shortest = std::min(shortest, taken.count());
        EXPECT_EQ(found, flags);
    }
    return shortest;
}

// The flags of a program of a family: so many for each unit of its size, and so many more.
struct Flags {
    std::size_t each{};
    std::size_t more{};
};

// Plans a family at the size and at twice the size.
void expect_plan_growth(const std::function<Program(std::size_t)>& family, std::size_t size,
                        Flags flags, double most) {
    const double once = seconds_to_plan(family(size), (size * flags.each) + flags.more);
    const double twice = seconds_to_plan(family(2 * size), (2 * size * flags.each) + flags.more);
    const double ratio = twice / std::max(once, kShortest);
    testing::Test::RecordProperty("plan_seconds", std::format("{:.3f} {:.3f}", once, twice));
    std::println("plan: {:.3f} s at {}, {:.3f} s at {}, ratio {:.2f}", once, size, twice, 2 * size,
                 ratio);
    EXPECT_LE(ratio, most);
}

// Each level joins what the level inside it gives, so the storage of all the joined values begins
// in the order opposite to the one they are made in: the first scope end is of the first one made,
// and all the others come before it. The size is the depth, up to the most that the parser takes.
constexpr std::size_t kJoinDepth = (nex::kMaxDepth - 8) / 2;
constexpr std::size_t kNests = 200;

[[nodiscard]] Program nested_joins(std::size_t depth) {
    std::string joined = "fresh()";
    for (std::size_t at = 0; at < depth; ++at) {
        joined = std::format("open() catch pick(fresh(), {})", joined);
    }
    Program program;
    program.add("fn g() {{\n");
    for (std::size_t at = 0; at < kNests; ++at) {
        program.add("    peek({})\n", joined);
    }
    program.add("}}\n");
    return program;
}

// For each level: the result of open, which is moved on one way only, and what fresh makes for
// pick on the other.
TEST(OwnershipScaling, PlanOfJoinsNestedToTheDepthLimit) {
    expect_plan_growth(nested_joins, kJoinDepth / 2, {.each = 2 * kNests}, kLinear);
}

// One statement with a joined value for each argument, held past the ways that make all the others:
// quadratic by design, as parameters are below.
[[nodiscard]] Program many_joined_arguments(std::size_t arguments) {
    Program program;
    program.add("fn eat(");
    for (std::size_t at = 0; at < arguments; ++at) {
        program.add("{}p{}: Vec<u8>", at == 0 ? "" : ", ", at);
    }
    program.add(") {{ }}\nfn g() {{\n    eat(");
    for (std::size_t at = 0; at < arguments; ++at) {
        program.add("{}open() catch fresh()", at == 0 ? "" : ", ");
    }
    program.add(")\n}}\n");
    return program;
}

TEST(OwnershipScaling, PlanOfManyJoinedArguments) {
    expect_plan_growth(many_joined_arguments, 4'000, {.each = 1}, kQuadratic);
}

// Many exits from inside a statement that makes many values after them, whose storage begins
// before. None of the exits may look at each of those, though no binding ends in between.
[[nodiscard]] Program many_exits_before_many_temporaries(std::size_t count) {
    Program program;
    program.add("fn eat(");
    for (std::size_t at = 0; at <= count; ++at) {
        program.add("{}p{}: Vec<u8>", at == 0 ? "" : ", ", at);
    }
    program.add(") -> Vec<u8> => fresh()\n"
                "fn g(side: Side) throws(Fault) {{\n    peek(match side {{\n"
                "        .left => eat(open() catch {{\n");
    for (std::size_t at = 0; at < count; ++at) {
        program.add("            peek(open()?)\n");
    }
    program.add("            return\n        }}");
    for (std::size_t at = 0; at < count; ++at) {
        program.add(", fresh()");
    }
    program.add("),\n        .right => fresh(),\n    }})\n}}\n");
    return program;
}

// What eat is lent, the joined value and one for each fresh, is made in one arm only.
TEST(OwnershipScaling, PlanOfManyExitsBeforeManyTemporaries) {
    expect_plan_growth(many_exits_before_many_temporaries, 10'000, {.each = 1, .more = 1}, kLinear);
}

// Every arm has a binding and an exit, and what all the arms make begins in one block. Each binding
// is dropped after what its own arm has made, and may not look at what the others make.
[[nodiscard]] Program many_arms_with_bindings_and_exits(std::size_t arms) {
    Program program;
    program.add("enum K {{ c0");
    for (std::size_t at = 1; at < arms; ++at) {
        program.add(", c{}", at);
    }
    program.add(" }}\nfn g(k: K) throws(Fault) {{\n    peek(match k {{\n");
    for (std::size_t at = 0; at < arms; ++at) {
        program.add("        .c{} => risky() catch |e| pass(open()?),\n", at);
    }
    program.add("    }})\n}}\n");
    return program;
}

// Every value is moved on, or dropped on the one way that still holds it.
TEST(OwnershipScaling, PlanOfManyArmsWithBindingsAndExits) {
    expect_plan_growth(many_arms_with_bindings_and_exits, 8'000, {}, kLinear);
}

// Every parameter may be held to the end, past the branches of all the others, so each batch of
// them walks the blocks of all: quadratic by design, as the loan checker is.
[[nodiscard]] Program many_parameters_moved_on_branches(std::size_t parameters) {
    Program program;
    program.add("fn g(flag: bool");
    add_parameters(program, parameters, "take ");
    program.add(") {{\n");
    for (std::size_t at = 0; at < parameters; ++at) {
        program.add("    if flag {{\n        consume(take p{})\n    }}\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, PlanOfManyParametersMovedOnBranches) {
    expect_plan_growth(many_parameters_moved_on_branches, 4'000, {.each = 1}, kQuadratic);
}

// Each struct holds the one before, so that a walk that recursed would leave the stack.
[[nodiscard]] Program chain_of_structs(std::size_t structs) {
    Program program;
    program.add("struct S0 {{ item: Vec<u8> }}\n");
    for (std::size_t at = 1; at <= structs; ++at) {
        program.add("struct S{} {{ n: u8, item: S{} }}\n", at, at - 1);
    }
    program.add(
        "fn g(flag: bool, take last: S{0}) {{\n    if flag {{\n        h(take last)\n    }}\n}}\n"
        "fn h(take last: S{0}) {{ }}\n",
        structs);
    return program;
}

TEST(OwnershipScaling, PlanOfAChainOfStructs) {
    constexpr std::size_t kStructs = 50'000;
    std::println("plan: {} s", seconds_to_plan(chain_of_structs(kStructs), 1));
}

// ----- Field moves (ADR 0055) -----

// A struct with a field for each of the size, and g, which owns one as `q`.
void add_struct_owner(Program& program, std::size_t fields) {
    program.add("struct P {{ ");
    for (std::size_t at = 0; at < fields; ++at) {
        program.add("f{}: Vec<u8>, ", at);
    }
    program.add("}}\nfn made() -> P => made()\nfn whole(p: P) {{ }}\n"
                "fn g(flag: bool, take p: P) {{\n    var q = p\n");
}

// Each field is followed past the branches of the others: quadratic by design, as parameters are.
[[nodiscard]] Program many_fields_moved_on_branches(std::size_t fields) {
    Program program;
    add_struct_owner(program, fields);
    for (std::size_t at = 0; at < fields; ++at) {
        program.add("    if flag {{\n        consume(take q.f{})\n    }}\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ManyFieldsMovedOnBranches) {
    expect_growth(many_fields_moved_on_branches, 4'000, kQuadratic);
}

TEST(OwnershipScaling, PlanOfManyFieldsMovedOnBranches) {
    expect_plan_growth(many_fields_moved_on_branches, 4'000, {.each = 1}, kQuadratic);
}

// No branches, so the graph and what is done to each field are linear.
[[nodiscard]] Program many_fields_moved_in_a_row(std::size_t fields) {
    Program program;
    add_struct_owner(program, fields);
    for (std::size_t at = 0; at < fields; ++at) {
        program.add("    consume(take q.f{})\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ManyFieldsMovedInARow) {
    expect_growth(many_fields_moved_in_a_row, 8'000, kLinear);
}

TEST(OwnershipScaling, PlanOfManyFieldsMovedInARow) {
    expect_plan_growth(many_fields_moved_in_a_row, 8'000, {}, kLinear);
}

// Each use of the whole is one of each moved field: quadratic by design.
[[nodiscard]] Program many_whole_uses_after_field_moves(std::size_t size) {
    Program program;
    add_struct_owner(program, size);
    for (std::size_t at = 0; at < size; ++at) {
        program.add("    consume(take q.f{0})\n    q.f{0} = fresh()\n", at);
    }
    for (std::size_t at = 0; at < size; ++at) {
        program.add("    whole(q)\n");
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ManyWholeUsesAfterFieldMoves) {
    expect_growth(many_whole_uses_after_field_moves, 1'000, kQuadratic);
}

TEST(OwnershipScaling, PlanOfManyWholeUsesAfterFieldMoves) {
    expect_plan_growth(many_whole_uses_after_field_moves, 1'000, {}, kQuadratic);
}

// Each store of the whole fills each moved field, and finds one of them empty: quadratic by design.
[[nodiscard]] Program many_stores_after_field_moves(std::size_t size) {
    Program program;
    add_struct_owner(program, size);
    for (std::size_t at = 0; at < size; ++at) {
        program.add("    consume(take q.f{})\n    q = made()\n", at);
    }
    program.add("}}\n");
    return program;
}

TEST(OwnershipScaling, ManyStoresAfterFieldMoves) {
    expect_growth(many_stores_after_field_moves, 1'000, kQuadratic);
}

TEST(OwnershipScaling, PlanOfManyStoresAfterFieldMoves) {
    expect_plan_growth(many_stores_after_field_moves, 500, {}, kQuadratic);
}

}  // namespace
