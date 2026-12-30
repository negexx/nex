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
// The structural digest (nex_test::digest, syntax_check.hpp) walks a tree through the public
// accessors only and hashes every node's kind, span, ID and children in source order, and every
// list element, so it is the same for any storage that gives the same answers to those accessors.
#include "alloc_counter.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
#include "source_fixture.hpp"
#include "storage_workloads.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"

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
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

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

// ----- Suppressed diagnostics -----

// The allocations of one lex, or of one parse, of a text at a limit, with its result freed.
[[nodiscard]] std::uint64_t lex_allocations(std::string text, std::size_t limit) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex_test::AllocStats before = nex_test::alloc_stats();
    {
        const nex::LexResult lexed =
            nex::lex(fixture.map, fixture.id, nex::LexOptions{.max_diagnostics = limit}).value();
    }
    return nex_test::alloc_stats().allocations - before.allocations;
}

[[nodiscard]] std::uint64_t parse_allocations(std::string text, std::size_t limit) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex_test::AllocStats before = nex_test::alloc_stats();
    const nex::ParseResult parsed = nex::parse(fixture.map, fixture.id, limit).value();
    const std::uint64_t allocations = nex_test::alloc_stats().allocations - before.allocations;
    // After the count: the check allocates.
    nex_test::expect_valid_tree(fixture.map, fixture.id, parsed);
    return allocations;
}

constexpr std::size_t kFewErrors = 2000;
constexpr std::size_t kManyErrors = 20000;

// `$` and `;` are one byte and one token each, so the two lexes grow the token vector alike, and
// what `$` costs above `;` is the cost of the diagnostics. With a limit it is the same for 2,000
// and for 20,000 of them; without one it grows with each.
TEST(DiagnosticStorage, ASuppressedLexicalDiagnosticAllocatesNothing) {
    const auto cost = [](std::size_t count, std::size_t limit) {
        return lex_allocations(std::string(count, '$'), limit) -
               lex_allocations(std::string(count, ';'), limit);
    };
    EXPECT_EQ(cost(kFewErrors, 10), cost(kManyErrors, 10));
    EXPECT_GE(cost(kManyErrors, nex::kNoDiagnosticLimit),
              cost(kFewErrors, nex::kNoDiagnosticLimit) + (kManyErrors - kFewErrors));
}

// A syntax error in every item. With a limit, ten times the errors cost only the further growth of
// the tokens and of the tree, a few allocations for each container; without one, at least one for
// each message.
TEST(DiagnosticStorage, ASuppressedSyntaxDiagnosticAllocatesNothing) {
    constexpr std::uint64_t kGrowth = 128;
    const auto cost = [](std::size_t count, std::size_t limit) {
        return parse_allocations(
            nex_test::repeat_each(count, [](std::size_t) { return std::string{"const = 1\n"}; }),
            limit);
    };
    EXPECT_LT(cost(kManyErrors, 10), cost(kFewErrors, 10) + kGrowth);
    EXPECT_GE(cost(kManyErrors, nex::kNoDiagnosticLimit),
              cost(kFewErrors, nex::kNoDiagnosticLimit) + (kManyErrors - kFewErrors));
}

// With no limit, a long list is not copied to trim the room that growth left: the peak of a parse
// of nothing but `$` is that of its diagnostics and its tokens, one of each for each `$`, grown one
// at a time, which is what the lexer does. 200,000 is well past a growth of those vectors on both
// standard libraries, so that a second copy of the list would stand out.
TEST(DiagnosticStorage, ALongListIsNotHeldTwice) {
    constexpr std::size_t kErrors = 200'000;
    // What else a parse holds here: the tree of a file with no item, and a few small things.
    constexpr std::int64_t kSlack = 1'048'576;
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string(kErrors, '$'));
    nex_test::reset_peak();
    const std::int64_t before = nex_test::alloc_stats().live_bytes;
    const nex::ParseResult parsed =
        nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit).value();
    const std::int64_t parsing = nex_test::alloc_stats().peak_live_bytes - before;
    ASSERT_EQ(parsed.diagnostics.size(), kErrors);

    nex_test::reset_peak();
    const std::int64_t held = nex_test::alloc_stats().live_bytes;
    std::vector<nex::Diagnostic> diagnostics;
    std::vector<nex::Token> tokens;
    std::ranges::for_each(parsed.diagnostics, [&](const nex::Diagnostic& diagnostic) {
        tokens.push_back(nex::Token{});
        diagnostics.push_back(diagnostic);
    });
    const std::int64_t growing = nex_test::alloc_stats().peak_live_bytes - held;
    EXPECT_LT(parsing, growing + kSlack);
    // After both measurements: the check allocates.
    nex_test::expect_valid_tree(fixture.map, fixture.id, parsed);
}

// ----- The structural digest -----

// The digests are nex_test::digest and nex_test::diagnostics_digest (syntax_check.hpp): one
// implementation for this test and for the validators. The recorded values below pin its bytes.
[[nodiscard]] std::uint64_t digest_of_text(std::string text) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::move(text));
    const nex::ParseResult result = nex::parse(fixture.map, fixture.id).value();
    nex_test::expect_valid_tree(fixture.map, fixture.id, result);
    return nex_test::digest(result.tree);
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
    // The recovery regions that the parser entered, and the bytes that the diagnostics hold: the
    // vector's capacity of Diagnostic objects, and the heap bytes of their message, help and
    // related lists (a message that fits the string's own buffer holds none).
    std::uint64_t regions{};
    std::uint64_t diagnostic_bytes{};
};

