// The depth limit of expressions and the length of chains (slice 3, step 5).
//
// Depth. One counter is shared by every site (parser_depth.hpp). A guard is taken where a level
// opens, and the leaf is a level too: 256 live guards are fine, and the 257th reports one NX0104
// at its first token and stops the parse, with no cascade. The expression of a constant is the
// first level, and each wrapper below opens one more:
//   paren "(" X ")"          call argument "f(" X ")"        array element "[" X "]"
//   subscript bound "a[" X "]"   struct field "S { x: " X " }"   prefix operator "!" X
// A text of d levels is the first level, d - 1 wrappers and a leaf `a`. The tests build each site
// alone and the five (six, with the struct field) interleaved, at 255, 256, 257 and 100,000
// levels. Every builder is iterative, and so is every check.
//
// Chains. A binary chain, a path, a member, call, propagate or index chain of 100,000 terms is a
// loop in the parser and opens no level, so it parses with no diagnostic and the expected number
// of nodes. They are checked by parse_checked, which validates the tree and compares digests; the
// indented dump of such a tree would be quadratic, and check_parse leaves it out above
// kFullDumpNodeLimit nodes.
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;

[[nodiscard]] const nex::SyntaxTree& tree_of(const Parsed& parsed) { return parsed.result.tree; }

[[nodiscard]] nex::Span span_of(const nex::Diagnostic& diagnostic) {
    return std::get<nex::Span>(diagnostic.primary);
}

// ----- The sites -----

// A wrapper opens one level. The text goes before the inner expression and after it. A prefix
// operator has no closing text and takes its guard before its own token.
struct Wrapper {
    std::string_view name;
    std::string_view open;
    std::string_view close;
    bool prefix;
};

constexpr Wrapper kParen{.name = "paren", .open = "(", .close = ")", .prefix = false};
constexpr Wrapper kBracket{.name = "bracket", .open = "[", .close = "]", .prefix = false};
constexpr Wrapper kCall{.name = "call argument", .open = "f(", .close = ")", .prefix = false};
constexpr Wrapper kSubscript{.name = "subscript", .open = "a[", .close = "]", .prefix = false};
constexpr Wrapper kField{.name = "struct field", .open = "S { x: ", .close = " }", .prefix = false};
constexpr Wrapper kPrefix{.name = "prefix", .open = "!", .close = "", .prefix = true};

constexpr std::array kSites{kParen, kBracket, kCall, kSubscript, kField, kPrefix};

// The order of the interleaved nest: each site in turn, over and over.
constexpr std::array kMixed{kParen, kBracket, kCall, kPrefix, kSubscript, kField};

// A text of the given number of levels, and the offset of the first token of the 257th guard (zero
// when there are fewer levels than that).
struct Nest {
    std::string source;
    std::size_t guard_257;
};

constexpr std::string_view kPrefixText = "const c = ";

// The text of `depth` levels, built from the wrappers in the order of the sequence, repeated.
[[nodiscard]] Nest nest(std::span<const Wrapper> sequence, std::size_t depth) {
    std::string source{kPrefixText};
    std::size_t guard_257 = 0;
    const std::size_t wrappers = depth - 1;
    for (std::size_t index = 0; index < wrappers; ++index) {
        const Wrapper& wrapper = sequence[index % sequence.size()];
        // The wrapper at this index opens guard number index + 2: the first is the constant's.
        const bool opens_257 = index + 2 == nex::kMaxDepth + 1;
        if (wrapper.prefix) {
            guard_257 = opens_257 ? source.size() : guard_257;
            source += wrapper.open;
        } else {
            source += wrapper.open;
            guard_257 = opens_257 ? source.size() : guard_257;
        }
    }
    source += 'a';
    for (std::size_t index = wrappers; index > 0; --index) {
        source += sequence[(index - 1) % sequence.size()].close;
    }
    return Nest{.source = std::move(source), .guard_257 = guard_257};
}

void expect_no_diagnostic(const Nest& text, std::string_view what, std::size_t depth) {
    SCOPED_TRACE(std::string{what} + " at " + std::to_string(depth));
    const Parsed parsed = parse_checked(text.source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<nex::ConstDecl>(
        tree_of(parsed).decl(tree_of(parsed).items()[0]).data));
}

