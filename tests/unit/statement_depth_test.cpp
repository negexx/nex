// The depth limit of blocks and of the statements in them (slice 3, step 6). A block is a level, as
// an expression is (parser_depth.hpp), and the levels share one counter. The body of a function is
// a block, so the first block is the first level. The 257th level reports one NX0104 at the first
// token that opens it, with no cascade, and the parse recovers (step 10b): the statement that holds
// the level is one error statement (an error declaration when the level is in the head of the
// function), and the rest of the file is parsed.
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
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;

constexpr std::size_t kLimit = nex::kMaxDepth;

// A program being built, with the offset of the token that opens the 257th level (nullopt when no
// level is that deep). Each level is opened where the next token is written: level(program) is
// called before a block's "{", before the first token of an initializer, and after the opener of a
// wrapper.
struct Program {
    std::string source;
    std::size_t levels = 0;
    std::optional<std::size_t> level_257 = std::nullopt;
};

// A level opens at the next token: call it before the token is written.
void level(Program& program) {
    ++program.levels;
    if (program.levels == kLimit + 1) {
        program.level_257 = program.source.size();
    }
}

// A function whose body is a block, and that has the given number of blocks in all, the body
// first. Each block opens one level, and the innermost is empty. The head is what comes before the
// first block: a test's head is its name.
[[nodiscard]] Program nested_blocks(std::size_t blocks, std::string_view head = "fn f() ") {
    Program program{.source = std::string{head}, .levels = 0, .level_257 = std::nullopt};
    for (std::size_t index = 0; index < blocks; ++index) {
        level(program);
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
    constexpr std::array<std::string_view, 3> kOpeners{"(", "[", "f("};
    constexpr std::array<std::string_view, 3> kClosers{")", "]", ")"};
    Program program{.source = "fn f() ", .levels = 0, .level_257 = std::nullopt};
    for (std::size_t index = 0; index < blocks; ++index) {
        level(program);
        program.source += "{ ";
    }
    program.source += "let a = ";
    level(program);
    for (std::size_t index = 0; index < wrappers; ++index) {
        program.source += kOpeners.at(index % kOpeners.size());
        level(program);
    }
    program.source += 'a';
    for (std::size_t index = wrappers; index > 0; --index) {
        program.source += kClosers.at((index - 1) % kClosers.size());
    }
    for (std::size_t index = 0; index < blocks; ++index) {
        program.source += " }";
    }
    return program;
}

// A function whose body is an expression after "=>": the body is one level, and each parenthesis
// around the name a is one more. The levels open where the body starts and after each parenthesis.
[[nodiscard]] Program arrow_body(std::size_t wrappers) {
    Program program{.source = "fn f() => ", .levels = 0, .level_257 = std::nullopt};
    level(program);
    for (std::size_t index = 0; index < wrappers; ++index) {
        program.source += '(';
        level(program);
    }
    program.source += 'a';
    program.source.append(wrappers, ')');
    return program;
}

// A function with the given number of blocks, whose innermost block holds `let a: T` where T is an
// array type of the given depth, the leaf u8 included. Each block is a level, and each type is one:
// a level opens where its "[" is written, and the leaf's where u8 is.
[[nodiscard]] Program annotated(std::size_t blocks, std::size_t depth) {
    Program program{.source = "fn f() ", .levels = 0, .level_257 = std::nullopt};
    for (std::size_t index = 0; index < blocks; ++index) {
        level(program);
        program.source += "{ ";
    }
    program.source += "let a: ";
    for (std::size_t index = 1; index < depth; ++index) {
        level(program);
        program.source += '[';
    }
    level(program);
    program.source += "u8";
    for (std::size_t index = 1; index < depth; ++index) {
        program.source += "; 1]";
    }
    // A binding needs its initializer. The type's levels are closed before it, so the literal is
    // one level under the blocks and does not reach the limit.
    program.source += " = 1";
    for (std::size_t index = 0; index < blocks; ++index) {
        program.source += " }";
    }
    return program;
}

// The one item of a program that parses with no diagnostic: a function, unless the test names the
// kind of its item.
template <typename Item = nex::FnId>
void expect_fits(const Program& program, std::string_view label) {
    SCOPED_TRACE(std::string{label});
    const Parsed parsed = parse_checked(program.source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_TRUE(
        std::holds_alternative<Item>(parsed.result.tree.decl(parsed.result.tree.items()[0]).data));
}

// The one diagnostic of a program that is too deep: NX0104 at the offset of its 257th level, on
// line 1, and the item is an error declaration.
// The diagnostic is NX0104 at the offset, on line 1 of the text.
void expect_nesting_error_at(const Parsed& parsed, std::size_t offset) {
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kNestingTooDeep);
    const nex::Span span = std::get<nex::Span>(diagnostic.primary);
    EXPECT_EQ(span.begin, offset);
    EXPECT_EQ(parsed.fixture.map.locate(parsed.fixture.id, span.begin).value().line, 1U);
}

// What the recovery from the 257th level leaves: the statement that holds the level, or the item.
enum class Recovered { statement, item };

// The error nodes of the tree: error declarations and error statements.
struct ErrorNodes {
    std::size_t declarations = 0;
    std::size_t statements = 0;
};

[[nodiscard]] ErrorNodes error_nodes_of(const nex::SyntaxTree& tree) {
    ErrorNodes found;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        found.declarations +=
            std::holds_alternative<nex::ErrorDecl>(tree.decl(nex::DeclId{.index = index}).data)
                ? 1U
                : 0U;
    }
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        found.statements +=
            std::holds_alternative<nex::ErrorStmt>(tree.stmt(nex::StmtId{.index = index}).data)
                ? 1U
                : 0U;
    }
    return found;
}