// The heap bytes of a string: none while it fits the buffer that a string has in itself, else its
// capacity and the terminator. The string is taken, not a string_view, because the heap bytes are
// its capacity(), which std::string_view does not have.
[[nodiscard]] std::uint64_t heap_bytes_of(const std::string& text) {
    return text.capacity() > std::string{}.capacity() ? text.capacity() + 1 : 0;
}

// What the diagnostics of a parse keep: the vector of Diagnostic objects, and what each holds on
// the heap. The vector is taken, not a span, because its buffer's size is capacity(), which
// std::span does not have.
[[nodiscard]] std::uint64_t diagnostic_bytes_of(const std::vector<nex::Diagnostic>& diagnostics) {
    std::uint64_t bytes = std::uint64_t{diagnostics.capacity()} * sizeof(nex::Diagnostic);
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        bytes += heap_bytes_of(diagnostic.message);
        bytes += diagnostic.help.has_value() ? heap_bytes_of(*diagnostic.help) : 0U;
        bytes += std::uint64_t{diagnostic.related.capacity()} * sizeof(nex::RelatedLocation);
    }
    return bytes;
}

// The allocations that the parser, the tree and the diagnostics add to the lexer's own.
[[nodiscard]] std::uint64_t tree_allocations(const Measurement& measured) noexcept {
    return measured.parse_allocations - measured.lex_allocations;
}

[[nodiscard]] std::uint64_t most_elements_of(const nex::SyntaxTree& tree) {
    const nex::SyntaxTree::Mark mark = tree.mark();
    std::uint64_t most = std::max<std::uint64_t>(tree.items().size(), std::ranges::max(mark.lists));
    for (const std::uint32_t arena :
         {tree.decl_count(), tree.fn_count(), tree.struct_count(), tree.enum_count(),
          tree.interface_count(), tree.impl_count(), tree.member_count(), tree.sig_count(),
          tree.stmt_count(), tree.expr_count(), tree.type_count(), tree.pattern_count()}) {
        most = std::max<std::uint64_t>(most, arena);
    }
    return most;
}

[[nodiscard]] Measurement measure(const nex_test::Workload& workload) {
    const nex_test::Fixture fixture = nex_test::make_fixture(workload.text);
    Measurement measured{.name = workload.name};

    const nex_test::AllocStats before_lex = nex_test::alloc_stats();
    {
        const nex::LexResult lexed =
            nex::lex(fixture.map, fixture.id,
                     nex::LexOptions{.max_diagnostics = nex::kNoDiagnosticLimit})
                .value();
        measured.tokens = lexed.tokens.size();
    }
    measured.lex_allocations = nex_test::alloc_stats().allocations - before_lex.allocations;

    const nex_test::AllocStats before = nex_test::alloc_stats();
    std::expected<nex::ParseResult, nex::SourceError> parsed =
        nex::parse(fixture.map, fixture.id, nex::kNoDiagnosticLimit);
    const nex_test::AllocStats after = nex_test::alloc_stats();
    measured.parse_allocations = after.allocations - before.allocations;
    measured.live_bytes = after.live_bytes - before.live_bytes;

    const nex::ParseResult& result = parsed.value();
    measured.nodes_created = result.parse_stats.nodes_created;
    measured.nodes_in_tree = result.tree.node_count();
    measured.most_elements = most_elements_of(result.tree);
    measured.tree_digest = nex_test::digest(result.tree);
    measured.diagnostics_digest = nex_test::diagnostics_digest(result.diagnostics);
    measured.diagnostics = result.diagnostics.size();
    measured.items = result.tree.items().size();
    measured.regions = result.parse_stats.error_regions;
    measured.diagnostic_bytes = diagnostic_bytes_of(result.diagnostics);
    // After every measurement: the check allocates.
    nex_test::expect_valid_tree(fixture.map, fixture.id, result);
    return measured;
}

[[nodiscard]] std::vector<Measurement> measure_all(std::span<const nex_test::Workload> all) {
    std::vector<Measurement> measured;
    measured.reserve(all.size());
    for (const nex_test::Workload& workload : all) {
        measured.push_back(measure(workload));
    }
    return measured;
}

// Measured once, in the order of storage_workloads().
[[nodiscard]] const std::vector<Measurement>& measurements() {
    static const std::vector<Measurement> all = measure_all(nex_test::storage_workloads());
    return all;
}

// Measured once, in the order of declaration_workloads() (step 8): the statements, the patterns,
// the functions and the declarations, which the eight workloads of commit 1 do not have.
[[nodiscard]] const std::vector<Measurement>& declaration_measurements() {
    static const std::vector<Measurement> all = measure_all(nex_test::declaration_workloads());
    return all;
}

// The workload that recovery changes (slice 3 step 10b). Until step 10 the parser stopped at the
// first error, so the file of 5,000 errors was one error declaration and two nodes, and its rows in
// kExpected, kBaselines and the two recorded tables are those of that parse. With recovery it is
// 5,000 items, 5,000 diagnostics and 10,000 nodes created, which no row of commit 1 describes. The
// rows of this index are neither compared nor re-recorded (the commit-1 rows stay as they were),
// and a test below pins what the workload parses to now. What the plan's amendment (f) asks for,
// the allocations and bytes of a parse that goes on after an error, is measured by the recovery
// workloads of step 10c (RecoveryWorkloads, at the end), with rows of their own.
constexpr std::size_t kRevisitedWorkload = 7;

[[nodiscard]] bool is_revisited(std::size_t index) noexcept { return index == kRevisitedWorkload; }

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
    std::int64_t empty_live_bytes;
};

