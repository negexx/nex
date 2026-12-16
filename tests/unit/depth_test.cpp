// The depth limit, site by site and mixed (slice 3, step 11).
//
// One counter is shared by every recursive path of the parser (parser_depth.hpp), and a guard is
// taken where a level of nesting opens. The limit is 256 live guards: the 257th reports one NX0104
// at its first token, the item or the statement that holds it is one error node, and the parse goes
// on with what follows. The leaf of a nest is a level, as the code says it: a type name and a
// wildcard pattern take a guard of their own, and the name inside an expression is covered by the
// guard of the expression, so a nest of N levels has N live guards at its deepest point and the
// generators here count exactly that (the peak of the Nest).
//
// 1. Each DepthSite has one generator, and a static_assert ties the table to kDepthSites: a site
//    that is added without a generator stops this file from compiling. The generators write the
//    site alone; a test pins that the 257th guard of each is a guard of its own site.
// 2. Mixed nests: seeded random walks over the constructs that may hold one another (the frame
//    table of depth_nests.hpp), at 255, 256, 257 and 100,000 levels, with the coverage of every
//    site and of every pair of sites that the grammar lets sit one directly in the other.
// 3. The tree walkers (the validators, the digest and the dump) run on every tree of the limit; the
//    dump only up to kFullDumpNodeLimit nodes. A chain of 100,000 terms and a list of 100,000
//    elements are loops of the parser and take no guard: they parse through the iterative walkers.
//
// The builders are iterative and so is every check. The 100,000-level tests are slow, as in the
// other depth tests.
#include "depth_nests.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using nex_test::Context;
using nex_test::Frame;
using nex_test::Nest;
using nex_test::parse_checked;
using nex_test::Parsed;
using nex_test::Root;

constexpr std::size_t kLimit = nex_test::kNestLimit;

// ----- One generator for each site -----

// A nest of the site alone, and the item that it is.
struct SiteGenerator {
    nex::DepthSite site;
    std::string_view name;
    Root root;
    Nest (*build)(std::size_t levels);
};

// `type T = [[[... u8; 1]; 1]; 1]`: each array type is a level and so is the element name.
[[nodiscard]] Nest type_nest(std::size_t levels) {
    constexpr std::array<nex_test::Write, 1> kWrites{nex_test::array_type};
    Nest nest = nex_test::start_nest(Root::type_alias);
    nex_test::fill(nest, Context::type, kWrites, levels);
    return nex_test::end_nest(std::move(nest), Context::type);
}

// `const c = (a[[f(S { x: (... a ...) })]])`: the five wrappers in turn, the constant's own
// expression the first level.
[[nodiscard]] Nest expression_nest(std::size_t levels) {
    constexpr std::array<nex_test::Write, 5> kWrites{
        nex_test::paren, nex_test::array_literal, nex_test::call_argument,
        nex_test::subscript_bound, nex_test::struct_field};
    Nest nest = nex_test::start_nest(Root::constant);
    nex_test::fill(nest, Context::expression, kWrites, levels);
    return nex_test::end_nest(std::move(nest), Context::expression);
}

// `const c = !!!...!a`: the constant's expression, then one level for each operator.
[[nodiscard]] Nest prefix_nest(std::size_t levels) {
    constexpr std::array<nex_test::Write, 1> kWrites{nex_test::prefix_operator};
    Nest nest = nex_test::start_nest(Root::constant);
    nex_test::fill(nest, Context::expression, kWrites, levels);
    return nex_test::end_nest(std::move(nest), Context::expression);
}

// `fn f() { { { ... } } }`: the body is the first block.
[[nodiscard]] Nest block_nest(std::size_t levels) {
    constexpr std::array<nex_test::Write, 1> kWrites{nex_test::block_statement};
    Nest nest = nex_test::start_nest(Root::function);
    nex_test::fill(nest, Context::statement, kWrites, levels);
    return nex_test::end_nest(std::move(nest), Context::statement);
}

