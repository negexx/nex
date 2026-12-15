// Storage checkpoint of the syntax tree (slice 3, step 4a'): how many heap allocations a parse
// makes and how many bytes it keeps, on eight generated files, and the proof that a change of
// storage does not change what the tree says.
//
// This test is its own executable because it replaces the global allocation functions to count
// them (alloc_counter.cpp). It parses nothing but the generated workloads of storage_workloads.hpp.
//
// What is counted. The region starts at the call parse(map, file) and ends when the ParseResult
// is alive and the tokens that parse made are freed (parse frees them before it returns), so:
//   - parse allocations: every allocation of the call, the lexer's included (the token vector and
//     its growth);
//   - lex allocations: the same call of lex(map, file) alone, tokens freed, on the same file;
//   - tree allocations: parse minus lex: what the parser, the tree and the diagnostics merge add.
//     This is the number that a change of tree storage moves, and the one that the per-node bound
//     below is about;
//   - live bytes: the bytes that the caller asked for in blocks that are still allocated when the
//     region ends: the ParseResult, with the capacity of every vector in it.
// The per-node figures divide by ParseStats::nodes_created, the nodes that the parser made, the
// ones that a failed item had made and the tree rolled back included: it is the work done, and
// the number that the tree's own node count is at most.
//
// The structural digest walks a tree through the public accessors only and hashes every node's
// kind, span, ID and children in source order, and every list element, so it is the same
// for any storage that gives the same answers to those accessors.
#include "alloc_counter.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"
#include "storage_workloads.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <new>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace {

using nex::DeclId;
using nex::ExprId;
using nex::TypeId;

// ----- The counter itself -----

struct alignas(64) OverAligned {
    std::array<char, 64> bytes{};
};

// A compiler may drop an allocation that nothing observes. The address escapes through a volatile
// variable, which it must write, so the allocation stays.
void keep(const void* pointer) noexcept {
    const void* volatile escaped = pointer;
    static_cast<void>(escaped);
}

// The array forms and the aligned and no-throw forms are written out here on purpose: each is one
// of the allocation functions that alloc_counter.cpp replaces.
TEST(AllocCounter, CountsEveryFormOfNewAndDeleteAndTheLiveBytes) {
    const nex_test::AllocStats start = nex_test::alloc_stats();
    const auto* const one = new int{1};
    const auto* const many = new int[25]{};
    const auto* const bytes = new char[1000]{};
    const auto* const aligned = new OverAligned{};
    const auto* const no_throw = new (std::nothrow) int{5};
    keep(one);
    keep(many);
    keep(bytes);
    keep(aligned);
    keep(no_throw);
    const nex_test::AllocStats inside = nex_test::alloc_stats();
    EXPECT_EQ(inside.allocations - start.allocations, 5U);
    EXPECT_EQ(inside.live_bytes - start.live_bytes,
              static_cast<std::int64_t>(sizeof(int) + (25 * sizeof(int)) + 1000 +
                                        sizeof(OverAligned) + sizeof(int)));
    EXPECT_EQ(std::bit_cast<std::uintptr_t>(aligned) % alignof(OverAligned), 0U);
    EXPECT_EQ(*one + *no_throw, 6);
    delete no_throw;
    delete aligned;
    delete[] bytes;
    delete[] many;
    delete one;
    const nex_test::AllocStats end = nex_test::alloc_stats();
    EXPECT_EQ(end.allocations - start.allocations, 5U);
    EXPECT_EQ(end.live_bytes, start.live_bytes);
}

// ----- The structural digest -----

// FNV-1a over 64-bit numbers (a byte at a time) and over text.
class Digest {
public:
    void number(std::uint64_t value) noexcept {
        for (unsigned shift = 0; shift < 64; shift += 8) {
            byte(static_cast<unsigned char>((value >> shift) & 0xFFU));
        }
    }

    void text(std::string_view value) noexcept {
        number(value.size());
        for (const char character : value) {
            byte(static_cast<unsigned char>(character));
        }
    }

    [[nodiscard]] std::uint64_t value() const noexcept { return state_; }

private:
    static constexpr std::uint64_t kPrime = 1099511628211ULL;