// The live bytes of a workload are compared net of a parse of an empty file, in the same build: the
// fixed cost of a parse (the tree's containers, their iterator-check blocks in a debug build of the
// MSVC library) is no part of what a workload keeps, and it changes with every kind of list that
// the tree gains. empty_live_bytes is that cost on the layout of commit 1, measured on commit
// 63474f3 in a throwaway worktree in each of the three builds. Adding a pool or a node field
// changes the fixed cost, which the subtraction takes out, and so changes no figure here.
// These are the rows of commit 1 (63474f3), restored at slice 3 step 6 after DeclNode had grown to
// 104 bytes. The seven workloads that commit 1 measured are unchanged; the eighth row is the
// nested-255-repeated figure measured on that layout. Both the allocation counts and the live bytes
// are the figures of commit 1, so TheNetLiveBytesAreNoMoreThanTheBaselineOfCommit1 compares against
// commit 1 itself. The msvc-stl build with iterator debugging on has 160 empty live bytes, and the
// two other builds have none.
constexpr std::array<Baseline, 3> kBaselines{{
    {.build = "msvc-stl, iterator debugging on",
     .tree_allocations = {78731, 78732, 133034, 78731, 88711, 2382, 123935, 62},
     .live_bytes = {2228267, 2388267, 3557874, 2228267, 3128356, 42681, 2341421, 560},
     .empty_live_bytes = 160},
    {.build = "msvc-stl, iterator debugging off",
     .tree_allocations = {10121, 10122, 25148, 10121, 20101, 558, 25549, 10},
     .live_bytes = {1713859, 1873859, 2706354, 1713859, 2613956, 29281, 1641925, 320},
     .empty_live_bytes = 0},
    {.build = "libstdc++",
     .tree_allocations = {10076, 10077, 25094, 10076, 20065, 540, 25511, 11},
     .live_bytes = {2257152, 2417152, 3790640, 2257152, 3038400, 24604, 1503312, 306},
     .empty_live_bytes = 0},
}};

// The baselines above depend on the size of the nodes: a larger node changes every figure. Step 8
// did not re-record them: it added rows of its own for new workloads (kDeclarationBaselines) and a
// table of the allocations of the eight workloads on the layout of step 8 (kRecordedAdjusted), and
// left every row of commit 1 as it was. A change to a size below changes the figures of the rows
// that depend on it, and the sizes and the rows are changed together.
// Step 8b-span (before step 9) gave every node and every payload the 8-byte LocalSpan, the two
// offsets, where a Span has 16 bytes: the tree holds the file once and SyntaxTree::span builds the
// Span. The sizes were DeclNode 52, StmtNode 52, ExprNode 48, TypeNode 36 and PatternNode 40, and
// are now the ones below. FnDecl is out of line, so that a declaration holds only an FnId, and a
// catch handler that is a block is a BlockExpr, not a variant of an expression and a statement. No
// baseline workload of commit 1 has a statement or a pattern, so only the nodes of types and
// declarations move its live bytes, and they only go down (the net check is a no-more-than).
static_assert(sizeof(nex::LocalSpan) == 8);
static_assert(sizeof(nex::DeclNode) == 36);
static_assert(sizeof(nex::StmtNode) == 36);
static_assert(sizeof(nex::ExprNode) == 36);
static_assert(sizeof(nex::TypeNode) == 28);
static_assert(sizeof(nex::PatternNode) == 32);
// The nodes that live out of line, in arenas of their own, so that DeclNode stays small (step 6 for
// the function, step 8 for the others). The rows of the declaration workloads below depend on
// them: change them with the recorded rows.
static_assert(sizeof(nex::FnDecl) == 68);
static_assert(sizeof(nex::FnSignature) == 56);
static_assert(sizeof(nex::StructDecl) == 36);
static_assert(sizeof(nex::EnumDecl) == 44);
static_assert(sizeof(nex::InterfaceDecl) == 20);
static_assert(sizeof(nex::ImplDecl) == 20);
static_assert(sizeof(nex::MemberNode) == 44);
static_assert(sizeof(nex::SigNode) == 68);
static_assert(sizeof(nex::Field) == 24);
static_assert(sizeof(nex::MethodDecl) == 8);
static_assert(sizeof(nex::MethodSig) == 60);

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
    std::int64_t empty_live_bytes{};
};

// The baseline of one workload on this build, or nothing when this build has no row.
[[nodiscard]] std::optional<BaselineFigures> baseline_of(std::size_t workload) {
    const auto row = std::ranges::find(kBaselines, kThisBuild, &Baseline::build);
    if (row == kBaselines.end()) {
        return std::nullopt;
    }
    return BaselineFigures{.tree_allocations = row->tree_allocations.at(workload),
                           .live_bytes = row->live_bytes.at(workload),
                           .empty_live_bytes = row->empty_live_bytes};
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
        if (!is_revisited(index)) {
            expect_expected(all.at(index), kExpected.at(index));
        }
    }
}

