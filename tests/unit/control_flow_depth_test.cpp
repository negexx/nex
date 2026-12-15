// The depth limit of if, for, match, patterns and the block of a catch (slice 3, step 7), and the
// long chains that are not nesting. The counter is the one of the expressions, the types and the
// blocks (parser_depth.hpp): the 257th live guard reports one NX0104 at its first token, with no
// cascade, and the parse recovers (step 10b): in a function the statement that holds the level is
// one error statement and the function stays, in a constant the item is one error declaration.
//
// A nest is written by units. Each unit writes the tokens of one construct and opens the guards of
// those tokens in the order that the parser reaches them, so that the generator knows, as the
// parser does, how many guards are live at each token: a guard is live from its first token to the
// end of the construct, and a leaf (a name, a literal, a wildcard) opens and closes at once. The
// generator records the offset of the token that opens the 257th live guard, and the test checks
// the diagnostic against it. A table runs every nest at 255, 256, 257 and 100,000 levels. The
// 100,000-level tests are slow, as in the other depth tests.
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;

constexpr std::size_t kLimit = nex::kMaxDepth;

// A program being written, and the guards that its tokens open.
struct Nest {
    std::string source;
    std::size_t live = 0;
    std::size_t peak = 0;
    std::size_t over_at = std::string::npos;
    // What closes each open construct, innermost last: written in reverse at the end.
    std::vector<std::string_view> closers;
};

// The guard of the next token opens now: call it before the token is written.
void open_guard(Nest& nest) {
    ++nest.live;
    nest.peak = std::max(nest.peak, nest.live);
    if (nest.live == kLimit + 1 && nest.over_at == std::string::npos) {
        nest.over_at = nest.source.size();
    }
}

void close_guard(Nest& nest) { --nest.live; }

// A token that opens a guard and closes it at once.
void leaf(Nest& nest, std::string_view token) {
    open_guard(nest);
    nest.source += token;
    close_guard(nest);
}

// A token that opens a guard that stays live until the construct is closed.
void enter(Nest& nest, std::string_view token, std::string_view closer) {
    open_guard(nest);
    nest.source += token;
    nest.closers.push_back(closer);
}

void put(Nest& nest, std::string_view text) { nest.source += text; }

// Closes every open construct, innermost first.
void finish(Nest& nest) {
    for (const std::string_view closer : std::views::reverse(nest.closers)) {
        nest.source += closer;
        close_guard(nest);
    }
    nest.closers.clear();
}

// One construct of a nest. The cost is the number of live guards that it leaves open.
using Unit = void (*)(Nest&);

// `{ ` for a block statement.
void block_unit(Nest& nest) { enter(nest, "{ ", "} "); }

// `if a { <next> }`: the condition is a leaf, the block stays open.
void if_unit(Nest& nest) {
    put(nest, "if ");
    leaf(nest, "a");
    put(nest, " ");
    enter(nest, "{ ", "} ");
}

// `if a { } else if a { <next> }`: the first block and the first condition are siblings of the
// block that holds the next unit.
void else_if_unit(Nest& nest) {
    put(nest, "if ");
    leaf(nest, "a");
    put(nest, " ");
    leaf(nest, "{ } ");
    put(nest, "else if ");
    leaf(nest, "a");
    put(nest, " ");
    enter(nest, "{ ", "} ");
}

// `if a { } else { <next> }`.
void else_unit(Nest& nest) {
    put(nest, "if ");
    leaf(nest, "a");
    put(nest, " ");
    leaf(nest, "{ } ");
    put(nest, "else ");
    enter(nest, "{ ", "} ");
}

// `for i in 0..n { <next> }`.
void for_unit(Nest& nest) {
    put(nest, "for i in ");
    leaf(nest, "0");
    put(nest, "..");
    leaf(nest, "n");
    put(nest, " ");
    enter(nest, "{ ", "} ");
}