    void byte(unsigned char value) noexcept {
        state_ ^= value;
        state_ *= kPrime;
    }

    std::uint64_t state_ = 14695981039346656037ULL;
};

void mix(Digest& digest, nex::Span span) noexcept {
    digest.number(span.begin);
    digest.number(span.end);
}

// A path: how many segments, then each.
void mix(Digest& digest, const nex::SyntaxTree& tree, const nex::Path& path) {
    const auto segments = tree.list(path.segments);
    digest.number(segments.size());
    for (const nex::Span segment : segments) {
        mix(digest, segment);
    }
}

// What is left to visit: a node of one of three arenas the parser fills.
using Work = std::variant<DeclId, TypeId, ExprId>;

void visit(Digest& digest, const nex::SyntaxTree& tree, DeclId id, std::vector<Work>& stack) {
    const nex::DeclNode& node = tree.decl(id);
    digest.text("decl");
    digest.number(id.index);
    digest.number(node.data.index());
    mix(digest, node.span);
    if (const auto* import = std::get_if<nex::ImportDecl>(&node.data)) {
        digest.number(import->pub ? 1U : 0U);
        mix(digest, tree, import->path);
        digest.number(import->tail.index());
        if (const auto* alias = std::get_if<nex::ImportAlias>(&import->tail)) {
            mix(digest, alias->name);
        } else if (const auto* list = std::get_if<nex::ImportList>(&import->tail)) {
            const auto items = tree.list(list->items);
            digest.number(items.size());
            for (const nex::ImportItem item : items) {
                mix(digest, item.name);
                digest.number(item.alias.has_value() ? 1U : 0U);
                if (item.alias.has_value()) {
                    mix(digest, *item.alias);
                }
            }
        }
    } else if (const auto* alias = std::get_if<nex::TypeAlias>(&node.data)) {
        digest.number(alias->pub ? 1U : 0U);
        mix(digest, alias->name);
        stack.emplace_back(alias->type);
    }
}

void visit(Digest& digest, const nex::SyntaxTree& tree, TypeId id, std::vector<Work>& stack) {
    const nex::TypeNode& node = tree.type(id);
    digest.text("type");
    digest.number(id.index);
    digest.number(node.data.index());
    mix(digest, node.span);
    if (const auto* named = std::get_if<nex::NamedType>(&node.data)) {
        mix(digest, tree, named->path);
        const std::span<const TypeId> arguments = tree.list(named->type_args);
        digest.number(arguments.size());
        for (const TypeId argument : std::views::reverse(arguments)) {
            stack.emplace_back(argument);
        }
    } else if (const auto* array = std::get_if<nex::ArrayType>(&node.data)) {
        // The element comes off the stack first.
        stack.emplace_back(array->length);
        stack.emplace_back(array->element);
    }
}

void visit(Digest& digest, const nex::SyntaxTree& tree, ExprId id, std::vector<Work>& /*stack*/) {
    const nex::ExprNode& node = tree.expr(id);
    digest.text("expr");
    digest.number(id.index);
    digest.number(node.data.index());
    mix(digest, node.span);
    if (const auto* literal = std::get_if<nex::Literal>(&node.data)) {
        digest.number(static_cast<std::uint64_t>(literal->kind));
    } else if (const auto* path = std::get_if<nex::PathExpr>(&node.data)) {
        mix(digest, tree, path->path);
    }
}

// The digest of a whole tree, from the public accessors only, with an explicit stack and no
// recursion: the number of nodes of every arena, then every node reachable from items() in
// pre-order, children in source order.
[[nodiscard]] std::uint64_t tree_digest(const nex::SyntaxTree& tree) {
    Digest digest;
    digest.number(tree.decl_count());
    digest.number(tree.stmt_count());
    digest.number(tree.expr_count());
    digest.number(tree.type_count());
    digest.number(tree.pattern_count());
    digest.number(tree.items().size());
    std::vector<Work> stack;
    const std::span<const DeclId> items = tree.items();
    for (const DeclId item : std::views::reverse(items)) {
        stack.emplace_back(item);
    }
    while (!stack.empty()) {
        const Work work = stack.back();
        stack.pop_back();
        std::visit([&](const auto id) { visit(digest, tree, id, stack); }, work);
    }
    return digest.value();
}

