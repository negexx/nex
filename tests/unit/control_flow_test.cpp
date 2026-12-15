// Control flow (slice 3, step 7): if, for, match, patterns, a catch with a block, and the head
// restriction. Each accepted program parses with no diagnostic and has the given number of items.
// Each rejected one has exactly one diagnostic: its code and message, at the offset of a needle of
// the program, on that offset's line. Every program is checked in the four forms of the text: LF or
// CR LF, with or without a byte order mark. The grammar is in the reference, Statements and
// Expressions (if_stmt, for_stmt, match_expr, arm, pattern, case_pattern, catch_expr).
#include "expression_tools.hpp"
#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"
#include "program_rows.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace {

using nex_test::Accepted;
using nex_test::expect_accepted;
using nex_test::expect_malformed_token_twice;
using nex_test::expect_rejected;
using nex_test::in_body;
using nex_test::kNx0102;
using nex_test::kNx0103;
using nex_test::kNx0103Message;
using nex_test::Rejected;

// A rejected statement of one function: NX0102, with the message, at the occurrence of the needle.
[[nodiscard]] Rejected syntax_error(std::string_view statement, std::string_view needle,
                                    std::size_t occurrence, std::string_view message) {
    return Rejected{.program = in_body(statement),
                    .needle = needle,
                    .occurrence = occurrence,
                    .items = 1,
                    .code = kNx0102,
                    .message = message};
}

// A rejected statement that is no call (NX0103), at the occurrence of the needle.
[[nodiscard]] Rejected not_a_call(std::string_view statement, std::string_view needle) {
    return Rejected{.program = in_body(statement),
                    .needle = needle,
                    .occurrence = 0,
                    .items = 1,
                    .code = kNx0103,
                    .message = kNx0103Message};
}

// Every statement is accepted in the body of a function, as the one item.
void expect_all_accepted(std::span<const std::string_view> statements) {
    for (const std::string_view statement : statements) {
        expect_accepted(Accepted{.program = in_body(statement), .items = 1});
    }
}

