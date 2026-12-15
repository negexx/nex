// The depth limit of blocks and of the statements in them (slice 3, step 6). A block is a level, as
// an expression is (parser_depth.hpp), and the levels share one counter. The body of a function is
// a block, so the first block is the first level. The 257th level reports one NX0104 at the first
// token that opens it and stops the parse, with no cascade: the item is one error declaration.
//
// The tests build the text iteratively, record the offset of the token that opens each level, and
// check the diagnostic against the recorded offset. Blocks alone, blocks with the expression
// wrappers of the expression depth test (parens, brackets, call arguments) in one nest, and a
// chain of 100,000 levels are covered. The 100,000-level tests are slow, as in the expression
// tests.
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;

constexpr std::size_t kLimit = nex::kMaxDepth;

// A program being built, with the offset of the token that opens the 257th level (npos when no
// level is that deep). Each level is opened where the next token is written: level() is called
// before a block's "{", before the first token of an initializer, and after the opener of a
// wrapper.
struct Program {
    std::string source;
    std::size_t levels = 0;
    std::size_t level_257 = std::string::npos;

    void level() {
        ++levels;
        if (levels == kLimit + 1) {
            level_257 = source.size();
        }
    }
};

// A function whose body is a block, and that has the given number of blocks in all, the body
// first. Each block opens one level, and the innermost is empty.
[[nodiscard]] Program nested_blocks(std::size_t blocks) {
    Program program{.source = "fn f() ", .levels = 0, .level_257 = std::string::npos};
    for (std::size_t index = 0; index < blocks; ++index) {
        program.level();
        program.source += "{ ";
    }
    for (std::size_t index = 0; index < blocks; ++index) {
        program.source += "} ";
    }
    return program;
}

// A function with the given number of blocks, whose innermost block holds `let a = X` where X is
// the initializer: one level, then `wrappers` nested wrappers that cycle through a parenthesis, an
// array literal and a call argument, each opening one level. The wrappers are the mixed nesting.
[[nodiscard]] Program mixed(std::size_t blocks, std::size_t wrappers) {
    constexpr std::array<std::string_view, 3> openers{"(", "[", "f("};
    constexpr std::array<std::string_view, 3> closers{")", "]", ")"};
    Program program{.source = "fn f() ", .levels = 0, .level_257 = std::string::npos};
    for (std::size_t index = 0; index < blocks; ++index) {
        program.level();
        program.source += "{ ";
    }
    program.source += "let a = ";
    program.level();
    for (std::size_t index = 0; index < wrappers; ++index) {
        program.source += openers.at(index % openers.size());
        program.level();
    }
    program.source += 'a';
    for (std::size_t index = wrappers; index > 0; --index) {
        program.source += closers.at((index - 1) % closers.size());
    }
    for (std::size_t index = 0; index < blocks; ++index) {
        program.source += " }";
    }
    return program;
}

// The one function of a program that parses with no diagnostic.
void expect_fits(const Program& program, std::string_view label) {
    SCOPED_TRACE(std::string{label});
    const Parsed parsed = parse_checked(program.source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<nex::FnDecl>(
        parsed.result.tree.decl(parsed.result.tree.items()[0]).data));
}

// The one diagnostic of a program that is too deep: NX0104 at the offset of its 257th level, on
// line 1, and the item is an error declaration.
void expect_stops_at_level_257(const Program& program, std::string_view label) {
    SCOPED_TRACE(std::string{label});
    const Parsed parsed = parse_checked(program.source);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kNestingTooDeep);
    const nex::Span span = std::get<nex::Span>(diagnostic.primary);
    EXPECT_EQ(span.begin, program.level_257);
    EXPECT_EQ(parsed.fixture.map.locate(parsed.fixture.id, span.begin).value().line, 1U);
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<nex::ErrorDecl>(
        parsed.result.tree.decl(parsed.result.tree.items()[0]).data));
}

// ----- Blocks alone -----

TEST(StatementDepth, TheLimitIsTheOneOfTheGuard) { EXPECT_EQ(kLimit, 256U); }

TEST(StatementDepth, BlocksAcceptTheLimitAndRejectOneMore) {
    expect_fits(nested_blocks(kLimit - 1), "255 blocks");
    expect_fits(nested_blocks(kLimit), "256 blocks");
    expect_stops_at_level_257(nested_blocks(kLimit + 1), "257 blocks");
}

TEST(StatementDepth, BlocksAt100000LevelsAreOneNestingErrorAndNoCrash) {
    expect_stops_at_level_257(nested_blocks(100000), "100000 blocks");
}

TEST(StatementDepth, ALevelIsCountedOnceWhateverFollowsIt) {
    // The 257th block is the last thing read: the closing braces and a second item after it are
    // skipped, and the one diagnostic is the only one.
    Program program = nested_blocks(kLimit + 1);
    program.source += "\nconst d = 1";
    expect_stops_at_level_257(program, "257 blocks and a constant after them");
}

TEST(StatementDepth, SiblingBlocksAndLaterItemsMayBeAsDeep) {
    // Two functions of 256 blocks each: the counter is back to zero after the first, so the second
    // is as deep as the first.
    const std::string deep = nested_blocks(kLimit).source;
    const Parsed parsed = parse_checked(deep + "\n" + deep);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 2U);
}

// ----- Blocks with the expression wrappers -----

TEST(StatementDepth, MixedNestingAcceptsTheLimitAndRejectsOneMore) {
    // One body block and 99 more, then the initializer and its wrappers: 100 blocks, one level for
    // the initializer, and 155 wrappers make 256 levels in all.
    expect_fits(mixed(100, 155), "100 blocks, initializer, 155 wrappers");
    expect_stops_at_level_257(mixed(100, 156), "100 blocks, initializer, 156 wrappers");
}

TEST(StatementDepth, TheInitializerIsTheLevelAfterTheBlocks) {
    // 255 blocks leave the initializer the 256th level, which fits. 256 blocks make it the 257th,
    // and the error is at its first token, the a.
    expect_fits(mixed(kLimit - 1, 0), "255 blocks and an initializer");
    expect_stops_at_level_257(mixed(kLimit, 0), "256 blocks and an initializer");
}

TEST(StatementDepth, MixedNestingAt100000LevelsIsOneNestingErrorAndNoCrash) {
    expect_stops_at_level_257(mixed(1, 100000), "one block and 100000 wrappers");
}

}  // namespace