TEST(StorageWorkloads, TheErrorInEveryItemWorkloadParsesWithRecoveryToAnErrorForEveryItem) {
    const Measurement& measured = measurements().at(kRevisitedWorkload);
    EXPECT_EQ(measured.name, kExpected.at(kRevisitedWorkload).name);
    // `type T = [u8; ]` five thousand times: each is an error declaration with one diagnostic, and
    // the type u8 and the error declaration are the two nodes that each one created.
    EXPECT_EQ(measured.items, 5000U);
    EXPECT_EQ(measured.diagnostics, 5000U);
    EXPECT_EQ(measured.nodes_created, 10000U);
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
//   - the tree's: the arenas (kArenas), the items, and one pool for each kind of list (the size of
//     SyntaxTree::Pools, so a new kind of list raises the bound by its own term). The tree
//     doubles each when it is full (make_room), so a container that ends with n elements has made
//     at most 1 + ceil(log2(n + 1)) allocations;
//   - the parser's, which grow by the library's factor (1.5 in the MSVC library and 2 in
//     libstdc++, so the bound uses 1.5): the scratch stacks (kScratchStacks), the parser's
//     diagnostics and the merged diagnostics, that is at most 1 + ceil(log1.5(n + 1)) each;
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
// The arenas of nodes: declarations, functions, structs, enums, interfaces, impls, members,
// signatures, statements, expressions, types and patterns. It was 5 until step 8; the workloads of
// commit 1 use none of the others, and a larger count only loosens the growth bound of a small
// tree.
constexpr std::uint64_t kArenas = 12;
constexpr std::uint64_t kItemVectors = 1;
constexpr std::uint64_t kTreeVectors =
    kArenas + kItemVectors + std::tuple_size_v<nex::SyntaxTree::Pools>;
// The parser keeps one scratch stack for each element type of a list, and each kind of list has
// one, so no more stacks than there are kinds of list in the tree's pools. Adding a kind of list
// raises this bound by itself. (Two kinds with the same element type share a stack, and the bound
// is then one too many, which is a valid upper bound.) One stack has no pool: scratch_ifs_ holds
// the parts of a chain of else if while it is read, and nothing of it reaches the tree. A scratch
// stack added without a pool is counted here by hand.
constexpr std::uint64_t kScratchStacksWithoutPool = 1;
constexpr std::uint64_t kScratchStacks =
    std::tuple_size_v<nex::SyntaxTree::Pools> + kScratchStacksWithoutPool;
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
    const std::vector<Measurement>& all = measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        if (!is_revisited(index)) {
            expect_within_budget(all.at(index));
        }
    }
}

// The growth bound above is an upper bound over every container that a parse can grow, with the
// full count of the arenas and pools of the tree, so for a small tree it is far above what the
// parse does (about 600 for the 256-node deep type, which makes 31): a layout that allocated once
// for each node would still pass it. The adjusted allocations of the eight workloads on the layout
// of step 8 are therefore recorded per build, and no workload may make more. The fixed overhead of
// a parse of an empty file is subtracted first, as everywhere above, so the rows hold what each
// workload itself costs: the fixed overhead was 149 allocations on msvc-stl with iterator debugging
// on, and none on the two other builds, when the rows were recorded. A change of layout that makes
// a workload allocate less lowers its row.
struct RecordedAdjusted {
    std::string_view build;
    std::array<std::uint64_t, 8> adjusted;
};

constexpr std::array<RecordedAdjusted, 3> kRecordedAdjusted{{
    {.build = "msvc-stl, iterator debugging on", .adjusted = {61, 62, 91, 61, 65, 31, 61, 17}},
    {.build = "msvc-stl, iterator debugging off", .adjusted = {61, 62, 91, 61, 65, 31, 61, 8}},
    {.build = "libstdc++", .adjusted = {61, 62, 91, 61, 65, 31, 61, 9}},
}};

TEST(StorageWorkloads, TheAdjustedAllocationsAreNoMoreThanTheRecordedOnes) {
    const auto row = std::ranges::find(kRecordedAdjusted, kThisBuild, &RecordedAdjusted::build);
    if (row == kRecordedAdjusted.end()) {
        GTEST_SKIP() << "no row for the build " << kThisBuild;
    }
    const std::vector<Measurement>& all = measurements();
    ASSERT_EQ(all.size(), row->adjusted.size());
    for (std::size_t index = 0; index < all.size(); ++index) {
        SCOPED_TRACE(all.at(index).name);
        if (!is_revisited(index)) {
            EXPECT_LE(account_of(all.at(index)).adjusted, row->adjusted.at(index));
        }
    }
}

// The live bytes of a parse of an empty file in this build, measured once.
[[nodiscard]] std::int64_t empty_live_bytes() {
    static const std::int64_t bytes = measure({.name = "empty", .text = ""}).live_bytes;
    return bytes;
}

// The bytes that a parse keeps, net of the fixed cost of a parse (an empty file, in the same
// build), are no more than those of the layout of commit 1 net of its own fixed cost, which every
// build with a row in the baseline table recorded. A build without a row has nothing to compare.
TEST(StorageWorkloads, TheNetLiveBytesAreNoMoreThanTheBaselineOfCommit1) {
    const std::vector<Measurement>& all = measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        const std::optional<BaselineFigures> baseline = baseline_of(index);
        if (!baseline.has_value()) {
            GTEST_SKIP() << "no baseline row for the build " << kThisBuild;
        }
        SCOPED_TRACE(all.at(index).name);
        if (!is_revisited(index)) {
            EXPECT_LE(all.at(index).live_bytes - empty_live_bytes(),
                      baseline->live_bytes - baseline->empty_live_bytes);
        }
    }
}

// The net live bytes of the eight workloads of commit 1 on the layout of step 8b-span, per build.
// TheNetLiveBytesAreNoMoreThanTheBaselineOfCommit1 above is the lasting guarantee, but the layout
// of commit 1 is 12% to 25% above what the tree keeps now, so a regression that stayed under it (a
// list that stores a full 16-byte Span again, say) would pass it. These rows are what this layout
// keeps, net of the fixed cost of a parse in the same build (empty_live_bytes), measured on the
// commit that recorded them. A row may be lowered when the layout keeps less, and never raised: a
// row that has to go up means that the layout keeps more than it did, which is a decision to take
// and to record, and the commit-1 guarantee above is the limit of it.
struct RecordedNetLiveBytes {
    std::string_view build;
    std::array<std::int64_t, 8> net_live_bytes;
};