// The 257th guard reports at its own first token, the offset that nest() recorded, and the parse
// stops there: the levels beyond it are never read.
void expect_nesting_error_at_the_guard(const Nest& text, std::string_view what, std::size_t depth) {
    SCOPED_TRACE(std::string{what} + " at " + std::to_string(depth));
    const Parsed parsed = parse_checked(text.source);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kNestingTooDeep);
    EXPECT_EQ(span_of(diagnostic).begin, text.guard_257);
    EXPECT_EQ(parsed.fixture.map.locate(parsed.fixture.id, span_of(diagnostic).begin).value().line,
              1U);
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<nex::ErrorDecl>(
        tree_of(parsed).decl(tree_of(parsed).items()[0]).data));
}

// ----- Each site alone -----

TEST(ExpressionDepth, TheLimitIsTheOneOfTheGuard) { EXPECT_EQ(nex::kMaxDepth, 256U); }

TEST(ExpressionDepth, EachSiteAloneAcceptsTheLimitAndRejectsOneMore) {
    for (const Wrapper& site : kSites) {
        const std::array one{site};
        expect_no_diagnostic(nest(one, 255), site.name, 255);
        expect_no_diagnostic(nest(one, 256), site.name, 256);
        expect_nesting_error_at_the_guard(nest(one, 257), site.name, 257);
    }
}

TEST(ExpressionDepth, EachSiteAloneAt100000LevelsIsOneNestingErrorAndNoCrash) {
    for (const Wrapper& site : kSites) {
        const std::array one{site};
        expect_nesting_error_at_the_guard(nest(one, 100000), site.name, 100000);
    }
}

TEST(ExpressionDepth, TheErrorOfTheOneTooManyIsReportedOnceWhateverIsAfterIt) {
    // Everything after the 257th guard is skipped: the item is one error declaration, and the
    // diagnostic is the only one, with no cascade from the closing tokens.
    for (const Wrapper& site : kSites) {
        const std::array one{site};
        Nest text = nest(one, 257);
        text.source += "\nconst d = 1";
        const Parsed parsed = parse_checked(text.source);
        ASSERT_EQ(parsed.result.diagnostics.size(), 1U) << site.name;
        EXPECT_EQ(parsed.result.diagnostics.front().code, nex::kNestingTooDeep) << site.name;
        EXPECT_EQ(span_of(parsed.result.diagnostics.front()).begin, text.guard_257) << site.name;
    }
}

// ----- The sites interleaved -----

TEST(ExpressionDepth, TheSitesInterleavedAcceptTheLimitAndRejectOneMore) {
    expect_no_diagnostic(nest(kMixed, 255), "mixed", 255);
    expect_no_diagnostic(nest(kMixed, 256), "mixed", 256);
    expect_nesting_error_at_the_guard(nest(kMixed, 257), "mixed", 257);
}

TEST(ExpressionDepth, TheSitesInterleavedAt100000LevelsAreOneNestingErrorAndNoCrash) {
    expect_nesting_error_at_the_guard(nest(kMixed, 100000), "mixed", 100000);
}

TEST(ExpressionDepth, EveryRotationOfTheInterleavedSitesHasTheSameLimit) {
    // Whichever site is the innermost, which decides where the 257th guard is, the limit is the
    // same: each rotation of the order is tried at the three depths around it.
    for (std::size_t rotation = 0; rotation < kMixed.size(); ++rotation) {
        std::array<Wrapper, kMixed.size()> order{};
        for (std::size_t index = 0; index < kMixed.size(); ++index) {
            order.at(index) = kMixed.at((index + rotation) % kMixed.size());
        }
        const std::string label = "rotation " + std::to_string(rotation);
        expect_no_diagnostic(nest(order, 255), label, 255);
        expect_no_diagnostic(nest(order, 256), label, 256);
        expect_nesting_error_at_the_guard(nest(order, 257), label, 257);
    }
}