// The diagnostics in their order: code, severity, message, primary span, the count of related
// locations and whether there is help.
[[nodiscard]] std::uint64_t diagnostics_digest(const std::vector<nex::Diagnostic>& diagnostics) {
    Digest digest;
    digest.number(diagnostics.size());
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        digest.number(diagnostic.code.number());
        digest.number(static_cast<std::uint64_t>(diagnostic.severity));
        digest.text(diagnostic.message);
        if (const auto* span = std::get_if<nex::Span>(&diagnostic.primary)) {
            mix(digest, *span);
        } else {
            digest.number(~std::uint64_t{});
        }
        digest.number(diagnostic.related.size());
        digest.number(diagnostic.help.has_value() ? 1U : 0U);
    }
    return digest.value();
}

[[nodiscard]] std::uint64_t digest_of_text(std::string text) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex::ParseResult result = nex::parse(fixture.map, fixture.id).value();
    return tree_digest(result.tree);
}

TEST(StorageDigest, SeesTheStructureTheSpansAndTheListsOfATree) {
    // The same text twice: the same digest.
    EXPECT_EQ(digest_of_text("type T = Option<a.b, [u8; 4]>\n"),
              digest_of_text("type T = Option<a.b, [u8; 4]>\n"));
    const std::uint64_t base = digest_of_text("type T = Option<a.b, c>\n");
    // A list that is shorter, longer, or nested one more level; a span that moves; a field.
    EXPECT_NE(base, digest_of_text("type T = Option<a.b>\n"));
    EXPECT_NE(base, digest_of_text("type T = Option<a.b, c, d>\n"));
    EXPECT_NE(base, digest_of_text("type T = Option<Option<a.b>, c>\n"));
    EXPECT_NE(base, digest_of_text("type T = Option<a, b.c>\n"));
    EXPECT_NE(base, digest_of_text("type T  = Option<a.b, c>\n"));
    EXPECT_NE(base, digest_of_text("pub type T = Option<a.b, c>\n"));
    EXPECT_NE(digest_of_text("import m.{x, y as z}\n"), digest_of_text("import m.{x, y}\n"));
    EXPECT_NE(digest_of_text("import m.{x, y}\n"), digest_of_text("import m.{x}\n"));
    EXPECT_NE(digest_of_text("type T = [u8; 4]\n"), digest_of_text("type T = [u8; n]\n"));
}

// ----- The measurements -----

struct Measurement {
    std::string name;
    std::uint64_t tokens{};
    std::uint64_t nodes_created{};
    std::uint64_t nodes_in_tree{};
    // The most elements that any container of the tree holds when the parse ends: an arena, the
    // items, or a pool.
    std::uint64_t most_elements{};
    std::uint64_t parse_allocations{};
    std::uint64_t lex_allocations{};
    std::int64_t live_bytes{};
    std::uint64_t tree_digest{};
    std::uint64_t diagnostics_digest{};
    std::size_t diagnostics{};
    std::size_t items{};
};

// The allocations that the parser, the tree and the diagnostics add to the lexer's own.
[[nodiscard]] std::uint64_t tree_allocations(const Measurement& measured) noexcept {
    return measured.parse_allocations - measured.lex_allocations;
}

[[nodiscard]] std::uint64_t most_elements_of(const nex::SyntaxTree& tree) {
    const nex::SyntaxTree::Mark mark = tree.mark();
    std::uint64_t most = std::max<std::uint64_t>(tree.items().size(), std::ranges::max(mark.lists));
    for (const std::uint32_t arena : {tree.decl_count(), tree.stmt_count(), tree.expr_count(),
                                      tree.type_count(), tree.pattern_count()}) {
        most = std::max<std::uint64_t>(most, arena);
    }
    return most;
}