// `match a { _ => { <next> } }` as a statement: the match is an expression (a guard that stays
// open) and the arm block is a block (a second one). Two levels.
void match_block_unit(Nest& nest) {
    enter(nest, "match ", "} ");
    leaf(nest, "a");
    put(nest, " { ");
    leaf(nest, "_");
    put(nest, " => ");
    enter(nest, "{ ", "} ");
}

// `const c = x catch { <next> }`: the initializer is an expression, the handler a block. Two
// levels.
void const_catch_unit(Nest& nest) {
    put(nest, "const c = ");
    enter(nest, "x ", "");
    put(nest, "catch ");
    enter(nest, "{ ", "} ");
}

// What each unit leaves open.
struct UnitKind {
    Unit write;
    std::size_t cost;
};

constexpr std::array kStatementUnits{
    UnitKind{.write = if_unit, .cost = 1},          UnitKind{.write = for_unit, .cost = 1},
    UnitKind{.write = match_block_unit, .cost = 2}, UnitKind{.write = const_catch_unit, .cost = 2},
    UnitKind{.write = else_if_unit, .cost = 1},     UnitKind{.write = else_unit, .cost = 1},
    UnitKind{.write = block_unit, .cost = 1},
};

// The body of a function that has the given number of live guards at its innermost block, the body
// block included, written from the units: the units are used in turn, and a unit that costs more
// than what is left is replaced by an if. A kind with one unit repeats it.
[[nodiscard]] Nest statements_nest(std::size_t levels, std::span<const UnitKind> units) {
    Nest nest;
    put(nest, "fn f() ");
    enter(nest, "{ ", "} ");
    std::size_t turn = 0;
    while (nest.live < levels) {
        UnitKind chosen = units[turn % units.size()];
        if (chosen.cost > levels - nest.live) {
            chosen = UnitKind{.write = if_unit, .cost = 1};
        }
        chosen.write(nest);
        ++turn;
    }
    finish(nest);
    return nest;
}

[[nodiscard]] Nest if_chain_nest(std::size_t levels) {
    constexpr std::array kUnits{
        UnitKind{.write = if_unit, .cost = 1},
        UnitKind{.write = else_if_unit, .cost = 1},
        UnitKind{.write = else_unit, .cost = 1},
    };
    return statements_nest(levels, kUnits);
}

[[nodiscard]] Nest block_nest(std::size_t levels) {
    constexpr std::array kUnits{UnitKind{.write = block_unit, .cost = 1}};
    return statements_nest(levels, kUnits);
}

[[nodiscard]] Nest mixed_nest(std::size_t levels) {
    return statements_nest(levels, kStatementUnits);
}

// `const c = match a { _ => match a { _ => ... 1 } }`: each match is the body of the arm before it,
// so each is one level (an expression), and the innermost body is a leaf one level deeper.
[[nodiscard]] Nest match_arm_nest(std::size_t levels) {
    Nest nest;
    put(nest, "const c = ");
    while (nest.live + 1 < levels) {
        enter(nest, "match ", "} ");
        leaf(nest, "a");
        put(nest, " { ");
        leaf(nest, "_");
        put(nest, " => ");
    }
    leaf(nest, "1");
    finish(nest);
    return nest;
}

// `const c = match a { .b(.b(... _)) => 1 }`: the match is a level, and a pattern of depth k, the
// leaf included, is k levels. The head and the body are leaves at the level after the match.
[[nodiscard]] Nest pattern_nest(std::size_t levels) {
    Nest nest;
    put(nest, "const c = ");
    open_guard(nest);
    put(nest, "match ");
    leaf(nest, "a");
    put(nest, " { ");
    while (nest.live + 1 < levels) {
        enter(nest, ".b(", ") ");
    }
    leaf(nest, "_");
    finish(nest);
    put(nest, "=> ");
    leaf(nest, "1");
    put(nest, " }");
    return nest;
}

// ----- the table -----

using Builder = Nest (*)(std::size_t);

struct Shape {
    std::string_view name;
    Builder build;
    // True when the item is a constant, and a function otherwise.
    bool constant;
};