TEST(ExpressionDepth, EverySiteOfEveryPairInterleavedHasTheSameLimit) {
    for (const Wrapper& outer : kSites) {
        for (const Wrapper& inner : kSites) {
            const std::array pair{outer, inner};
            const std::string label = std::string{outer.name} + " and " + std::string{inner.name};
            expect_no_diagnostic(nest(pair, 256), label, 256);
            expect_nesting_error_at_the_guard(nest(pair, 257), label, 257);
        }
    }
}

// ----- Levels are released, and other constructs count -----

TEST(ExpressionDepth, TheGuardIsReleasedSoSiblingsAndLaterItemsMayBeAsDeep) {
    // Three constants, each of 256 levels, and one call whose two arguments are each of 255 levels
    // (256 with the constant's): the counter went back to its value after each one.
    const std::array site{kParen};
    const std::string deep = nest(site, 256).source;
    const std::string text = deep + "\n" + deep + "\n" + deep;
    const Parsed parsed = parse_checked(text);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(tree_of(parsed).items().size(), 3U);

    const std::string inner = nest(site, 255).source.substr(kPrefixText.size());
    const Parsed siblings = parse_checked("const c = f(" + inner + ", " + inner + ")");
    EXPECT_TRUE(siblings.result.diagnostics.empty());
    // One level more in the last argument is too deep.
    const std::string deeper = nest(site, 256).source.substr(kPrefixText.size());
    const Parsed over = parse_checked("const c = f(" + inner + ", " + deeper + ")");
    ASSERT_EQ(over.result.diagnostics.size(), 1U);
    EXPECT_EQ(over.result.diagnostics.front().code, nex::kNestingTooDeep);
}

TEST(ExpressionDepth, AnExpressionInAnArrayTypeIsCountedWithTheTypesAroundIt) {
    // type T = [u8; X]: the array type is a level of its own (the type site), and so is each
    // level inside X. The type and the expression share the counter.
    const std::array site{kParen};
    const auto text = [&site](std::size_t depth) {
        return "type T = [u8; " + nest(site, depth).source.substr(kPrefixText.size()) + "]";
    };
    // The array type is the first level, and the length opens its own: 255 levels in the length
    // are the most that fits.
    const Parsed fits = parse_checked(text(255));
    EXPECT_TRUE(fits.result.diagnostics.empty());
    const Parsed over = parse_checked(text(256));
    ASSERT_EQ(over.result.diagnostics.size(), 1U);
    EXPECT_EQ(over.result.diagnostics.front().code, nex::kNestingTooDeep);
}

TEST(ExpressionDepth, AStructLiteralPathAndAContextCaseOpenNoLevelOfTheirOwn) {
    // A leaf that is a path, a struct literal with no fields, a contextual case or `self` is a
    // level only through the expression that holds it. The leaf of a 256-level text may be any of
    // them.
    const std::array site{kParen};
    for (const std::string_view leaf : {"a.b.c", "S {}", ".case", "self", "7", "\"s\""}) {
        std::string text = nest(site, 256).source;
        text.replace(text.find('a'), 1, leaf);
        const Parsed parsed = parse_checked(text);
        EXPECT_TRUE(parsed.result.diagnostics.empty()) << leaf;
    }
}

// ----- Chains -----

constexpr std::size_t kChain = 100000;

// `first` followed by the repeat, `count` times.
[[nodiscard]] std::string chain(std::string_view first, std::string_view repeat,
                                std::size_t count) {
    std::string source{kPrefixText};
    source.reserve(source.size() + first.size() + (repeat.size() * count));
    source += first;
    for (std::size_t index = 0; index < count; ++index) {
        source += repeat;
    }
    return source;
}

struct ChainCase {
    std::string_view name;
    std::string_view first;
    std::string_view repeat;
    std::size_t repeats;
    std::uint64_t nodes;
};