// The one diagnostic is NX0104 at the offset of the 257th level, and one error region holds it: an
// error statement of the block that is open there, or the error declaration of the item. The depth
// counter is back in balance, so the items that follow parse as they would alone.
void expect_stops_at_level_257(const Program& program, std::string_view label,
                               Recovered recovered = Recovered::statement, std::size_t items = 1) {
    SCOPED_TRACE(std::string{label});
    ASSERT_TRUE(program.level_257.has_value()) << "the program has no 257th level";
    const Parsed parsed = parse_checked(program.source);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    expect_nesting_error_at(parsed, *program.level_257);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
    EXPECT_EQ(parsed.result.tree.items().size(), items);
    const ErrorNodes nodes = error_nodes_of(parsed.result.tree);
    EXPECT_EQ(nodes.declarations, recovered == Recovered::item ? 1U : 0U);
    EXPECT_EQ(nodes.statements, recovered == Recovered::statement ? 1U : 0U);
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
    // The 257th block is skipped with the closing braces that match it, and the constant after the
    // function is an item of its own: the one diagnostic is the only one.
    Program program = nested_blocks(kLimit + 1);
    program.source += "\nconst d = 1";
    expect_stops_at_level_257(program, "257 blocks and a constant after them", Recovered::statement,
                              2);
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

TEST(StatementDepth, TheTestBodyAcceptsTheLimitAndRejectsOneMore) {
    // The body of a test is a block, so its blocks are levels like those of a function.
    expect_fits<nex::TestDecl>(nested_blocks(kLimit - 1, "test \"a\" "), "255 blocks in a test");
    expect_fits<nex::TestDecl>(nested_blocks(kLimit, "test \"a\" "), "256 blocks in a test");
    expect_stops_at_level_257(nested_blocks(kLimit + 1, "test \"a\" "), "257 blocks in a test");
}

TEST(StatementDepth, TheArrowBodyAcceptsTheLimitAndRejectsOneMore) {
    // The body is the first level: 255 levels are 254 parentheses after the body.
    expect_fits(arrow_body(kLimit - 2), "255 levels: a body and 254 parentheses");
    expect_fits(arrow_body(kLimit - 1), "256 levels: a body and 255 parentheses");
    // The body is no block, so the error is at the item: the whole function is one error
    // declaration.
    expect_stops_at_level_257(arrow_body(kLimit), "257 levels: a body and 256 parentheses",
                              Recovered::item);
}

TEST(StatementDepth, BlocksAndAnArrayAnnotationShareTheLimit) {
    // 100 blocks and a type of depth 156 make 256 levels: it fits. Its next level is the 257th.
    expect_fits(annotated(100, 156), "100 blocks and a type of depth 156");
    expect_stops_at_level_257(annotated(100, 157), "100 blocks and a type of depth 157");
    // 255 blocks and the type u8 make 256 levels, and a type of depth 2 makes 257.
    expect_fits(annotated(kLimit - 1, 1), "255 blocks and u8");
    expect_stops_at_level_257(annotated(kLimit - 1, 2), "255 blocks and a type of depth 2");
}

TEST(StatementDepth, MixedNestingAt100000LevelsIsOneNestingErrorAndNoCrash) {
    expect_stops_at_level_257(mixed(1, 100000), "one block and 100000 wrappers");
}

}  // namespace