constexpr std::array kShapes{
    Shape{.name = "if and else if", .build = if_chain_nest, .constant = false},
    Shape{.name = "blocks", .build = block_nest, .constant = false},
    Shape{.name = "mixed", .build = mixed_nest, .constant = false},
    Shape{.name = "match arms", .build = match_arm_nest, .constant = true},
    Shape{.name = "patterns", .build = pattern_nest, .constant = true},
};

// The error declarations and the error statements of the tree.
[[nodiscard]] std::size_t count_error_decls(const nex::SyntaxTree& tree) {
    std::size_t found = 0;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        if (std::holds_alternative<nex::ErrorDecl>(tree.decl(nex::DeclId{.index = index}).data)) {
            ++found;
        }
    }
    return found;
}

[[nodiscard]] std::size_t count_error_stmts(const nex::SyntaxTree& tree) {
    std::size_t found = 0;
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        if (std::holds_alternative<nex::ErrorStmt>(tree.stmt(nex::StmtId{.index = index}).data)) {
            ++found;
        }
    }
    return found;
}

// The one error node of a nest that is too deep: the declaration of a constant, or a statement.
void expect_one_error_node(const nex::SyntaxTree& tree, bool constant) {
    EXPECT_EQ(count_error_decls(tree), constant ? 1U : 0U);
    EXPECT_EQ(count_error_stmts(tree), constant ? 0U : 1U);
}

// The one diagnostic of a nest that is too deep: NX0104 at the offset of its 257th guard, on line
// 1. One error region holds it: an error statement in the function that holds the nest, or the
// error declaration of the constant.
void expect_too_deep(const Parsed& parsed, const Nest& nest, bool constant) {
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kNestingTooDeep);
    const nex::Span span = std::get<nex::Span>(diagnostic.primary);
    EXPECT_EQ(span.begin, nest.over_at);
    EXPECT_EQ(parsed.fixture.map.locate(parsed.fixture.id, span.begin).value().line, 1U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    expect_one_error_node(parsed.result.tree, constant);
}

// The nest parses with no diagnostic, and its one item is a function or a constant.
void expect_fits(const Parsed& parsed, bool constant) {
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    const nex::DeclData& data = parsed.result.tree.decl(parsed.result.tree.items()[0]).data;
    EXPECT_EQ(std::holds_alternative<nex::ConstDecl>(data), constant);
    EXPECT_EQ(std::holds_alternative<nex::FnId>(data), !constant);
}

// One shape at one number of levels: the nest has that peak, and it fits up to 256.
void expect_shape_at(const Shape& shape, std::size_t levels) {
    SCOPED_TRACE(std::string{shape.name} + " at " + std::to_string(levels));
    const Nest nest = shape.build(levels);
    ASSERT_EQ(nest.peak, levels);
    const Parsed parsed = parse_checked(nest.source);
    if (levels <= kLimit) {
        EXPECT_EQ(nest.over_at, std::string::npos);
        expect_fits(parsed, shape.constant);
    } else {
        ASSERT_NE(nest.over_at, std::string::npos);
        expect_too_deep(parsed, nest, shape.constant);
    }
}

TEST(ControlFlowDepth, TheLimitIsTheOneOfTheGuard) { EXPECT_EQ(kLimit, 256U); }

TEST(ControlFlowDepth, EveryNestAccepts255And256LevelsAndRejectsTheNext) {
    for (const Shape& shape : kShapes) {
        expect_shape_at(shape, kLimit - 1);
        expect_shape_at(shape, kLimit);
        expect_shape_at(shape, kLimit + 1);
    }
}

TEST(ControlFlowDepth, EveryNestAt100000LevelsIsOneNestingErrorAndNoCrash) {
    for (const Shape& shape : kShapes) {
        expect_shape_at(shape, 100000);
    }
}

// ----- the construct that is a loop is no level -----