[[nodiscard]] Measurement measure(const nex_test::Workload& workload) {
    const nex_test::Fixture fixture = nex_test::make_fixture(workload.text);
    Measurement measured{.name = workload.name};

    const nex_test::AllocStats before_lex = nex_test::alloc_stats();
    {
        const nex::LexResult lexed = nex::lex(fixture.map, fixture.id).value();
        measured.tokens = lexed.tokens.size();
    }
    measured.lex_allocations = nex_test::alloc_stats().allocations - before_lex.allocations;

    const nex_test::AllocStats before = nex_test::alloc_stats();
    std::expected<nex::ParseResult, nex::SourceError> parsed = nex::parse(fixture.map, fixture.id);
    const nex_test::AllocStats after = nex_test::alloc_stats();
    measured.parse_allocations = after.allocations - before.allocations;
    measured.live_bytes = after.live_bytes - before.live_bytes;

    const nex::ParseResult& result = parsed.value();
    measured.nodes_created = result.parse_stats.nodes_created;
    measured.nodes_in_tree = result.tree.node_count();
    measured.most_elements = most_elements_of(result.tree);
    measured.tree_digest = tree_digest(result.tree);
    measured.diagnostics_digest = diagnostics_digest(result.diagnostics);
    measured.diagnostics = result.diagnostics.size();
    measured.items = result.tree.items().size();
    return measured;
}

// Measured once, in the order of storage_workloads().
[[nodiscard]] const std::vector<Measurement>& measurements() {
    static const std::vector<Measurement> all = [] {
        std::vector<Measurement> measured;
        for (const nex_test::Workload& workload : nex_test::storage_workloads()) {
            measured.push_back(measure(workload));
        }
        return measured;
    }();
    return all;
}

// The structure of what each workload parses to, recorded from the layout of commit 1 of step 4a'
// (a vector for every list). A change of storage must keep every one of these. The digest of
// nested-255-repeated was checked on that layout too: commit 63474f3 gives 0xdc07d4b16c77bb9d on
// clang-cl Debug and Release and on GCC, as the current layout does.
struct Expected {
    std::string_view name;
    std::uint64_t tree_digest;
    std::uint64_t diagnostics_digest;
    std::size_t items;
    std::size_t diagnostics;
    std::uint64_t nodes_created;
};

constexpr std::array<Expected, 8> kExpected{{
    {.name = "single-name",
     .tree_digest = 0x3d6efebf9b14bc52ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 20000},
    {.name = "repeated-path",
     .tree_digest = 0x60689bc3c89ffa65ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 20000},
    {.name = "mixed",
     .tree_digest = 0x1607d06f166bb150ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 32500},
    {.name = "distinct-names",
     .tree_digest = 0x88be92d05bff3535ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 20000},
    {.name = "import-lists",
     .tree_digest = 0xc2c621b767d07270ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 10000},
    {.name = "nested-255",
     .tree_digest = 0x59dd3823cccb3f3cULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 1,
     .diagnostics = 0,
     .nodes_created = 256},
    {.name = "nested-255-repeated",
     .tree_digest = 0xdc07d4b16c77bb9dULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 50,
     .diagnostics = 0,
     .nodes_created = 12800},
    {.name = "error-in-every-item",
     .tree_digest = 0xf8f8ae22e1d2a31dULL,
     .diagnostics_digest = 0xfbd72003cc59b170ULL,
     .items = 1,
     .diagnostics = 1,
     .nodes_created = 2},
}};

// What the layout of commit 1 of step 4a' (a vector for every list) costs on each workload: the
// tree allocations and the live bytes after the parse, as the workloads are measured here. The row
// of nested-255-repeated was measured later, on that layout (commit 63474f3), in each build. Counts
// depend on the standard library (a vector's growth, and in a debug build of the MSVC library the
// allocation that every container makes for its iterator checks), so there is one row for each
// build that was measured. A build that has no row is only reported.
struct Baseline {
    std::string_view build;
    std::array<std::uint64_t, 8> tree_allocations;
    std::array<std::int64_t, 8> live_bytes;
};