// `const c = match a { .b(.b(... _)) => 1 }`: the constant's expression is the first level, the
// match and its head add none that stays, and each case pattern and the wildcard are one each. A
// pattern holds only patterns, so no other site can be inside it.
[[nodiscard]] Nest pattern_nest(std::size_t levels) {
    constexpr std::array<nex_test::Write, 1> kWrites{nex_test::case_pattern};
    Nest nest = nex_test::start_nest(Root::constant);
    nex_test::match_patterns(nest);
    nex_test::fill(nest, Context::pattern, kWrites, levels);
    return nex_test::end_nest(std::move(nest), Context::pattern);
}

constexpr std::array kGenerators{
    SiteGenerator{
        .site = nex::DepthSite::type, .name = "type", .root = Root::type_alias, .build = type_nest},
    SiteGenerator{.site = nex::DepthSite::expression,
                  .name = "expression",
                  .root = Root::constant,
                  .build = expression_nest},
    SiteGenerator{.site = nex::DepthSite::prefix,
                  .name = "prefix",
                  .root = Root::constant,
                  .build = prefix_nest},
    SiteGenerator{.site = nex::DepthSite::block,
                  .name = "block",
                  .root = Root::function,
                  .build = block_nest},
    SiteGenerator{.site = nex::DepthSite::pattern,
                  .name = "pattern",
                  .root = Root::constant,
                  .build = pattern_nest},
};

// A site without a generator does not compile.
static_assert(kGenerators.size() == nex::kDepthSites.size(),
              "every DepthSite needs an input generator in kGenerators");

[[nodiscard]] constexpr bool one_generator_for_each_site() noexcept {
    return std::ranges::all_of(nex::kDepthSites, [](nex::DepthSite site) {
        return std::ranges::count(kGenerators, site, &SiteGenerator::site) == 1;
    });
}

static_assert(one_generator_for_each_site(), "each DepthSite needs exactly one generator");

// ----- What a parse must show -----

// A check collects what is wrong, one message each, and the test reports them together: few
// assertions in one function, and the text of each problem says what it is.
using Problems = std::vector<std::string>;

void require(Problems& problems, bool holds, std::string_view what) {
    if (!holds) {
        problems.emplace_back(what);
    }
}

void expect_none(const Problems& problems, std::string_view label) {
    Problems labelled;
    labelled.reserve(problems.size());
    for (const std::string& problem : problems) {
        labelled.push_back(std::format("{}: {}", label, problem));
    }
    nex_test::expect_no_problems(labelled);
}

// The error declarations and the error statements of the tree.
[[nodiscard]] std::size_t error_nodes_in(const nex::SyntaxTree& tree) {
    std::size_t found = 0;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        found += std::holds_alternative<nex::ErrorDecl>(tree.decl(nex::DeclId{.index = index}).data)
                     ? 1U
                     : 0U;
    }
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        found += std::holds_alternative<nex::ErrorStmt>(tree.stmt(nex::StmtId{.index = index}).data)
                     ? 1U
                     : 0U;
    }
    return found;
}

// Whether the first item of the tree is the item that the root writes.
[[nodiscard]] bool first_item_is(const nex::SyntaxTree& tree, Root root) {
    if (tree.items().empty()) {
        return false;
    }
    const nex::DeclData& data = tree.decl(tree.items().front()).data;
    switch (root) {
        case Root::constant:
            return std::holds_alternative<nex::ConstDecl>(data);
        case Root::function:
            return std::holds_alternative<nex::FnId>(data);
        case Root::type_alias:
            return std::holds_alternative<nex::TypeAlias>(data);
    }
    std::unreachable();
}

// A nest of at most 256 levels parses with no diagnostic, no error node and no error region, and
// the one item is the one that the root writes.
[[nodiscard]] Problems fit_problems(const Nest& nest, Root root) {
    Problems problems;
    require(problems, !nest.over_at, "the nest has a 257th guard");
    const Parsed parsed = parse_checked(nest.source);
    require(problems, parsed.result.diagnostics.empty(), "there is a diagnostic");
    require(problems, parsed.result.parse_stats.error_regions == 0, "there is an error region");
    require(problems, error_nodes_in(parsed.result.tree) == 0, "there is an error node");
    require(problems, parsed.result.tree.items().size() == 1, "the items are not one");
    require(problems, first_item_is(parsed.result.tree, root), "the item is not the root's");
    return problems;
}