// `a catch { } catch { } ...`: each catch closes at its block, so a chain is a loop and the blocks
// are siblings.
TEST(ControlFlowDepth, ALongChainOfCatchBlocksIsNoNesting) {
    std::string source = "const c = x";
    for (std::size_t index = 0; index < 100000; ++index) {
        source += " catch { }";
    }
    const Parsed parsed = parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
}

// 100,000 arms in a match: a list, so no levels, and each arm is a sibling.
TEST(ControlFlowDepth, AMatchOfOneHundredThousandArmsParses) {
    std::string source = "const c = match a {\n";
    for (std::size_t index = 0; index < 100000; ++index) {
        source += "    _ => 1\n";
    }
    source += "}\n";
    const Parsed parsed = parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    const auto& constant =
        std::get<nex::ConstDecl>(parsed.result.tree.decl(parsed.result.tree.items()[0]).data);
    const auto& match = std::get<nex::Match>(parsed.result.tree.expr(constant.init).data);
    EXPECT_EQ(parsed.result.tree.list(match.arms).size(), 100000U);
}

// 100,000 patterns in the payload of one case: a list too.
TEST(ControlFlowDepth, ACasePatternOfOneHundredThousandPayloadsParses) {
    std::string source = "const c = match a { .b(_";
    for (std::size_t index = 1; index < 100000; ++index) {
        source += ", _";
    }
    source += ") => 1 }\n";
    const Parsed parsed = parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
}

// The statements of the body of the one function of a tree.
[[nodiscard]] std::span<const nex::StmtId> body_statements(const nex::SyntaxTree& tree) {
    const nex::FnDecl& fn = tree.fn(std::get<nex::FnId>(tree.decl(tree.items()[0]).data));
    const auto& body = std::get<nex::BlockStmt>(tree.stmt(std::get<nex::StmtId>(fn.body)).data);
    return tree.list(body.statements);
}

// The ifs of a chain of else, from the first, and the statement that ends it.
struct ElseChain {
    std::size_t ifs = 0;
    std::optional<nex::StmtId> last;
};

[[nodiscard]] ElseChain follow_else(const nex::SyntaxTree& tree, nex::StmtId first) {
    ElseChain chain{.ifs = 0, .last = first};
    while (chain.last.has_value() && std::holds_alternative<nex::If>(tree.stmt(*chain.last).data)) {
        ++chain.ifs;
        chain.last = std::get<nex::If>(tree.stmt(*chain.last).data).else_branch;
    }
    return chain;
}

// A chain of 100,000 else if: a loop, so it is no nesting; the tree is a chain of ifs, each the
// else of the one before, and the last else is a block.
TEST(ControlFlowDepth, AChainOfOneHundredThousandElseIfParses) {
    std::string source = "fn f() {\n    if a { }";
    for (std::size_t index = 1; index < 100000; ++index) {
        source += " else if a { }";
    }
    source += " else { }\n}\n";
    const Parsed parsed = parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    const nex::SyntaxTree& tree = parsed.result.tree;
    ASSERT_EQ(body_statements(tree).size(), 1U);
    const ElseChain chain = follow_else(tree, body_statements(tree).front());
    EXPECT_EQ(chain.ifs, 100000U);
    ASSERT_TRUE(chain.last.has_value());
    EXPECT_TRUE(std::holds_alternative<nex::BlockStmt>(tree.stmt(*chain.last).data));
}

// A block of 100,000 statements of every kind: a list, so no levels.
TEST(ControlFlowDepth, ABlockOfOneHundredThousandStatementsParses) {
    constexpr std::array<std::string_view, 4> kStatements{
        "    if a { } else { }\n",
        "    for i in 0..n { }\n",
        "    match a { _ => 1 }\n",
        "    save()\n",
    };
    std::string source = "fn f() {\n";
    for (std::size_t index = 0; index < 100000; ++index) {
        source += kStatements.at(index % kStatements.size());
    }
    source += "}\n";
    const Parsed parsed = parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(body_statements(parsed.result.tree).size(), 100000U);
}

}  // namespace