constexpr std::array<Baseline, 3> kBaselines{{
    {.build = "msvc-stl, iterator debugging on",
     .tree_allocations = {78731, 78732, 133034, 78731, 88711, 2382, 123935, 62},
     .live_bytes = {2228267, 2388267, 3557874, 2228267, 3128356, 42681, 2341421, 560}},
    {.build = "msvc-stl, iterator debugging off",
     .tree_allocations = {10121, 10122, 25148, 10121, 20101, 558, 25549, 10},
     .live_bytes = {1713859, 1873859, 2706354, 1713859, 2613956, 29281, 1641925, 320}},
    {.build = "libstdc++",
     .tree_allocations = {10076, 10077, 25094, 10076, 20065, 540, 25511, 11},
     .live_bytes = {2257152, 2417152, 3790640, 2257152, 3038400, 24604, 1503312, 306}},
}};

// A debug build of the MSVC library gives every container a pointer to its iterator checks.
constexpr bool kContainersCheckIterators = sizeof(std::vector<int>) > 3 * sizeof(void*);

#ifdef _MSVC_STL_VERSION
constexpr std::string_view kThisBuild = kContainersCheckIterators
                                            ? "msvc-stl, iterator debugging on"
                                            : "msvc-stl, iterator debugging off";
#elifdef __GLIBCXX__
constexpr std::string_view kThisBuild = "libstdc++";
#else
constexpr std::string_view kThisBuild = "unknown";
#endif

struct BaselineFigures {
    std::uint64_t tree_allocations{};
    std::int64_t live_bytes{};
};

// The baseline of one workload on this build, or nothing when this build has no row.
[[nodiscard]] std::optional<BaselineFigures> baseline_of(std::size_t workload) {
    const auto row = std::ranges::find(kBaselines, kThisBuild, &Baseline::build);
    if (row == kBaselines.end()) {
        return std::nullopt;
    }
    return BaselineFigures{.tree_allocations = row->tree_allocations.at(workload),
                           .live_bytes = row->live_bytes.at(workload)};
}

void expect_expected(const Measurement& measured, const Expected& expected) {
    SCOPED_TRACE(measured.name);
    EXPECT_EQ(measured.name, expected.name);
    EXPECT_EQ(measured.items, expected.items);
    EXPECT_EQ(measured.diagnostics, expected.diagnostics);
    EXPECT_EQ(measured.nodes_created, expected.nodes_created);
    EXPECT_EQ(measured.tree_digest, expected.tree_digest)
        << std::format("{:#018x}", measured.tree_digest);
    EXPECT_EQ(measured.diagnostics_digest, expected.diagnostics_digest)
        << std::format("{:#018x}", measured.diagnostics_digest);
}

TEST(StorageWorkloads, EveryWorkloadParsesToTheStructureOfTheBaseline) {
    const std::vector<Measurement>& all = measurements();
    ASSERT_EQ(all.size(), kExpected.size());
    for (std::size_t index = 0; index < all.size(); ++index) {
        expect_expected(all.at(index), kExpected.at(index));
    }
}

// ----- The pass rule of the storage checkpoint (as amended after step 4a') -----
//
// Every workload is accounted in the same way, and the table of the report shows each figure:
//   raw       the tree allocations of the workload (parse minus lex);
//   fixed     the tree allocations of a parse of an empty file in this build. In the MSVC library
//             with iterator checks every vector gets a proxy block each time the tree is moved,
//             so the fixed overhead is about 42 there and 0 with the other builds. It is not an
//             allocation of the storage layout. raw is never below it (asserted);
//   adjusted  raw minus fixed: what the workload itself costs;
//   budget    what adjusted may be at most (below).
//
// The budget of a workload of at least kLargeTree nodes is the literal rule: one allocation for
// each 100 nodes, 0.01 a node. A smaller tree has too few nodes for any layout to meet it, so its
// budget is the growth bound, which counts every container that a parse grows:
//   - the tree's: the five arenas, the items, and one pool for each kind of list (the size of
//     SyntaxTree::Pools, so a new kind of list raises the bound by its own term). The tree
//     doubles each when it is full (make_room), so a container that ends with n elements has made
//     at most 1 + ceil(log2(n + 1)) allocations;
//   - the parser's, which grow by the library's factor (1.5 in the MSVC library and 2 in
//     libstdc++, so the bound uses 1.5): the three scratch stacks, the parser's diagnostics and the
//     merged diagnostics, that is at most 1 + ceil(log1.5(n + 1)) each;
//   - the buffer that the merge's stable_sort may take: one allocation.
// n is the larger of the nodes that the parser created and the most elements that a container
// holds at the end (the workloads that are small have no list longer than their node count). The
// bound counts each container at its full growth, which a workload seldom needs for all of them,
// so it is an upper bound and not a prediction.
//
// The growth bound also holds for the large workloads, where it is looser than the literal rule. An
// adjusted count above it is an increase that no growing container explains, and the report says
// UNEXPLAINED INCREASE.
constexpr std::uint64_t kLargeTree = 10000;
// At most one allocation for each 100 nodes: 0.01 a node, without a floating-point product.
constexpr std::uint64_t kNodesPerAllocation = 100;
constexpr std::uint64_t kArenas = 5;
constexpr std::uint64_t kItemVectors = 1;
constexpr std::uint64_t kTreeVectors =
    kArenas + kItemVectors + std::tuple_size_v<nex::SyntaxTree::Pools>;