// The one diagnostic of a nest that is too deep: NX0104 at the offset of its 257th guard, and one
// error region that holds it: one error node (a statement of the block that is open there, or the
// declaration of the item). The offset is given, so that a text that follows another one is
// checked at its own position.
[[nodiscard]] Problems too_deep_problems(const Parsed& parsed, std::size_t offset) {
    Problems problems;
    require(problems, parsed.result.diagnostics.size() == 1, "the diagnostics are not one");
    if (parsed.result.diagnostics.size() != 1) {
        return problems;
    }
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    require(problems, diagnostic.code == nex::kNestingTooDeep, "the code is not NX0104");
    require(problems, std::get<nex::Span>(diagnostic.primary).begin == offset,
            "the diagnostic is not at the 257th guard");
    require(problems, parsed.result.parse_stats.error_regions == 1,
            "the error regions are not one");
    require(problems, error_nodes_in(parsed.result.tree) == 1, "the error nodes are not one");
    return problems;
}

// A nest of more than 256 levels, alone in its file: the diagnostic is on line 1, and the one item
// is still there.
[[nodiscard]] Problems alone_too_deep_problems(const Nest& nest) {
    if (!nest.over_at) {
        return {"the nest has no 257th guard"};
    }
    const Parsed parsed = parse_checked(nest.source);
    Problems problems = too_deep_problems(parsed, *nest.over_at);
    require(problems, parsed.result.tree.items().size() == 1, "the items are not one");
    if (!parsed.result.diagnostics.empty()) {
        const nex::Span span = std::get<nex::Span>(parsed.result.diagnostics.front().primary);
        require(problems,
                parsed.fixture.map.locate(parsed.fixture.id, span.begin).value().line == 1,
                "the diagnostic is not on line 1");
    }
    return problems;
}

void expect_fits(const Nest& nest, Root root, std::string_view label) {
    expect_none(fit_problems(nest, root), label);
}

void expect_too_deep(const Nest& nest, std::string_view label) {
    expect_none(alone_too_deep_problems(nest), label);
}

// ----- Each site alone -----

TEST(Depth, TheLimitIsTheOneOfTheGuard) { EXPECT_EQ(nex::kMaxDepth, 256U); }

// The peak of the guards that its text opens is the number of levels, so the generator and the
// parser count the same, and the 257th guard is one of the site that the generator is for.
[[nodiscard]] Problems generator_problems(const SiteGenerator& generator) {
    Problems problems;
    for (const std::size_t levels : {kLimit - 1, kLimit}) {
        const Nest nest = generator.build(levels);
        require(problems, nest.peak == levels, "the peak is not the levels");
        require(problems, !nest.over_at, "a 257th guard below the limit");
        require(problems, nest.opened.at(nex_test::site_index(generator.site)) > 0,
                "the nest opens no guard of its site");
    }
    const Nest over = generator.build(kLimit + 1);
    require(problems, over.peak == kLimit + 1, "the peak is not 257");
    require(problems, over.over_site == generator.site, "the 257th guard is of another site");
    return problems;
}

TEST(Depth, EachGeneratorWritesExactlyTheLevelsItIsAskedFor) {
    for (const SiteGenerator& generator : kGenerators) {
        expect_none(generator_problems(generator), generator.name);
    }
}

TEST(Depth, EverySiteAloneAcceptsTheLimitAndRejectsOneMore) {
    for (const SiteGenerator& generator : kGenerators) {
        expect_fits(generator.build(kLimit - 1), generator.root,
                    std::format("{} at 255", generator.name));
        expect_fits(generator.build(kLimit), generator.root,
                    std::format("{} at 256", generator.name));
        expect_too_deep(generator.build(kLimit + 1), std::format("{} at 257", generator.name));
    }
}