constexpr std::array<RecordedNetLiveBytes, 3> kRecordedNetLiveBytes{{
    {.build = "msvc-stl, iterator debugging on",
     .net_live_bytes = {1245372, 1376444, 2015514, 1245372, 1900732, 10327, 658061, 332}},
    {.build = "msvc-stl, iterator debugging off",
     .net_live_bytes = {1245340, 1376412, 2015466, 1245340, 1900700, 10319, 658037, 268}},
    {.build = "libstdc++",
     .net_live_bytes = {1245184, 1376256, 2015232, 1245184, 1900544, 10280, 657920, 254}},
}};

TEST(StorageWorkloads, TheNetLiveBytesAreNoMoreThanTheRecordedOnes) {
    const auto row =
        std::ranges::find(kRecordedNetLiveBytes, kThisBuild, &RecordedNetLiveBytes::build);
    if (row == kRecordedNetLiveBytes.end()) {
        GTEST_SKIP() << "no row for the build " << kThisBuild;
    }
    const std::vector<Measurement>& all = measurements();
    ASSERT_EQ(all.size(), row->net_live_bytes.size());
    for (std::size_t index = 0; index < all.size(); ++index) {
        SCOPED_TRACE(all.at(index).name);
        if (!is_revisited(index)) {
            EXPECT_LE(all.at(index).live_bytes - empty_live_bytes(), row->net_live_bytes.at(index));
        }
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
    std::println("live bytes of a parse of an empty file: {}", empty_live_bytes());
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

// ----- The workloads of step 8: statements, patterns, functions and declarations -----
//
// The seven workloads of declaration_workloads() have rows of their own, recorded at step 8 on the
// layout of that step. They are no baseline of commit 1 (the eight above are, and are untouched):
// they pin what this layout costs, so that a later change of storage is compared against them. The
// structure (the digests and the node counts) is pinned in the same way as the first eight.
constexpr std::size_t kDeclarationWorkloads = 7;

constexpr std::array<Expected, kDeclarationWorkloads> kDeclarationExpected{{
    {.name = "statements",
     .tree_digest = 0xb6a8644c65e72e12ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 1,
     .diagnostics = 0,
     .nodes_created = 30003},
    {.name = "patterns",
     .tree_digest = 0x77f14e9bd26c0d58ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 130000},
    {.name = "functions",
     .tree_digest = 0xefd0d9e509303f8bULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 80000},
    {.name = "structs",
     .tree_digest = 0xb5a6e376c288cfe1ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 110000},
    {.name = "enums",
     .tree_digest = 0xf122e840cd44bed3ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 50000},
    {.name = "impls",
     .tree_digest = 0x84a0394c8a649ea0ULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 90000},
    {.name = "mixed",
     .tree_digest = 0xc41c2023330c6efdULL,
     .diagnostics_digest = 0xa8c7f832281a39c5ULL,
     .items = 10000,
     .diagnostics = 0,
     .nodes_created = 54000},
}};

struct DeclarationBaseline {
    std::string_view build;
    std::array<std::uint64_t, kDeclarationWorkloads> tree_allocations;
    std::array<std::int64_t, kDeclarationWorkloads> live_bytes;
    std::int64_t empty_live_bytes;
};

// The live bytes were re-recorded in step 8b-span (before step 9), in the same commit as the sizes
// above: the nodes and the payloads hold an 8-byte LocalSpan where they held a 16-byte Span, which
// takes 16% to 25% off every workload in each of the three builds. The allocation counts were not
// touched: they are the ones of step 8, and the digests above are unchanged.
// The live bytes of the enums workload grew by 65,536 with ADR 0039: an EnumDecl holds its list of
// methods and went from 40 to 44 bytes, in an arena of 16,384.
constexpr std::array<DeclarationBaseline, 3> kDeclarationBaselines{{
    {.build = "msvc-stl, iterator debugging on",
     .tree_allocations = {249, 311, 278, 295, 263, 305, 432},
     .live_bytes = {2006998, 8192998, 5571464, 6030263, 3539801, 6685670, 3237355},
     .empty_live_bytes = 528},
    {.build = "msvc-stl, iterator debugging off",
     .tree_allocations = {100, 162, 129, 146, 114, 156, 283},
     .live_bytes = {2006422, 8192390, 5570872, 6029663, 3539217, 6685062, 3236659},
     .empty_live_bytes = 0},
    {.build = "libstdc++",
     .tree_allocations = {91, 162, 129, 146, 114, 156, 283},
     .live_bytes = {2006188, 8192000, 5570560, 6029312, 3538944, 6684672, 3235840},
     .empty_live_bytes = 0},
}};

[[nodiscard]] std::optional<BaselineFigures> declaration_baseline_of(std::size_t workload) {
    const auto row =
        std::ranges::find(kDeclarationBaselines, kThisBuild, &DeclarationBaseline::build);
    if (row == kDeclarationBaselines.end()) {
        return std::nullopt;
    }
    return BaselineFigures{.tree_allocations = row->tree_allocations.at(workload),
                           .live_bytes = row->live_bytes.at(workload),
                           .empty_live_bytes = row->empty_live_bytes};
}

TEST(DeclarationWorkloads, EveryWorkloadParsesToItsRecordedStructure) {
    const std::vector<Measurement>& all = declaration_measurements();
    ASSERT_EQ(all.size(), kDeclarationExpected.size());
    for (std::size_t index = 0; index < all.size(); ++index) {
        expect_expected(all.at(index), kDeclarationExpected.at(index));
    }
}

// Each workload has at least 10,000 nodes, so the literal rule applies to it: at most 0.01
// allocation a node after the fixed overhead of a parse.
TEST(DeclarationWorkloads, EveryWorkloadHasTheNodesOfTheLiteralRule) {
    for (const Measurement& measured : declaration_measurements()) {
        SCOPED_TRACE(measured.name);
        EXPECT_GE(measured.nodes_created, kLargeTree);
    }
}

TEST(DeclarationWorkloads, TheTreeAllocationsAreWithinTheBudgetOfTheirSize) {
    for (const Measurement& measured : declaration_measurements()) {
        expect_within_budget(measured);
    }
}

// The tree allocations of a workload, raw, are no more than the ones recorded for this build; a
// build with no row is only reported.
TEST(DeclarationWorkloads, TheTreeAllocationsAreNoMoreThanTheRecordedOnes) {
    const std::vector<Measurement>& all = declaration_measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        const std::optional<BaselineFigures> baseline = declaration_baseline_of(index);
        if (!baseline.has_value()) {
            GTEST_SKIP() << "no row for the build " << kThisBuild;
        }
        SCOPED_TRACE(all.at(index).name);
        EXPECT_LE(tree_allocations(all.at(index)), baseline->tree_allocations);
    }
}

// The bytes that a parse keeps, net of the fixed cost of a parse, are no more than the recorded
// ones net of theirs.
TEST(DeclarationWorkloads, TheNetLiveBytesAreNoMoreThanTheRecordedOnes) {
    const std::vector<Measurement>& all = declaration_measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        const std::optional<BaselineFigures> baseline = declaration_baseline_of(index);
        if (!baseline.has_value()) {
            GTEST_SKIP() << "no row for the build " << kThisBuild;
        }
        SCOPED_TRACE(all.at(index).name);
        EXPECT_LE(all.at(index).live_bytes - empty_live_bytes(),
                  baseline->live_bytes - baseline->empty_live_bytes);
    }
}