constexpr std::uint64_t kScratchStacks = 3;
constexpr std::uint64_t kDiagnosticVectors = 2;
constexpr std::uint64_t kLibraryVectors = kScratchStacks + kDiagnosticVectors;
constexpr std::uint64_t kSortBuffers = 1;
constexpr double kDoubling = 2.0;
constexpr double kLibraryGrowth = 1.5;

// The allocations of a parse that makes no node, a parse of an empty file.
[[nodiscard]] std::uint64_t fixed_allocations() {
    static const std::uint64_t fixed = tree_allocations(measure({.name = "empty", .text = ""}));
    return fixed;
}

// The allocations of one container that grows by `factor` to hold `elements`.
[[nodiscard]] std::uint64_t growth_steps(std::uint64_t elements, double factor) {
    const double steps = std::log(static_cast<double>(elements) + 1.0) / std::log(factor);
    return 1 + static_cast<std::uint64_t>(std::ceil(steps));
}

// The figures of one workload in the accounting above.
struct Account {
    std::uint64_t nodes{};
    std::uint64_t elements{};
    std::uint64_t raw{};
    std::uint64_t fixed{};
    std::uint64_t adjusted{};
    std::uint64_t growth_bound{};
    std::uint64_t budget{};
    bool literal{};
};

[[nodiscard]] Account account_of(const Measurement& measured) {
    Account account{.nodes = measured.nodes_created,
                    .elements = std::max(measured.nodes_created, measured.most_elements),
                    .raw = tree_allocations(measured),
                    .fixed = fixed_allocations()};
    // A raw count below the fixed one is a fault of the measurement, which the test says; here the
    // difference is not allowed to wrap around.
    account.adjusted = account.raw > account.fixed ? account.raw - account.fixed : 0;
    account.growth_bound = (kTreeVectors * growth_steps(account.elements, kDoubling)) +
                           (kLibraryVectors * growth_steps(account.elements, kLibraryGrowth)) +
                           kSortBuffers;
    account.literal = account.nodes >= kLargeTree;
    account.budget = account.literal ? account.nodes / kNodesPerAllocation : account.growth_bound;
    return account;
}

[[nodiscard]] double per_node(std::uint64_t allocations, std::uint64_t nodes) noexcept {
    return static_cast<double>(allocations) / static_cast<double>(nodes);
}

// How the budget was derived, for the report.
[[nodiscard]] std::string budget_rule(const Account& account) {
    if (account.literal) {
        return std::format("{} nodes / {} = {}", account.nodes, kNodesPerAllocation,
                           account.budget);
    }
    return std::format("{} x {} + {} x {} + {} = {} (n = {})", kTreeVectors,
                       growth_steps(account.elements, kDoubling), kLibraryVectors,
                       growth_steps(account.elements, kLibraryGrowth), kSortBuffers,
                       account.growth_bound, account.elements);
}

[[nodiscard]] bool unexplained_increase(const Account& account) noexcept {
    return account.adjusted > account.growth_bound;
}