TEST(Depth, EverySiteAlone100000LevelsDeepIsOneNestingErrorAndNoCrash) {
    for (const SiteGenerator& generator : kGenerators) {
        const Nest nest = generator.build(100000);
        EXPECT_EQ(nest.peak, 100000U);
        expect_too_deep(nest, std::format("{} at 100000", generator.name));
    }
}

// A text too deep, then one of 256 levels, then another too deep: the first error leaves the
// counter at zero, so the second text is as deep as the first would have been alone, and each
// error is reported once, at its own place. The three items are in the tree.
[[nodiscard]] Problems counter_problems(const SiteGenerator& generator) {
    const Nest over = generator.build(kLimit + 1);
    if (!over.over_at) {
        return {"the nest has no 257th guard"};
    }
    const Nest fits = generator.build(kLimit);
    const std::string first = over.source + "\n";
    const std::string second = fits.source + "\n";
    const Parsed parsed = parse_checked(first + second + over.source);
    Problems problems;
    require(problems, parsed.result.diagnostics.size() == 2, "the diagnostics are not two");
    if (parsed.result.diagnostics.size() != 2) {
        return problems;
    }
    const auto begin_of = [&](std::size_t index) {
        return std::get<nex::Span>(parsed.result.diagnostics.at(index).primary).begin;
    };
    const auto is_nesting = [](const nex::Diagnostic& diagnostic) {
        return diagnostic.code == nex::kNestingTooDeep;
    };
    require(problems, std::ranges::all_of(parsed.result.diagnostics, is_nesting),
            "a diagnostic is not NX0104");
    require(problems, begin_of(0) == *over.over_at, "the first error is misplaced");
    require(problems, begin_of(1) == first.size() + second.size() + *over.over_at,
            "the second error is misplaced");
    require(problems, parsed.result.parse_stats.error_regions == 2, "the regions are not two");
    require(problems, parsed.result.tree.items().size() == 3, "the items are not three");
    return problems;
}

TEST(Depth, TheCounterIsBackToZeroAfterTheError) {
    for (const SiteGenerator& generator : kGenerators) {
        expect_none(counter_problems(generator), generator.name);
    }
}

TEST(Depth, TheLevelsOfOneConstructAreReleasedForTheNextOne) {
    // Two items of 256 levels in one file: each is as deep as the limit.
    for (const SiteGenerator& generator : kGenerators) {
        const std::string deep = generator.build(kLimit).source;
        const Parsed parsed = parse_checked(std::format("{}\n{}", deep, deep));
        Problems problems;
        require(problems, parsed.result.diagnostics.empty(), "there is a diagnostic");
        require(problems, parsed.result.tree.items().size() == 2, "the items are not two");
        expect_none(problems, generator.name);
    }
}

// ----- The walkers on the trees of the limit -----

// The longest run of leading spaces in a dump: two for each level of the tree.
[[nodiscard]] std::size_t deepest_indentation(std::string_view dump) {
    std::size_t deepest = 0;
    std::size_t line_begin = 0;
    while (line_begin < dump.size()) {
        const std::size_t line_end = std::min(dump.find('\n', line_begin), dump.size());
        const std::string_view line = dump.substr(line_begin, line_end - line_begin);
        deepest = std::max(deepest, std::min(line.find_first_not_of(' '), line.size()));
        line_begin = line_end + 1;
    }
    return deepest;
}

// The validators (parse_checked runs them), the digest and the dump walk with an explicit stack: a
// tree 256 levels deep takes them no more stack than a flat one. The dump runs while the tree is
// under kFullDumpNodeLimit nodes, as check_parse does, and it shows the depth in its indentation.
[[nodiscard]] Problems walker_problems(const SiteGenerator& generator) {
    Problems problems;
    const Parsed parsed = parse_checked(generator.build(kLimit).source);
    const nex::SyntaxTree& tree = parsed.result.tree;
    require(problems, parsed.result.diagnostics.empty(), "there is a diagnostic");
    // One level less is another tree, whose digest differs.
    const Parsed shallower = parse_checked(generator.build(kLimit - 1).source);
    require(problems, nex_test::digest(tree) != nex_test::digest(shallower.result.tree),
            "the digest does not tell 255 levels from 256");
    require(problems, tree.node_count() <= nex_test::kFullDumpNodeLimit,
            "the tree is too big to dump");
    const std::string_view text = parsed.fixture.map.text(parsed.fixture.id).value();
    require(problems, deepest_indentation(nex_test::dump(tree, text)) >= 2 * (kLimit - 8),
            "the dump does not reach the depth of the tree");
    return problems;
}