// Prints the accounting, the bytes a node and the digests, for the report of the step and for the
// recording of the rows above.
TEST(DeclarationWorkloads, ReportTheAllocationsAndTheLiveBytes) {
    std::println("build: {}; fixed overhead of a parse (an empty file): {} allocations", kThisBuild,
                 fixed_allocations());
    std::println("{:<22} {:>8} {:>8} {:>6} {:>9} {:>9} {:>9} {:>7}  {}", "workload", "nodes", "raw",
                 "fixed", "adjusted", "raw/node", "adj/node", "budget", "budget rule");
    const std::vector<Measurement>& all = declaration_measurements();
    for (const Measurement& measured : all) {
        print_account(measured);
    }
    std::println("live bytes of a parse of an empty file: {}", empty_live_bytes());
    std::println("{:<22} {:>8} {:>12} {:>12} {:>10}", "workload", "nodes", "live bytes",
                 "net bytes", "net/node");
    for (const Measurement& measured : all) {
        const std::int64_t net = measured.live_bytes - empty_live_bytes();
        std::println("{:<22} {:>8} {:>12} {:>12} {:>10.2f}", measured.name, measured.nodes_created,
                     measured.live_bytes, net,
                     static_cast<double>(net) / static_cast<double>(measured.nodes_created));
    }
    for (const Measurement& measured : all) {
        std::println(
            "{:<22} items {:>6} diagnostics {} nodes {} tree {:#018x} diagnostics {:#018x}",
            measured.name, measured.items, measured.diagnostics, measured.nodes_created,
            measured.tree_digest, measured.diagnostics_digest);
    }
    std::println("tree allocations (raw) and live bytes, as the rows record them:");
    for (const Measurement& measured : all) {
        std::println("{:<22} {} {}", measured.name, tree_allocations(measured),
                     measured.live_bytes);
    }
    SUCCEED();
}

// ----- The workloads of recovery (step 10c) -----
//
// The error-in-every-item workload of commit 1 is no longer comparable with its row (it made two
// nodes then, and makes 10,000 now), and the amended pass rule (f) asks for its replacement: the
// allocations and the bytes of a parse that goes on after an error. The five workloads of
// recovery_workloads() have rows of their own, recorded at step 10c on the layout of that step:
//   - the exact structure (regions, diagnostics, items, nodes created, digests);
//   - per build, the adjusted allocations (raw less the fixed cost of a parse of an empty file, as
//     in the accounting above; the iterator checks of the MSVC library with iterator debugging on
//     add their blocks to the raw count, and so have a row of their own) and the net live bytes
//     (live bytes less those of a parse of an empty file). A count or a size may be at most the row
//     plus kCeilingSlackPercent percent: a row is a ceiling, and one that has to go up is a
//     decision to take and to record, as for the rows above;
//   - per region, for the four workloads of 5,000 regions: allocations, net live bytes and bytes
//     of diagnostics (the Diagnostic objects and their message strings) for one region and one
//     diagnostic, with one bound that holds for every build. They are the figures that the
//     decision on bounded memory for an error-dense file (D6) takes, and are reported by
//     ReportTheRecoveryWorkloads, with the extrapolation to a million regions.
// What is allocated is what the tree and the diagnostics keep, plus the allocations that the parse
// makes and frees again (the parser's own diagnostics, the message of each diagnostic, a
// rolled-back region's lists), which only the allocation counts show, not the live bytes.
constexpr std::size_t kRecoveryWorkloads = 5;
// The workloads whose figures are per region: the first four, each with 5,000 regions.
constexpr std::size_t kRegionWorkloads = 4;
constexpr std::uint64_t kCeilingSlackPercent = 5;

[[nodiscard]] const std::vector<Measurement>& recovery_measurements() {
    static const std::vector<Measurement> all = measure_all(nex_test::recovery_workloads());
    return all;
}

struct RecoveryExpected {
    Expected structure;
    std::uint64_t regions{};
};