void expect_within_budget(const Measurement& measured) {
    SCOPED_TRACE(measured.name);
    const Account account = account_of(measured);
    EXPECT_GE(account.raw, account.fixed)
        << std::format("raw {} is below the fixed overhead {}", account.raw, account.fixed);
    EXPECT_LE(account.adjusted, account.budget)
        << std::format("raw {} - fixed {} = adjusted {} for {} nodes ({:.5f} a node); budget {}",
                       account.raw, account.fixed, account.adjusted, account.nodes,
                       per_node(account.adjusted, account.nodes), budget_rule(account));
    EXPECT_FALSE(unexplained_increase(account));
}

TEST(StorageWorkloads, TheTreeAllocationsAreWithinTheBudgetOfTheirSize) {
    for (const Measurement& measured : measurements()) {
        expect_within_budget(measured);
    }
}

// The bytes that a parse keeps are no more than those of the layout of commit 1, which every
// build with a row in the baseline table recorded. A build without a row has nothing to compare.
TEST(StorageWorkloads, TheLiveBytesAreNoMoreThanTheBaselineOfCommit1) {
    const std::vector<Measurement>& all = measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        const std::optional<BaselineFigures> baseline = baseline_of(index);
        if (!baseline.has_value()) {
            GTEST_SKIP() << "no baseline row for the build " << kThisBuild;
        }
        SCOPED_TRACE(all.at(index).name);
        EXPECT_LE(all.at(index).live_bytes, baseline->live_bytes);
    }
}

void print_account(const Measurement& measured) {
    const Account account = account_of(measured);
    std::println("{:<22} {:>8} {:>8} {:>6} {:>9} {:>9.5f} {:>9.5f} {:>7}  {}", measured.name,
                 account.nodes, account.raw, account.fixed, account.adjusted,
                 per_node(account.raw, account.nodes), per_node(account.adjusted, account.nodes),
                 account.budget, budget_rule(account));
}

void print_bytes(const Measurement& measured, const BaselineFigures& baseline) {
    std::println("{:<22} {:>9} {:>9} {:>9} {:>12} {:>12} {:>10}", measured.name, measured.tokens,
                 measured.lex_allocations, measured.parse_allocations, measured.live_bytes,
                 baseline.live_bytes, baseline.tree_allocations);
}

// Prints the tables that the test log and the report of the step need: the accounting of the
// allocations of every workload, the live bytes next to the baseline of commit 1 (asserted by the
// test above), and the digests.
TEST(StorageWorkloads, ReportTheAllocationsAndTheLiveBytes) {
    std::println("build: {}; fixed overhead of a parse (an empty file): {} allocations", kThisBuild,
                 fixed_allocations());
    std::println("{:<22} {:>8} {:>8} {:>6} {:>9} {:>9} {:>9} {:>7}  {}", "workload", "nodes", "raw",
                 "fixed", "adjusted", "raw/node", "adj/node", "budget", "budget rule");
    const std::vector<Measurement>& all = measurements();
    for (const Measurement& measured : all) {
        print_account(measured);
    }
    for (const Measurement& measured : all) {
        const Account account = account_of(measured);
        if (account.raw < account.fixed) {
            std::println("RAW BELOW FIXED: {}: raw {} fixed {}", measured.name, account.raw,
                         account.fixed);
        }
        if (unexplained_increase(account)) {
            std::println("UNEXPLAINED INCREASE: {}: adjusted {} above the growth bound {}",
                         measured.name, account.adjusted, account.growth_bound);
        }
    }
    std::println("{:<22} {:>9} {:>9} {:>9} {:>12} {:>12} {:>10}", "workload", "tokens", "lex all",
                 "parse all", "live bytes", "base live", "base tree");
    for (std::size_t index = 0; index < all.size(); ++index) {
        print_bytes(all.at(index), baseline_of(index).value_or(BaselineFigures{}));
    }
    for (const Measurement& measured : all) {
        std::println("{:<22} items {:>6} diagnostics {} tree {:#018x} diagnostics {:#018x}",
                     measured.name, measured.items, measured.diagnostics, measured.tree_digest,
                     measured.diagnostics_digest);
    }
    SUCCEED();
}

}  // namespace