TEST(Depth, TheWalkersRunOnTheTreesOfTheLimit) {
    for (const SiteGenerator& generator : kGenerators) {
        expect_none(walker_problems(generator), generator.name);
    }
}

// ----- The sites mixed -----

// The pairs that a mix may show: the site of the last guard that a construct leaves open, and the
// site of the first guard that the next one opens, when the grammar lets the second be written
// right in the first (or right after the one construct that opens no guard, the glue between a
// statement and a type, and between an expression and a pattern).
using Adjacency = std::array<bool, nex_test::kSiteCount * nex_test::kSiteCount>;

[[nodiscard]] bool may_follow(Context left_by_outer, const Frame& inner) {
    if (left_by_outer == inner.from) {
        return true;
    }
    return std::ranges::any_of(nex_test::kFrames, [&](const Frame& glue) {
        return !glue.first.has_value() && glue.from == left_by_outer && glue.to == inner.from;
    });
}

void mark_adjacent(Adjacency& adjacency, nex::DepthSite outer, nex::DepthSite inner) {
    adjacency.at((nex_test::site_index(outer) * nex_test::kSiteCount) +
                 nex_test::site_index(inner)) = true;
}

[[nodiscard]] Adjacency possible_adjacency() {
    Adjacency possible{};
    for (const Frame& inner : nex_test::kFrames) {
        const std::optional<nex::DepthSite> first = inner.first;
        if (!first.has_value()) {
            continue;
        }
        for (const Frame& outer : nex_test::kFrames) {
            const std::optional<nex::DepthSite> last = outer.last;
            if (last.has_value() && may_follow(outer.to, inner)) {
                mark_adjacent(possible, *last, *first);
            }
        }
        for (const Root root : nex_test::kRoots) {
            const std::optional<nex::DepthSite> site = nex_test::root_site(root);
            if (site.has_value() && may_follow(nex_test::root_context(root), inner)) {
                mark_adjacent(possible, *site, *first);
            }
        }
    }
    return possible;
}

constexpr std::uint64_t kSeeds = 120;
constexpr std::uint64_t kBigSeeds = 6;

[[nodiscard]] Problems frame_problems(const Frame& frame) {
    Problems problems;
    Nest nest;
    frame.write(nest);
    require(problems, nest.live == frame.cost, "the frame leaves another number of guards open");
    require(problems, nest.closers.size() == 1, "the frame does not leave one closer");
    if (frame.first.has_value() && frame.last.has_value()) {
        require(problems, nest.opened.at(nex_test::site_index(frame.first.value())) > 0,
                "the first site is not opened");
        require(problems, nest.opened.at(nex_test::site_index(frame.last.value())) > 0,
                "the last site is not opened");
    }
    return problems;
}

TEST(DepthMixed, EveryFrameOpensTheGuardsItSays) {
    for (const Frame& frame : nex_test::kFrames) {
        expect_none(frame_problems(frame), frame.name);
    }
}

[[nodiscard]] Problems mix_shape_problems(std::uint64_t seed) {
    Problems problems;
    for (const std::size_t levels : {kLimit - 1, kLimit, kLimit + 1}) {
        const Nest nest = nex_test::mixed_nest(levels, seed);
        require(problems, nest.peak == levels, "the peak is not the levels");
        require(problems, (!nest.over_at) == (levels <= kLimit),
                "the 257th guard is where it should not be");
    }
    return problems;
}

TEST(DepthMixed, TheMixesAreWrittenForTheLimit) {
    for (std::uint64_t seed = 0; seed < kSeeds; ++seed) {
        expect_none(mix_shape_problems(seed), std::format("mix {}", seed));
    }
}