// A binary chain of kChain terms is the first term and kChain - 1 repeats of the operator and a
// term; a postfix chain is the first term and kChain repeats of the suffix. The nodes are the
// constant and the expression.
TEST(ExpressionChains, ALongChainOfOneKindOfTermIsALoopAndOpensNoLevel) {
    constexpr std::size_t kTerms = kChain - 1;
    const std::array cases{
        // kChain names, kChain - 1 operators.
        ChainCase{
            .name = "sum", .first = "a", .repeat = " + a", .repeats = kTerms, .nodes = 2 * kChain},
        ChainCase{.name = "product",
                  .first = "a",
                  .repeat = " * a",
                  .repeats = kTerms,
                  .nodes = 2 * kChain},
        ChainCase{
            .name = "or", .first = "a", .repeat = " || a", .repeats = kTerms, .nodes = 2 * kChain},
        ChainCase{
            .name = "and", .first = "a", .repeat = " && a", .repeats = kTerms, .nodes = 2 * kChain},
        ChainCase{.name = "catch",
                  .first = "a",
                  .repeat = " catch a",
                  .repeats = kTerms,
                  .nodes = 2 * kChain},
        ChainCase{.name = "catch with a capture",
                  .first = "a",
                  .repeat = " catch |e| a",
                  .repeats = kTerms,
                  .nodes = 2 * kChain},
        // The constant, f, and kChain calls.
        ChainCase{
            .name = "call", .first = "f", .repeat = "()", .repeats = kChain, .nodes = kChain + 2},
        ChainCase{.name = "propagate",
                  .first = "a",
                  .repeat = "?",
                  .repeats = kChain,
                  .nodes = kChain + 2},
        // The constant, a, and an index and a literal for each repeat.
        ChainCase{.name = "index",
                  .first = "a",
                  .repeat = "[0]",
                  .repeats = kChain,
                  .nodes = (2 * kChain) + 2},
        // The constant, f, the call and kChain members.
        ChainCase{.name = "member",
                  .first = "f()",
                  .repeat = ".b",
                  .repeats = kChain,
                  .nodes = kChain + 3},
        // A path is one node whatever its length: the constant and the path.
        ChainCase{.name = "path", .first = "a", .repeat = ".b", .repeats = kChain, .nodes = 2},
    };
    for (const ChainCase& test : cases) {
        SCOPED_TRACE(std::string{test.name});
        const Parsed parsed = parse_checked(chain(test.first, test.repeat, test.repeats));
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        EXPECT_EQ(tree_of(parsed).node_count(), test.nodes);
        EXPECT_EQ(tree_of(parsed).items().size(), 1U);
    }
}

TEST(ExpressionChains, ALongPathHasEverySegment) {
    const Parsed parsed = parse_checked(chain("a", ".b", kChain));
    ASSERT_TRUE(parsed.result.diagnostics.empty());
    const auto& constant =
        std::get<nex::ConstDecl>(tree_of(parsed).decl(tree_of(parsed).items()[0]).data);
    const auto& path = std::get<nex::PathExpr>(tree_of(parsed).expr(constant.init).data);
    EXPECT_EQ(tree_of(parsed).list(path.path.segments).size(), kChain + 1);
}

TEST(ExpressionChains, AChainOfEveryLevelAtOnceStaysLeftLeaning) {
    // The six pending operators of the binary stack fill and empty again and again: a group of one
    // operator of each level, repeated and joined by "||". 20,000 groups of 12 names.
    const std::string group = "a * a + a catch a < a && a";
    std::string source{kPrefixText};
    constexpr std::size_t kGroups = 20000;
    for (std::size_t index = 0; index < kGroups; ++index) {
        source += index == 0 ? "" : " || ";
        source += group;
    }
    const Parsed parsed = parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    // Per group: 6 names and 5 binaries and catch (*, +, catch, <, &&): 11 nodes. Then the 19,999
    // "||" and the constant.
    EXPECT_EQ(tree_of(parsed).node_count(), (kGroups * 11) + (kGroups - 1) + 1);
}

TEST(ExpressionChains, AChainOfTermsInsideALevelIsNotADepthCountedByTheTreeOnTheSide) {
    // A sum of 100,000 terms inside a parenthesis, an argument and a bracket: the chain opens no
    // level, so the wrapper around it is the only depth.
    const std::string sum = chain("a", " + a", kChain - 1).substr(kPrefixText.size());
    const Parsed parsed = parse_checked("const c = f([(" + sum + ")])");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(tree_of(parsed).node_count(), (2 * kChain) - 1 + 5);
}

}  // namespace