constexpr std::array<RecoveryExpected, kRecoveryWorkloads> kRecoveryExpected{{
    {.structure = {.name = "error-in-every-item",
                   .tree_digest = 0x7e63c588924da20dULL,
                   .diagnostics_digest = 0x4ddb9d2cde47408cULL,
                   .items = 5000,
                   .diagnostics = 5000,
                   .nodes_created = 10000},
     .regions = 5000},
    {.structure = {.name = "error-in-every-statement",
                   .tree_digest = 0xba7cdd0b05965f33ULL,
                   .diagnostics_digest = 0xc2e529bb219702ccULL,
                   .items = 1,
                   .diagnostics = 5000,
                   .nodes_created = 5003},
     .regions = 5000},
    {.structure = {.name = "error-in-every-member",
                   .tree_digest = 0xd33a9cb799560062ULL,
                   .diagnostics_digest = 0xf7444efb91a7b690ULL,
                   .items = 5000,
                   .diagnostics = 5000,
                   .nodes_created = 15000},
     .regions = 5000},
    {.structure = {.name = "unclosed-bracket-in-every-item",
                   .tree_digest = 0xfad13037bfe0c4adULL,
                   .diagnostics_digest = 0x13938244e8269263ULL,
                   .items = 10000,
                   .diagnostics = 5000,
                   .nodes_created = 20000},
     .regions = 5000},
    {.structure = {.name = "nested-failure",
                   .tree_digest = 0x788e7a8571692fb1ULL,
                   .diagnostics_digest = 0xbef7355cc1060118ULL,
                   .items = 1,
                   .diagnostics = 64,
                   .nodes_created = 12195},
     .regions = 64},
}};

// The figures of one build. A raw count differs by build because the MSVC library with iterator
// debugging on gives each container a proxy block that it allocates again for every copy or move:
// about 17 more allocations for each region (18.27 against 1.01), which are no allocation of the
// tree or the parser. The other two builds make one allocation for each region, the message of its
// diagnostic (a message longer than the string's own buffer). So the per-region figure has a row
// for each build, in hundredths of an allocation, with about 5% above what was measured.
struct RecoveryRow {
    std::string_view build;
    std::array<std::uint64_t, kRecoveryWorkloads> adjusted;
    std::array<std::int64_t, kRecoveryWorkloads> net_live_bytes;
    std::uint64_t allocations_per_region_hundredths;
};

constexpr std::array<RecoveryRow, 3> kRecoveryRows{{
    {.build = "msvc-stl, iterator debugging on",
     .adjusted = {91335, 91343, 91337, 91362, 1252},
     .net_live_bytes = {1607857, 1515161, 1527901, 2787563, 745670},
     .allocations_per_region_hundredths = 1918},
    {.build = "msvc-stl, iterator debugging off",
     .adjusted = {5056, 5064, 5058, 5083, 171},
     .net_live_bytes = {1287833, 1195137, 1207877, 2467523, 741526},
     .allocations_per_region_hundredths = 107},
    {.build = "libstdc++",
     .adjusted = {5048, 5048, 5050, 5075, 154},
     .net_live_bytes = {1217716, 1190020, 1202760, 2407328, 740652},
     .allocations_per_region_hundredths = 107},
}};

// The bounds per region and per diagnostic, for the four workloads of 5,000 regions, the same in
// every build: the largest figure measured (557.5 live bytes for a region of the workload that
// also keeps the good function after it, 224 bytes for a diagnostic with iterator debugging on)
// and about 10% above it.
constexpr std::int64_t kMostLiveBytesPerRegion = 620;
constexpr std::uint64_t kMostDiagnosticBytes = 250;

[[nodiscard]] constexpr std::uint64_t with_slack(std::uint64_t ceiling) noexcept {
    return ceiling + (ceiling * kCeilingSlackPercent / 100);
}

[[nodiscard]] constexpr std::int64_t with_slack(std::int64_t ceiling) noexcept {
    return ceiling + (ceiling * static_cast<std::int64_t>(kCeilingSlackPercent) / 100);
}

TEST(RecoveryWorkloads, EveryWorkloadParsesToItsRecordedStructure) {
    const std::vector<Measurement>& all = recovery_measurements();
    ASSERT_EQ(all.size(), kRecoveryExpected.size());
    for (std::size_t index = 0; index < all.size(); ++index) {
        expect_expected(all.at(index), kRecoveryExpected.at(index).structure);
        EXPECT_EQ(all.at(index).regions, kRecoveryExpected.at(index).regions) << all.at(index).name;
    }
}

// The first workload is the one of commit 1 at index 7: the line `type T = [u8; ]` 5,000 times. The
// text is pinned here literally (made by a loop of its own, not by the builder of the workloads),
// so that a change of the builder fails, and the workload parses to the structure recorded for it.
TEST(RecoveryWorkloads, TheFirstWorkloadIsTheErrorInEveryItemWorkloadOfCommit1) {
    constexpr std::string_view kLine = "type T = [u8; ]\n";
    constexpr std::size_t kRepeats = 5000;
    std::string literal;
    for (std::size_t index = 0; index < kRepeats; ++index) {
        literal += kLine;
    }
    EXPECT_EQ(nex_test::recovery_workloads().front().text, literal);
    EXPECT_EQ(nex_test::storage_workloads().at(kRevisitedWorkload).text, literal);
    EXPECT_EQ(nex_test::recovery_workloads().front().name, "error-in-every-item");
    EXPECT_EQ(nex_test::storage_workloads().at(kRevisitedWorkload).name, "error-in-every-item");
    const Measurement& first = recovery_measurements().front();
    EXPECT_EQ(first.tree_digest, kRecoveryExpected.front().structure.tree_digest);
    EXPECT_EQ(first.diagnostics_digest, kRecoveryExpected.front().structure.diagnostics_digest);
}