// Every pair of sites that the grammar allows, one directly in the other, shows in some mix at
// 256 levels, and in some mix of 257 levels each site is the one whose guard is the 257th.
[[nodiscard]] Problems coverage_problems() {
    const Adjacency possible = possible_adjacency();
    Adjacency seen{};
    std::array<bool, nex_test::kSiteCount> overflowed{};
    for (std::uint64_t seed = 0; seed < kSeeds; ++seed) {
        const Nest nest = nex_test::mixed_nest(kLimit, seed);
        for (std::size_t pair = 0; pair < seen.size(); ++pair) {
            seen.at(pair) = seen.at(pair) || nest.adjacent.at(pair);
        }
        const Nest over = nex_test::mixed_nest(kLimit + 1, seed);
        if (over.over_site.has_value()) {
            overflowed.at(nex_test::site_index(*over.over_site)) = true;
        }
    }
    Problems problems;
    for (std::size_t pair = 0; pair < seen.size(); ++pair) {
        require(problems, seen.at(pair) == possible.at(pair),
                std::format("pair {} (outer {}, inner {}): the mixes show it: {}, the grammar "
                            "allows it: {}",
                            pair, pair / nex_test::kSiteCount, pair % nex_test::kSiteCount,
                            seen.at(pair), possible.at(pair)));
    }
    for (const nex::DepthSite site : nex::kDepthSites) {
        require(problems, overflowed.at(nex_test::site_index(site)),
                std::format("no mix has the 257th guard in site {}", nex_test::site_index(site)));
    }
    return problems;
}

TEST(DepthMixed, TheMixesShowEveryPairOfSitesThatTheGrammarAllows) {
    expect_none(coverage_problems(), "coverage");
}

TEST(DepthMixed, MixedSitesAccept255And256LevelsAndRejectTheNext) {
    for (std::uint64_t seed = 0; seed < kSeeds; ++seed) {
        for (const std::size_t levels : {kLimit - 1, kLimit}) {
            expect_fits(nex_test::mixed_nest(levels, seed), nex_test::root_of(seed),
                        std::format("mix {} at {}", seed, levels));
        }
        expect_too_deep(nex_test::mixed_nest(kLimit + 1, seed), std::format("mix {} at 257", seed));
    }
}

TEST(DepthMixed, MixedSites100000LevelsDeepAreOneNestingErrorAndNoCrash) {
    for (std::uint64_t seed = 0; seed < kBigSeeds; ++seed) {
        const Nest nest = nex_test::mixed_nest(100000, seed);
        EXPECT_EQ(nest.peak, 100000U);
        expect_too_deep(nest, std::format("mix {} at 100000", seed));
    }
}

// After the error, the next item is as deep as the limit.
[[nodiscard]] Problems mix_counter_problems(std::uint64_t seed) {
    const Nest over = nex_test::mixed_nest(kLimit + 1, seed);
    if (!over.over_at) {
        return {"the nest has no 257th guard"};
    }
    const Nest fits = nex_test::mixed_nest(kLimit, seed + 1000);
    const Parsed parsed = parse_checked(over.source + "\n" + fits.source);
    Problems problems = too_deep_problems(parsed, *over.over_at);
    require(problems, parsed.result.tree.items().size() == 2, "the items are not two");
    return problems;
}

TEST(DepthMixed, AMixThatIsTooDeepLeavesTheCounterAtZero) {
    for (std::uint64_t seed = 0; seed < kSeeds; ++seed) {
        expect_none(mix_counter_problems(seed), std::format("mix {}", seed));
    }
}

// ----- The statements that no frame of depth_nests.hpp writes -----

// A statement that holds an expression, opened as far as that expression, whose guard is taken
// here. These are not frames of kFrames: a frame added there would change the mix of every seed.
struct StatementForm {
    std::string_view name;
    std::string_view open;
    std::string_view close;
    // Whether a statement of the tree is one of this form.
    bool (*is_one)(const nex::StmtData& data);
};

template <typename Alternative> [[nodiscard]] bool holds(const nex::StmtData& data) {
    return std::holds_alternative<Alternative>(data);
}