void expect_all_rejected(std::span<const Rejected> rows) {
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// ----- if -----

TEST(ControlFlowIf, AcceptedForms) {
    const auto statements = std::to_array<std::string_view>({
        "if a { }",
        "if a { } else { }",
        "if a { } else if b { }",
        "if a { } else if b { } else { }",
        "if a { } else if b { } else if c { } else { }",
        "if (a) { }",
        "if a == b && c || d { f() }",
        "if a {\n        f()\n    } else {\n        g()\n    }",
        "if a {\n        f()\n    } else if b {\n        g()\n    }",
        "if a { if b { } else { } } else { if c { } }",
        "if a { const p = Point { x: 1 } }",
        "if a { } else { const p = Point { x: 1 } }",
        "if x catch { f() } { }",
        "if x catch |e| { f(e) } == y { }",
    });
    expect_all_accepted(statements);
}

// The reference's example, a chain of if and else if with a final else.
TEST(ControlFlowIf, TheReferenceExample) {
    expect_accepted(Accepted{.program = "fn f() {\n"
                                        "    if count > 0 {\n"
                                        "        f()\n"
                                        "    } else if count == 0 {\n"
                                        "        f()\n"
                                        "    } else {\n"
                                        "        f()\n"
                                        "    }\n"
                                        "}\n",
                             .items = 1});
}

TEST(ControlFlowIf, RejectedForms) {
    const std::array rows{
        syntax_error("if { }", "{ }", 0, "expected an expression, found `{`"),
        syntax_error("if a b { }", "b", 0, "expected `{`, found a name"),
        syntax_error("if a { } else x", "x", 0, "expected `if` or `{`, found a name"),
        syntax_error("if a { } else\n}", "}", 1, "expected `if` or `{`, found `}`"),
        syntax_error("if a { } else if { }", "{ }", 1, "expected an expression, found `{`"),
        // A line break before else ends the statement, and an else cannot begin one.
        syntax_error("if a { }\n    else { }", "else", 0, "expected an expression, found `else`"),
        syntax_error("if a { } else { } else { }", "else", 1,
                     "expected a line break or `}`, found `else`"),
        // An if is a statement and no expression.
        syntax_error("const y = if a { 1 } else { 2 }", "if", 0,
                     "expected an expression, found `if`"),
        syntax_error("return if a { }", "if", 0, "expected an expression, found `if`"),
        syntax_error("f(if a { })", "if", 0, "expected an expression, found `if`"),
    };
    expect_all_rejected(rows);
}

// ----- for -----

TEST(ControlFlowFor, AcceptedForms) {
    const auto statements = std::to_array<std::string_view>({
        "for i in 0..n { }",
        "for _ in 0..n { }",
        "for i in a + 1..b * 2 { f(i) }",
        "for i in f(Point { x: 1 })..g() { }",
        "for i in [Point { x: 1 }][0].x..n { }",
        "for i in 0..n { for j in 0..i { } }",
        "for i in 0..n {\n        f(i)\n    }",
        "for i in (Point { x: 1 }).x..(Point { x: 2 }).x { }",
    });
    expect_all_accepted(statements);
}

TEST(ControlFlowFor, RejectedForms) {
    const std::array rows{
        syntax_error("for in 0..n { }", "in", 0, "expected a name or `_`, found `in`"),
        syntax_error("for i x..n { }", "x", 0, "expected `in`, found a name"),
        syntax_error("for i in 0 n { }", "n { }", 0, "expected `..`, found a name"),
        syntax_error("for i in 0..n x { }", "x", 0, "expected `{`, found a name"),
        syntax_error("for i in 0..{ }", "{ }", 0, "expected an expression, found `{`"),
        syntax_error("for i in 0..n", "}", 0, "expected `{`, found `}`"),
        // The head restriction: a struct literal in either bound is the end of the bound.
        syntax_error("for i in Point { x: 1 }..n { }", "{ x", 0, "expected `..`, found `{`"),
        syntax_error("for i in 0..Point { x: 1 } { }", ":", 0,
                     "expected a line break or `}`, found `:`"),
    };
    expect_all_rejected(rows);
}

// ----- match -----

TEST(ControlFlowMatch, AcceptedForms) {
    const auto statements = std::to_array<std::string_view>({
        "match x { }",
        "match x { _ => 1 }",
        "match x { .a => 1, .b => 2 }",
        "match x { .a => 1, .b => 2, }",
        "match x {\n        .a => 1\n        .b => 2\n    }",
        "match x {\n        .a => 1,\n        .b => 2,\n    }",
        "match x {\n        .a => 1,\n        .b => 2\n    }",
        "match x { .a => { f() }, .b => 2 }",
        "match x {\n        .a => {\n            f()\n        }\n        .b => 2\n    }",
        "match x { .a => { }, .b => { } }",
        "match x { .a => Point { x: 1 } }",
        "match x { .a => y catch 0 }",
        "match x { .a => y catch { f() } }",
        "match x {\n        .a => y catch {\n            f()\n        }\n        _ => 2\n    }",
        "match x {\n        .a => match y {\n            .b => 1\n        }\n        _ => 2\n    }",
        "match f(Point { x: 1 }) { _ => 1 }",
        "match x catch { fallback() } {\n        .a => 1\n    }",
        "match x catch |e| { fallback(e) } {\n        .a => 1\n    }",
        "match match x { .a => y, _ => z } { .b => 1 }",
        "match x {\n        .a => {\n            return\n        }\n        .b => 2\n    }",
        "match x {\n        .a => {\n            return .b\n        }\n        .b => 2\n    }",
        "match x { .a => f(match y { _ => 1 }) }",
        "match x { .a => f(match y { _ => 1 }, 2) }",
    });
    expect_all_accepted(statements);
}

// The reference's example of a match that is the value of a constant, and one that returns.
TEST(ControlFlowMatch, ValuesAndReturns) {
    const auto statements = std::to_array<std::string_view>({
        "const v = match x { .a => 1, _ => 2 }",
        "let v = match x {\n        .ok(n) => n\n        .err(_) => 0\n    }",
        "return match r {\n        .a =>\n            .some(1)\n        .b => .none\n    }",
        "const v = match x { .a => 1 }?",
        "const v = match x { .a => 1 } catch 0",
        "f(match x { .a => 1 }, 2)",
        "const v = [match x { .a => 1 }]",
        "const v = match x { .a => 1 }.len",
    });
    expect_all_accepted(statements);
}

// The reference lists a match as an expression statement, and no other form of it.
TEST(ControlFlowMatch, ABareMatchIsAnExpressionStatementAndNothingAfterItIs) {
    const std::array rows{
        not_a_call("match x { _ => 1 }?", "match"),
        not_a_call("match x { _ => 1 } catch 0", "match"),
        not_a_call("match x { _ => 1 }.len", "match"),
        not_a_call("match x { _ => 1 }[0]", "match"),
        not_a_call("(match x { _ => 1 })", "(match"),
    };
    expect_all_rejected(rows);
}

TEST(ControlFlowMatch, RejectedForms) {
    const std::array rows{
        syntax_error("match x { .a b }", "b", 0, "expected `=>`, found a name"),
        syntax_error("match x { .a => }", "}", 0, "expected an expression, found `}`"),
        syntax_error("match x { => 1 }", "=>", 0, "expected a pattern, found `=>`"),
        syntax_error("match { .a => 1 }", "{ .a", 0, "expected an expression, found `{`"),
        // `1 .b` is a member read of 1, so the second arrow is what cannot follow the arm.
        syntax_error("match x { .a => 1 .b => 2 }", "=>", 1,
                     "expected `,`, a line break or `}`, found `=>`"),
        syntax_error("match x { .a => 1 _ => 2 }", "_", 0,
                     "expected `,`, a line break or `}`, found `_`"),
        syntax_error("match x { .a => 1, , }", ", }", 0, "expected a pattern, found `,`"),
        syntax_error("match x { .a => { } .b => 2 }", ".b", 0,
                     "expected `,`, a line break or `}`, found `.`"),
        // The head restriction: a struct literal is the end of the head.
        syntax_error("match Point { x: 1 } { _ => 1 }", ":", 0, "expected `=>`, found `:`"),
    };
    expect_all_rejected(rows);
}

// ----- patterns -----

TEST(ControlFlowPatterns, AcceptedForms) {
    const auto patterns = std::to_array<std::string_view>({
        "_",
        "x",
        ".a",
        ".a()",
        ".a(_)",
        ".a(x)",
        ".a(x,)",
        ".a(x, y)",
        ".a(x, y,)",
        ".a(.b)",
        ".a(.b(c))",
        ".a(.b(.c(d, _), e), _)",
        "T.a",
        "T.a()",
        "T.a(x)",
        "a.b.c",
        "a.b.c(x, .d)",
        "E.ok(_, .z)",
    });
    for (const std::string_view pattern : patterns) {
        expect_accepted(Accepted{.program = "fn host() {\n    match x { " + std::string{pattern} +
                                            " => 1 }\n}\n",
                                 .items = 1});
    }
}

TEST(ControlFlowPatterns, RejectedForms) {
    const std::array rows{
        syntax_error("match x { .a(b c) => 1 }", "c)", 0, "expected `,` or `)`, found a name"),
        syntax_error("match x { .a( => 1 }", "=>", 0, "expected a pattern, found `=>`"),
        syntax_error("match x { .a(,) => 1 }", ",", 0, "expected a pattern, found `,`"),
        syntax_error("match x { .a(x,, y) => 1 }", ", y", 0, "expected a pattern, found `,`"),
        syntax_error("match x { . => 1 }", "=>", 0, "expected a name, found `=>`"),
        syntax_error("match x { .a.b => 1 }", ".b", 0, "expected `=>`, found `.`"),
        syntax_error("match x { a. => 1 }", "=>", 0, "expected a name, found `=>`"),
        syntax_error("match x { 1 => 1 }", "1", 0, "expected a pattern, found a literal"),
        syntax_error("match x { .a(x => 1 }", "=>", 0, "expected `,` or `)`, found `=>`"),
        syntax_error("match x { self => 1 }", "self", 0, "expected a pattern, found `self`"),
    };
    expect_all_rejected(rows);
}

// ----- catch with a block -----

TEST(ControlFlowCatchBlock, AcceptedForms) {
    const auto statements = std::to_array<std::string_view>({
        "const a = x catch { fallback() }",
        "const a = x catch |e| { log(e) }",
        "const a = x catch {\n        fallback()\n    }",
        "const a = (x catch { fallback() }) + 1",
        "const a = x catch { f() } catch { g() }",
        "const a = x catch { f() } catch 0",
        "const a = x catch { f() } == 1",
        "const a = x catch { f() } != y catch { g() }",
        "const a = x catch { f() } < 1 + 2",
        "const a = x catch { f() } && y",
        "const a = x catch { f() } || y && z",
        "const a = 1 + x catch { f() }",
        "const a = 1 + x catch |e| { f(e) } == 2",
        "f(x catch { g() }, 2)",
        "const a = [x catch { g() }, y]",
        "const a = x catch { g() }\n    const b = 1",
        "save() catch { f() }",
        "save()? catch { f() }",
        "const a = x catch 0 + 1",
        "const a = x catch { const p = Point { x: 1 } }",
    });
    expect_all_accepted(statements);
}

// A catch with a block closes where the block does: a sum cannot follow it, and neither can a
// call, an index, a member or a ? (nothing continues the block), so each is the error of the
// construct that holds the catch.
TEST(ControlFlowCatchBlock, ArithmeticAfterTheBlockIsRejectedAtTheOperator) {
    const std::array<std::string_view, 5> operators{"+", "-", "*", "/", "%"};
    for (const std::string_view op : operators) {
        const std::string message =
            "expected `catch`, a comparison, `&&`, `||` or the end of the expression, found `" +
            std::string{op} + "`";
        const std::array<std::string, 3> statements{
            "x catch { f() } " + std::string{op} + " 1",
            "x catch |e| { g(e) } " + std::string{op} + " 1",
            "const a = x catch { f() } " + std::string{op} + " 1",
        };
        for (const std::string& statement : statements) {
            expect_rejected(syntax_error(statement, op, 0, message));
        }
    }
}

// The line of the operator is the line of the diagnostic, wherever the block starts and ends.
TEST(ControlFlowCatchBlock, TheOperatorAfterAMultiLineBlockIsReportedOnItsOwnLine) {
    expect_rejected(syntax_error("x catch {\n        f()\n    } + 1", "+", 0,
                                 "expected `catch`, a comparison, `&&`, `||` or the end of the "
                                 "expression, found `+`"));
}

TEST(ControlFlowCatchBlock, NothingContinuesTheBlock) {
    const std::array rows{
        syntax_error("const a = x catch { f() }.m", ".m", 0,
                     "expected a line break or `}`, found `.`"),
        syntax_error("const a = x catch { f() }(1)", "(1)", 0,
                     "expected a line break or `}`, found `(`"),
        syntax_error("const a = x catch { f() }[0]", "[0]", 0,
                     "expected a line break or `}`, found `[`"),
        syntax_error("const a = x catch { f() }?", "?", 0,
                     "expected a line break or `}`, found `?`"),
        syntax_error("const a = x catch |e| { f(e) }.m", ".m", 0,
                     "expected a line break or `}`, found `.`"),
        syntax_error("f(x catch { g() } + 1)", "+", 0,
                     "expected `catch`, a comparison, `&&`, `||` or the end of the expression, "
                     "found `+`"),
        syntax_error("f(x catch { g() }.m)", ".m", 0, "expected `,` or `)`, found `.`"),
        // A block is no operand of an operator: after a + the "{" is not an expression.
        syntax_error("const a = 1 + { f() }", "{ f", 0, "expected an expression, found `{`"),
        syntax_error("const a = x catch", "}", 0, "expected an expression, found `}`"),
    };
    expect_all_rejected(rows);
}

// ----- the tree -----

// The tree of one program with every node of step 7: an if with an else if and an else, a for with
// a wildcard and one with a name, and a match whose arms hold each pattern, a block, a catch with a
// block, and a constant with a catch with a block. The dump was read against the source: the spans
// of the chain of ifs end at the last block of the chain, a case with parentheses and no patterns
// is `payload=0` and a case with none is `payload=none`, and a leading dot is the dot in the path.
TEST(ControlFlowTree, TheTreeOfEveryNodeIsItsGoldenDump) {
    const nex_test::Parsed parsed =
        nex_test::parse_checked("fn f() {\n"
                                "    if a == b {\n"
                                "        g()\n"
                                "    } else if c {\n"
                                "    } else {\n"
                                "        for _ in 0..n {\n"
                                "        }\n"
                                "    }\n"
                                "    for i in 0..n {\n"
                                "        h(i)\n"
                                "    }\n"
                                "    match x {\n"
                                "        _ => 1\n"
                                "        y => 2,\n"
                                "        .a => 3\n"
                                "        .b() => 4\n"
                                "        .c(_, z) => 5\n"
                                "        T.d(.e(w)) => { g() }\n"
                                "        p.q.r => v catch |e| { g(e) }\n"
                                "    }\n"
                                "    const w = x catch { g() }\n"
                                "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value()),
        R"golden(tree file=0:1 items=1 decls=1 stmts=20 exprs=34 types=0 patterns=11
decl #0 FnDecl 0..353 pub=false name=f@3..4 generics=[] params=[] body=block
  stmt #19 BlockStmt 7..353 statements=4
    stmt #7 If 13..107
      expr #2 Binary 16..22 op===
        expr #0 PathExpr 16..17 path=[a@16..17]
        expr #1 PathExpr 21..22 path=[b@21..22]
      stmt #1 BlockStmt 23..42 statements=1
        stmt #0 ExprStmt 33..36
          expr #4 Call 33..36 args=0
            expr #3 PathExpr 33..34 path=[g@33..34]
      stmt #6 If 48..107
        expr #5 PathExpr 51..52 path=[c@51..52]
        stmt #2 BlockStmt 53..60 statements=0
        stmt #5 BlockStmt 66..107 statements=1
          stmt #4 For 76..101 binding=_
            expr #6 Literal 85..86 kind=integer spelling="0"
            expr #7 PathExpr 88..89 path=[n@88..89]
            stmt #3 BlockStmt 90..101 statements=0
    stmt #10 For 112..146 binding=i@116..117
      expr #8 Literal 121..122 kind=integer spelling="0"
      expr #9 PathExpr 124..125 path=[n@124..125]
      stmt #9 BlockStmt 126..146 statements=1
        stmt #8 ExprStmt 136..140
          expr #12 Call 136..140 args=1
            expr #10 PathExpr 136..137 path=[h@136..137]
            expr #11 PathExpr 138..139 path=[i@138..139]
    stmt #15 ExprStmt 151..321
      expr #28 Match 151..321 arms=7
        expr #13 PathExpr 157..158 path=[x@157..158]
        pattern #0 WildcardPattern 169..170
        expr #14 Literal 174..175 kind=integer spelling="1"
        pattern #1 BindingPattern 184..185 name=y@184..185
        expr #15 Literal 189..190 kind=integer spelling="2"
        pattern #2 CasePattern 200..202 path=.[a@201..202] payload=none
        expr #16 Literal 206..207 kind=integer spelling="3"
        pattern #3 CasePattern 216..220 path=.[b@217..218] payload=0
        expr #17 Literal 224..225 kind=integer spelling="4"
        pattern #6 CasePattern 234..242 path=.[c@235..236] payload=2
          pattern #4 WildcardPattern 237..238
          pattern #5 BindingPattern 240..241 name=z@240..241
        expr #18 Literal 246..247 kind=integer spelling="5"
        pattern #9 CasePattern 256..266 path=[T@256..257,d@258..259] payload=1
          pattern #8 CasePattern 260..265 path=.[e@261..262] payload=1
            pattern #7 BindingPattern 263..264 name=w@263..264
        expr #21 BlockExpr 270..277
          stmt #12 BlockStmt 270..277 statements=1
            stmt #11 ExprStmt 272..275
              expr #20 Call 272..275 args=0
                expr #19 PathExpr 272..273 path=[g@272..273]
        pattern #10 CasePattern 286..291 path=[p@286..287,q@288..289,r@290..291] payload=none
        expr #27 CatchExpr 295..315 capture=e@304..305
          expr #22 PathExpr 295..296 path=[v@295..296]
          expr #26 BlockExpr 307..315
            stmt #14 BlockStmt 307..315 statements=1
              stmt #13 ExprStmt 309..313
                expr #25 Call 309..313 args=1
                  expr #23 PathExpr 309..310 path=[g@309..310]
                  expr #24 PathExpr 311..312 path=[e@311..312]
    stmt #18 ConstStmt 326..351 name=w@332..333
      expr #33 CatchExpr 336..351 capture=none
        expr #29 PathExpr 336..337 path=[x@336..337]
        expr #32 BlockExpr 344..351
          stmt #17 BlockStmt 344..351 statements=1
            stmt #16 ExprStmt 346..349
              expr #31 Call 346..349 args=0
                expr #30 PathExpr 346..347 path=[g@346..347]
)golden");
}

// An expression and the text that its tree must have (the format is in expression_tools.hpp).
struct Shape {
    std::string_view expression;
    std::string_view text;
};

// The text of the tree of the expression, which parses with no diagnostic.
[[nodiscard]] std::string shape_of(std::string_view expression) {
    const nex_test::ParsedExpression parsed = nex_test::parse_expression_text(expression);
    EXPECT_TRUE(parsed.parsed.result.diagnostics.empty()) << expression;
    return nex_test::ExpressionText{
        parsed.parsed.result.tree, parsed.parsed.fixture.map.text(parsed.parsed.fixture.id).value(),
        true}
        .write(parsed.root);
}

// A catch with a block is the whole of its handler: what follows the block is outside the catch,
// and the catch is still looser than a sum and tighter than a comparison.
TEST(ControlFlowTree, ACatchWithABlockBindsLikeACatch) {
    const std::array shapes{
        Shape{.expression = "x catch { f() }", .text = "(catch x (block 1))"},
        Shape{.expression = "x catch |e| { f(e) }", .text = "(catch x |e| (block 1))"},
        Shape{.expression = "x catch { f() } == 1", .text = "(== (catch x (block 1)) 1)"},
        Shape{.expression = "x catch { f() } && y", .text = "(&& (catch x (block 1)) y)"},
        Shape{.expression = "x catch { f() } || y && z",
              .text = "(|| (catch x (block 1)) (&& y z))"},
        Shape{.expression = "x catch { f() } catch 0", .text = "(catch (catch x (block 1)) 0)"},
        Shape{.expression = "1 + x catch { f() }", .text = "(catch (+ 1 x) (block 1))"},
        Shape{.expression = "x catch { f() } < 1 + 2", .text = "(< (catch x (block 1)) (+ 1 2))"},
        // A catch with a block under a pending comparison or conjunction closes at its block.
        Shape{.expression = "a < b catch { f() }", .text = "(< a (catch b (block 1)))"},
        Shape{.expression = "a && b catch { f() } || c",
              .text = "(|| (&& a (catch b (block 1))) c)"},
        Shape{.expression = "(x catch { f() }) + 1", .text = "(+ (paren (catch x (block 1))) 1)"},
        Shape{.expression = "x catch 0 + 1", .text = "(catch x (+ 0 1))"},
    };
    for (const Shape& shape : shapes) {
        EXPECT_EQ(shape_of(shape.expression), shape.text) << shape.expression;
    }
}

TEST(ControlFlowTree, AMatchAndItsPatternsHaveTheShapeOfTheirText) {
    const std::array shapes{
        Shape{.expression = "match x { }", .text = "(match x)"},
        Shape{.expression = "match x { _ => 1, y => 2 }", .text = "(match x (arm _ 1) (arm y 2))"},
        Shape{.expression = "match x { .a => 1, .b() => 2, .c(y, _) => 3 }",
              .text = "(match x (arm (case .a) 1) (arm (case .b ()) 2) (arm (case .c y _) 3))"},
        Shape{.expression = "match x { T.a => 1, p.q.r(.s(t)) => { } }",
              .text = "(match x (arm (case T.a) 1) (arm (case p.q.r (case .s t)) (block 0)))"},
        Shape{.expression = "match f(a) { _ => 1 } + 1",
              .text = "(+ (match (call f a) (arm _ 1)) 1)"},
        Shape{.expression = "match x { _ => y catch 0 }", .text = "(match x (arm _ (catch y 0)))"},
        // A catch with a block ends its arm: the line that follows, a leading dot included, is the
        // next arm and no continuation of the block.
        Shape{.expression = "match x {\n        .a => y catch { f() }\n        .b => 2\n    }",
              .text = "(match x (arm (case .a) (catch y (block 1))) (arm (case .b) 2))"},
        Shape{.expression = "match x catch { f() } { _ => 1 }",
              .text = "(match (catch x (block 1)) (arm _ 1))"},
    };
    for (const Shape& shape : shapes) {
        EXPECT_EQ(shape_of(shape.expression), shape.text) << shape.expression;
    }
}

// The digest compares the shape of a tree and the spans, not the text under them, so a name that is
// replaced by another of the same length does not change it. What it must see are the kinds, the
// counts and the flags: each pair below has the same offsets or differs in one kind or flag.
TEST(ControlFlowTree, TheDigestSeesTheKindsCountsAndFlagsOfTheNewNodes) {
    struct Pair {
        std::string_view before;
        std::string_view after;
    };

    const std::array pairs{
        Pair{.before = "const c = match a { _ => 1 }", .after = "const c = match a { b => 1 }"},
        Pair{.before = "const c = match a { b => 1 }", .after = "const c = match a { .b => 1 }"},
        Pair{.before = "const c = match a { .b() => 1 }",
             .after = "const c = match a { .b(_) => 1 }"},
        Pair{.before = "const c = match a { .b(_) => 1 }",
             .after = "const c = match a { .b(c) => 1 }"},
        Pair{.before = "const c = match a { .b(.c) => 1 }",
             .after = "const c = match a { .b(c.d) => 1 }"},
        Pair{.before = "const c = match a { _ => 1 }",
             .after = "const c = match a { _ => 1, _ => 1 }"},
        Pair{.before = "const c = match a { _ => 1 }", .after = "const c = match a { _ => { } }"},
        Pair{.before = "const c = a catch 0", .after = "const c = a catch {}"},
        Pair{.before = "fn f() {\n    for i in 0..n { }\n}",
             .after = "fn f() {\n    for _ in 0..n { }\n}"},
        Pair{.before = "fn f() {\n    if a { }\n}", .after = "fn f() {\n    if a { } else { }\n}"},
        Pair{.before = "fn f() {\n    if a { } else { }\n}",
             .after = "fn f() {\n    if a { } else if b { }\n}"},
        Pair{.before = "fn f() {\n    if a { } else { }\n}",
             .after = "fn f() {\n    for i in 0..n { }\n}"},
    };
    for (const Pair& pair : pairs) {
        const nex_test::Parsed before = nex_test::parse_checked(std::string{pair.before});
        const nex_test::Parsed after = nex_test::parse_checked(std::string{pair.after});
        EXPECT_NE(nex_test::digest(before.result.tree), nex_test::digest(after.result.tree))
            << pair.before << " and " << pair.after;
    }
}

// ----- the head restriction -----

// A struct literal is forbidden directly in the head of an if, a for and a match, so that the "{"
// after a name opens the block. Each row is a path from the head to the literal: when the path has
// no ( [ or { in it, the "Point {" is a name and a block, and the one diagnostic is at the ":" of
// the field in that block.
TEST(ControlFlowHead, ALiteralDirectlyInTheHeadIsRejectedOnEveryPath) {
    const std::string at_colon = "expected a line break or `}`, found `:`";
    const std::array rows{
        // The first operand, a later operand, a prefix operand, a postfix base.
        syntax_error("if Point { x: 1 } == p { }", ":", 0, at_colon),
        syntax_error("if p == Point { x: 1 } { }", ":", 0, at_colon),
        syntax_error("if a && p == Point { x: 1 } { }", ":", 0, at_colon),
        syntax_error("if !Point { x: 1 } { }", ":", 0, at_colon),
        syntax_error("if -Point { x: 1 } { }", ":", 0, at_colon),
        syntax_error("if Point { x: 1 }.x == 1 { }", ":", 0, at_colon),
        // The operand and the handler of a catch.
        syntax_error("if Point { x: 1 } catch 0 { }", ":", 0, at_colon),
        syntax_error("if p catch Point { x: 1 } { }", ":", 0, at_colon),
        syntax_error("if p catch |e| Point { x: 1 } { }", ":", 0, at_colon),
        // The head of an else if.
        syntax_error("if a { } else if p == Point { x: 1 } { }", ":", 0, at_colon),
        // The bounds of a for.
        syntax_error("for i in 0..Point { x: 1 } { }", ":", 0, at_colon),
    };
    expect_all_rejected(rows);
}

// The same paths with the literal inside ( [ or {: the head restriction is lifted there.
TEST(ControlFlowHead, ALiteralInsideBracketsIsAcceptedOnEveryPath) {
    const auto statements = std::to_array<std::string_view>({
        // A parenthesis, round the literal and round a call's arguments.
        "if p == (Point { x: 1 }) { }",
        "if (Point { x: 1 }) == p { }",
        "if !(Point { x: 1 }).ok { }",
        "if same(p, Point { x: 1 }) { }",
        "if same(Point { x: 1 }, p) { }",
        "if (p catch Point { x: 1 }) == q { }",
        // An array element and a subscript bound.
        "if [Point { x: 1 }] == xs { }",
        "if xs[Point { x: 1 }] == 1 { }",
        "if xs[0..Point { x: 1 }.n] == ys { }",
        "if xs[^Point { x: 1 }.n] == 1 { }",
        // A block: in the handler of a catch, the head ends after the block.
        "if x catch { const p = Point { x: 1 } } { }",
        // The head of a for, in each bound.
        "for i in same(Point { x: 1 })..n { }",
        "for i in 0..same(Point { x: 1 }) { }",
        "for i in [Point { x: 1 }][0].x..[Point { x: 1 }][0].y { }",
        // A match: the head, its arms and its patterns.
        "match same(Point { x: 1 }) { _ => 1 }",
        "match (Point { x: 1 }) { _ => 1 }",
        "match [Point { x: 1 }] { _ => 1 }",
        "match x catch { const p = Point { x: 1 } } { _ => 1 }",
        "match x { _ => Point { x: 1 } }",
        "match x { _ => same(Point { x: 1 }) }",
        // A block of the statement: the restriction is for the head only.
        "if a { const p = Point { x: 1 } }",
        "for i in 0..n { const p = Point { x: 1 } }",
    });
    expect_all_accepted(statements);
}

// The nested restriction: a head inside the block or the arm of a head has its own restriction,
// and a literal in an arm of a match that is in the head of an if is allowed.
TEST(ControlFlowHead, TheRestrictionBeginsAgainInANestedHead) {
    const std::string at_colon = "expected a line break or `}`, found `:`";
    expect_all_accepted(std::to_array<std::string_view>({
        "if match x { _ => Point { x: 1 } } == p { }",
        "if (match x { _ => 1 }) == 1 { if q == (Point { x: 1 }) { } }",
        "for i in 0..n { if q == (Point { x: 1 }) { } }",
    }));
    expect_rejected(syntax_error("if a { if p == Point { x: 1 } { } }", ":", 0, at_colon));
    expect_rejected(syntax_error("for i in 0..n { if p == Point { x: 1 } { } }", ":", 0, at_colon));
    expect_rejected(syntax_error("match x { _ => if p == Point { x: 1 } { } }", "if", 0,
                                 "expected an expression, found `if`"));
}

// ----- the corpus programs -----

// The text of a corpus program with the lines that the parser does not know yet blanked out, so
// that the line numbers stay those of the file.
[[nodiscard]] std::string corpus_program(std::string_view relative, std::string_view blank_line) {
    const std::filesystem::path path = nex_test::repo_root() / "tests" / "conformance" / relative;
    std::ifstream stream{path, std::ios::binary};
    std::string text{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    const std::size_t at = text.find(blank_line);
    if (at != std::string::npos) {
        text.replace(at, blank_line.size(), std::string(blank_line.size(), ' '));
    }
    return text;
}

// fail/struct_literal_in_if_head.nex expects NX0102 at line 8, which is `    if p == Point { x:
// 1 } {`: the parser reads Point as a name and its "{" as the block, so the error is at the ":".
TEST(ControlFlowCorpus, StructLiteralInIfHeadIsNx0102OnLine8) {
    const std::string text =
        corpus_program("fail/struct_literal_in_if_head.nex", "struct Point { x: u32 }");
    const nex_test::Parsed parsed = nex_test::parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, kNx0102);
    EXPECT_EQ(diagnostic.message, "expected a line break or `}`, found `:`");
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    ASSERT_NE(span, nullptr);
    EXPECT_EQ(text.substr(span->begin, 1), ":");
    EXPECT_EQ(nex_test::line_of(text, span->begin), 8U);
}

// fail/expression_statement_not_call.nex has a member read as a statement: NX0103 on line 6, the
// line of the statement, in a function that the step 7 parser reads as before.
TEST(ControlFlowCorpus, ExpressionStatementNotCallIsStillNx0103OnLine6) {
    const std::string text = corpus_program("fail/expression_statement_not_call.nex", "");
    const nex_test::Parsed parsed = nex_test::parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics.front().code, kNx0103);
    const auto* span = std::get_if<nex::Span>(&parsed.result.diagnostics.front().primary);
    ASSERT_NE(span, nullptr);
    EXPECT_EQ(nex_test::line_of(text, span->begin), 6U);
}