TEST(RecoveryWorkloads, TheAdjustedAllocationsAreWithinTheRecordedCeilings) {
    const auto row = std::ranges::find(kRecoveryRows, kThisBuild, &RecoveryRow::build);
    if (row == kRecoveryRows.end()) {
        GTEST_SKIP() << "no row for the build " << kThisBuild;
    }
    const std::vector<Measurement>& all = recovery_measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        SCOPED_TRACE(all.at(index).name);
        EXPECT_LE(account_of(all.at(index)).adjusted, with_slack(row->adjusted.at(index)));
    }
}

TEST(RecoveryWorkloads, TheNetLiveBytesAreWithinTheRecordedCeilings) {
    const auto row = std::ranges::find(kRecoveryRows, kThisBuild, &RecoveryRow::build);
    if (row == kRecoveryRows.end()) {
        GTEST_SKIP() << "no row for the build " << kThisBuild;
    }
    const std::vector<Measurement>& all = recovery_measurements();
    for (std::size_t index = 0; index < all.size(); ++index) {
        SCOPED_TRACE(all.at(index).name);
        EXPECT_LE(all.at(index).live_bytes - empty_live_bytes(),
                  with_slack(row->net_live_bytes.at(index)));
    }
}

// One region costs at most so many allocations (the row of the build) and live bytes, and one
// diagnostic so many bytes of its own (the Diagnostic object and its message): the figures that
// the memory of an error-dense file is made of, per region, for a file of about 5,000 regions. The
// figure per region is not the same whatever the size: the lists of the tree and of the diagnostics
// are vectors, whose capacity grows by steps, so the bytes of a region depend on how full the last
// step is (the bound is above the worst of the four workloads).
TEST(RecoveryWorkloads, OneRegionAndOneDiagnosticCostAtMostTheRecordedFigures) {
    const std::vector<Measurement>& all = recovery_measurements();
    const auto row = std::ranges::find(kRecoveryRows, kThisBuild, &RecoveryRow::build);
    for (std::size_t index = 0; index < kRegionWorkloads; ++index) {
        const Measurement& measured = all.at(index);
        SCOPED_TRACE(measured.name);
        EXPECT_LE((measured.live_bytes - empty_live_bytes()),
                  kMostLiveBytesPerRegion * static_cast<std::int64_t>(measured.regions));
        EXPECT_LE(measured.diagnostic_bytes, kMostDiagnosticBytes * measured.diagnostics);
        if (row != kRecoveryRows.end()) {
            EXPECT_LE(account_of(measured).adjusted * 100,
                      row->allocations_per_region_hundredths * measured.regions);
        }
    }
    if (row == kRecoveryRows.end()) {
        GTEST_SKIP() << "the sizes were checked; no row of allocations for the build "
                     << kThisBuild;
    }
}

void print_recovery_row(const Measurement& measured) {
    const Account account = account_of(measured);
    const std::int64_t net = measured.live_bytes - empty_live_bytes();
    const auto regions = static_cast<double>(measured.regions);
    const double per_region_allocations = static_cast<double>(account.adjusted) / regions;
    const double per_region_bytes = static_cast<double>(net) / regions;
    const double per_diagnostic =
        static_cast<double>(measured.diagnostic_bytes) /
        static_cast<double>(std::max<std::size_t>(measured.diagnostics, 1));
    // A million regions of per_region_bytes each, in megabytes of a million bytes: the same number.
    const double megabytes_per_million_regions = per_region_bytes;
    std::println("{:<32} {:>7} {:>7} {:>8} {:>9} {:>8} {:>10} {:>9.2f} {:>10} {:>9.1f} {:>9.1f} "
                 "{:>9.1f}",
                 measured.name, measured.regions, measured.diagnostics, measured.nodes_created,
                 account.raw, account.adjusted, net, per_region_allocations, measured.live_bytes,
                 per_region_bytes, per_diagnostic, megabytes_per_million_regions);
}

// Prints the table of the report: per workload the regions, the diagnostics, the allocations (raw
// and adjusted), the net live bytes, the figures per region, the bytes that the diagnostics hold
// for each diagnostic, and the extrapolation to a million regions (a file of a million error lines
// at the same cost per region: the bytes for a region are the megabytes of 10^6 bytes for 10^6).
TEST(RecoveryWorkloads, ReportTheRecoveryWorkloads) {
    std::println(
        "build: {}; fixed overhead of a parse (an empty file): {} allocations and {} bytes",
        kThisBuild, fixed_allocations(), empty_live_bytes());
    std::println("{:<32} {:>7} {:>7} {:>8} {:>9} {:>8} {:>10} {:>9} {:>10} {:>9} {:>9} {:>9}",
                 "workload", "regions", "diag", "nodes", "raw", "adjusted", "net bytes",
                 "alloc/reg", "live bytes", "bytes/reg", "bytes/dg", "MB per 1M");
    for (const Measurement& measured : recovery_measurements()) {
        print_recovery_row(measured);
    }
    for (const Measurement& measured : recovery_measurements()) {
        std::println(
            "{:<32} items {:>6} diagnostics {} nodes {} tree {:#018x} diagnostics {:#018x}",
            measured.name, measured.items, measured.diagnostics, measured.nodes_created,
            measured.tree_digest, measured.diagnostics_digest);
    }
    std::println("adjusted allocations and net live bytes, as the rows record them:");
    for (const Measurement& measured : recovery_measurements()) {
        std::println("{:<32} {} {}", measured.name, account_of(measured).adjusted,
                     measured.live_bytes - empty_live_bytes());
    }
    SUCCEED();
}

}  // namespace