constexpr std::array kStatementForms{
    StatementForm{.name = "throw", .open = "throw ", .close = "", .is_one = holds<nex::Throw>},
    StatementForm{.name = "discard", .open = "_ = ", .close = "", .is_one = holds<nex::Discard>},
    StatementForm{
        .name = "const", .open = "const c = ", .close = "", .is_one = holds<nex::ConstStmt>},
    StatementForm{.name = "comptime assert",
                  .open = "comptime assert(",
                  .close = ")",
                  .is_one = holds<nex::ComptimeAssert>},
};

struct StatementNest {
    Nest nest;
    std::size_t statements = 0;
};

// `fn f() { throw x catch { throw x catch { } } }`, with the statement of the form: the body is a
// level, and then each statement's expression and each catch's block are one. A shifted nest has
// one bare block in the body first, so the other of the two is the one past the limit.
[[nodiscard]] StatementNest statement_nest(const StatementForm& form, std::size_t levels,
                                           bool shifted) {
    StatementNest made{.nest = nex_test::start_nest(Root::function)};
    if (shifted) {
        nex_test::block_statement(made.nest);
    }
    Context context = Context::statement;
    while (made.nest.live < levels) {
        if (context == Context::statement) {
            nex_test::wrap(made.nest, form.open, form.close);
            ++made.statements;
            context = Context::expression;
        } else {
            nex_test::catch_block(made.nest);
            context = Context::statement;
        }
    }
    made.nest = nex_test::end_nest(std::move(made.nest), context);
    return made;
}

[[nodiscard]] std::size_t statements_of(const nex::SyntaxTree& tree, const StatementForm& form) {
    std::size_t found = 0;
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        found += form.is_one(tree.stmt(nex::StmtId{.index = index}).data) ? 1U : 0U;
    }
    return found;
}

// A nest at or under the limit: it fits, and the tree holds a statement of the form for each one
// written, so the parser went through the function of that statement at every one of them.
void expect_statement_nest_fits(const StatementForm& form, std::size_t levels, bool shifted) {
    const StatementNest made = statement_nest(form, levels, shifted);
    const std::string label = std::format("{} at {} shifted={}", form.name, levels, shifted);
    EXPECT_EQ(made.nest.peak, levels) << label;
    expect_fits(made.nest, Root::function, label);
    const Parsed parsed = parse_checked(made.nest.source);
    EXPECT_GT(made.statements, levels / 4) << label;
    EXPECT_EQ(statements_of(parsed.result.tree, form), made.statements) << label;
}

TEST(DepthStatements, EachStatementAccepts255And256LevelsAndRejectsTheNext) {
    for (const StatementForm& form : kStatementForms) {
        std::array<bool, nex_test::kSiteCount> overflowed{};
        for (const bool shifted : {false, true}) {
            expect_statement_nest_fits(form, kLimit - 1, shifted);
            expect_statement_nest_fits(form, kLimit, shifted);
            const Nest over = statement_nest(form, kLimit + 1, shifted).nest;
            expect_too_deep(over, std::format("{} at 257 shifted={}", form.name, shifted));
            if (over.over_site.has_value()) {
                overflowed.at(nex_test::site_index(*over.over_site)) = true;
            }
        }
        // The 257th guard is that of the statement's expression in one nest, and that of the catch
        // block in the other.
        EXPECT_TRUE(overflowed.at(nex_test::site_index(nex::DepthSite::expression))) << form.name;
        EXPECT_TRUE(overflowed.at(nex_test::site_index(nex::DepthSite::block))) << form.name;
    }
}

TEST(DepthStatements, EachStatement100000LevelsDeepIsOneNestingErrorAndNoCrash) {
    for (const StatementForm& form : kStatementForms) {
        const Nest nest = statement_nest(form, 100000, false).nest;
        EXPECT_EQ(nest.peak, 100000U);
        expect_too_deep(nest, std::format("{} at 100000", form.name));
    }
}

// ----- Chains and lists are loops -----

constexpr std::size_t kTerms = 100000;