// ----- the temporary double diagnostic -----

// TEMPORARY (step 10): a malformed token where step 7 expects a token is reported twice, by the
// lexer (NX0101) and by the parser (NX0102), at the same offset. Recovery removes the second one.
// Each site that can give the pair is pinned here, so the step that removes it has to change this
// test.
TEST(TemporaryControlFlowRecovery, AMalformedTokenWhereAPatternIsExpectedGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("match x { $ => 1 }"),
                                 "expected a pattern, found a malformed token");
    expect_malformed_token_twice(in_body("match x { .a($) => 1 }"),
                                 "expected a pattern, found a malformed token");
}

TEST(TemporaryControlFlowRecovery, AMalformedTokenAfterAnArmGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("match x { .a => 1 $ }"),
                                 "expected `,`, a line break or `}`, found a malformed token");
}

TEST(TemporaryControlFlowRecovery, AMalformedTokenAfterAnElseGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("if a { } else $"),
                                 "expected `if` or `{`, found a malformed token");
}

TEST(TemporaryControlFlowRecovery, AMalformedTokenAsTheBindingOfAForGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("for $ in 0..n { }"),
                                 "expected a name or `_`, found a malformed token");
}

TEST(TemporaryControlFlowRecovery, AMalformedTokenWhereATokenIsExpectedGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("match x $"), "expected `{`, found a malformed token");
    expect_malformed_token_twice(in_body("match x { .a $ 1 }"),
                                 "expected `=>`, found a malformed token");
    expect_malformed_token_twice(in_body("for i $ 0..n { }"),
                                 "expected `in`, found a malformed token");
    expect_malformed_token_twice(in_body("for i in 0 $ n { }"),
                                 "expected `..`, found a malformed token");
    expect_malformed_token_twice(in_body("match x { .a(b $) => 1 }"),
                                 "expected `,` or `)`, found a malformed token");
    expect_malformed_token_twice(in_body("match x { .$ => 1 }"),
                                 "expected a name, found a malformed token");
}

}  // namespace