// `prefix`, then the element and the separator before each following element, then `suffix`.
[[nodiscard]] std::string repeated(std::string_view prefix, std::string_view element,
                                   std::string_view separator, std::string_view suffix,
                                   std::size_t count) {
    std::string source{prefix};
    source.reserve(source.size() + (count * (element.size() + separator.size())) + suffix.size());
    for (std::size_t index = 0; index < count; ++index) {
        source += index == 0 ? "" : separator;
        source += element;
    }
    source += suffix;
    return source;
}

struct Shape {
    std::string_view name;
    std::string source;
    std::size_t items;
};

// A constant that is a first term and then kTerms repeats.
[[nodiscard]] Shape chain_shape(std::string_view name, std::string_view first,
                                std::string_view repeat) {
    std::string prefix{"const c = "};
    prefix += first;
    return Shape{.name = name, .source = repeated(prefix, repeat, "", "", kTerms), .items = 1};
}

[[nodiscard]] Problems shape_problems(const Shape& shape) {
    Problems problems;
    const Parsed parsed = parse_checked(shape.source);
    require(problems, parsed.result.diagnostics.empty(), "there is a diagnostic");
    require(problems, parsed.result.tree.items().size() == shape.items, "the items are wrong");
    return problems;
}

// A chain of kTerms terms of one operator or one suffix: a loop in the parser, so no level and no
// recursion in the validators or in the digest, whatever the height of the tree.
TEST(DepthChains, AChainOf100000TermsOpensNoLevelAndWalksIteratively) {
    const std::array shapes{
        chain_shape("sum", "a", " + a"),
        chain_shape("product", "a", " * a"),
        chain_shape("and", "a", " && a"),
        chain_shape("or", "a", " || a"),
        chain_shape("catch", "a", " catch a"),
        chain_shape("catch with a capture", "a", " catch |e| a"),
        chain_shape("member", "f()", ".b"),
        chain_shape("call", "f", "()"),
        chain_shape("propagate", "a", "?"),
        chain_shape("index", "a", "[0]"),
        chain_shape("path", "a", ".b"),
    };
    for (const Shape& shape : shapes) {
        expect_none(shape_problems(shape), shape.name);
    }
}

// The lists of the grammar, each of 100,000 elements: they take no guard, and the tree is flat.
TEST(DepthChains, AListOf100000ElementsIsALoopToo) {
    const std::array shapes{
        Shape{.name = "array literal",
              .source = repeated("const c = [", "a", ", ", "]", kTerms),
              .items = 1},
        Shape{.name = "call arguments",
              .source = repeated("const c = f(", "a", ", ", ")", kTerms),
              .items = 1},
        Shape{.name = "struct literal fields",
              .source = repeated("const c = S { ", "x: a", ", ", " }", kTerms),
              .items = 1},
        Shape{.name = "type arguments",
              .source = repeated("type T = A<", "u8", ", ", ">", kTerms),
              .items = 1},
        Shape{.name = "parameters",
              .source = repeated("fn f(", "a: u8", ", ", ") { }", kTerms),
              .items = 1},
        Shape{.name = "generic parameters",
              .source = repeated("fn f<", "T", ", ", ">() { }", kTerms),
              .items = 1},
        Shape{.name = "enum cases",
              .source = repeated("enum E { ", "A", ", ", " }", kTerms),
              .items = 1},
        Shape{.name = "payload types",
              .source = repeated("enum E { A(", "u8", ", ", ") }", kTerms),
              .items = 1},
        Shape{.name = "struct fields",
              .source = repeated("struct S { ", "a: u8", ", ", " }", kTerms),
              .items = 1},
        Shape{.name = "import list",
              .source = repeated("import a.{ ", "b", ", ", " }", kTerms),
              .items = 1},
        Shape{.name = "attributes",
              .source = repeated("", "@a", "\n", "\nfn f() { }", kTerms),
              .items = 1},
        Shape{.name = "items",
              .source = repeated("", "const c = 1", "\n", "", kTerms),
              .items = kTerms},
    };
    for (const Shape& shape : shapes) {
        expect_none(shape_problems(shape), shape.name);
    }
}

}  // namespace
