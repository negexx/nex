// Expressions and constants (slice 3, step 5): every level of the reference's precedence table, the
// associativity of each level, the postfix forms, subscripts, array and struct literals, the
// contextual case, constants, and every rejected expression line of the reference with its code
// and line. Each expression is wrapped as `const c = <expression>` and parsed through
// parse_checked, which parses twice, compares the two parses, and runs the validator.
//
// The trees are compared as the canonical text of expression_tools.hpp, which keeps the Paren
// nodes. A rejected line goes after an import, so the diagnostic is on line 2, and it is checked
// in LF and CR LF form, with and without a byte order mark.
#include "expect_same.hpp"
#include "expression_tools.hpp"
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
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;
using nex_test::ParsedExpression;

[[nodiscard]] const nex::SyntaxTree& tree_of(const Parsed& parsed) { return parsed.result.tree; }

[[nodiscard]] std::string_view text_of(const Parsed& parsed) {
    return parsed.fixture.map.text(parsed.fixture.id).value();
}

[[nodiscard]] nex::Span span_of(const nex::Diagnostic& diagnostic) {
    return std::get<nex::Span>(diagnostic.primary);
}

[[nodiscard]] std::uint64_t line_at(const Parsed& parsed, std::uint32_t offset) {
    return parsed.fixture.map.locate(parsed.fixture.id, offset).value().line;
}

// The canonical text of the expression of a constant. The parse must have no diagnostic and one
// item, a constant.
[[nodiscard]] std::string show(std::string_view expression, bool keep_parens = true) {
    const ParsedExpression parsed = nex_test::parse_expression_text(expression);
    EXPECT_TRUE(parsed.parsed.result.diagnostics.empty()) << expression;
    EXPECT_EQ(tree_of(parsed.parsed).items().size(), 1U) << expression;
    return nex_test::ExpressionText{tree_of(parsed.parsed), text_of(parsed.parsed), keep_parens}
        .write(parsed.root);
}

// An expression and the text that it must have.
struct Shape {
    std::string_view expression;
    std::string_view text;
};

void expect_shapes(std::span<const Shape> shapes) {
    for (const Shape& shape : shapes) {
        EXPECT_EQ(show(shape.expression), shape.text) << "for " << shape.expression;
    }
}

[[nodiscard]] const nex::ExprNode& root_node(const ParsedExpression& parsed) {
    return tree_of(parsed.parsed).expr(parsed.root);
}

// ----- The eight levels -----

TEST(ExpressionLevels, EveryLevelBindsTighterThanTheOnesBelowIt) {
    const std::array shapes{
        // Level 1 over level 2: postfix over prefix.
        Shape{.expression = "-a.b", .text = "(neg a.b)"},
        Shape{.expression = "-f(x)", .text = "(neg (call f x))"},
        Shape{.expression = "!a[0]", .text = "(not (index a [0]))"},
        Shape{.expression = "-a?", .text = "(neg (? a))"},
        // Level 2 over 3: prefix over multiplication.
        Shape{.expression = "-a * b", .text = "(* (neg a) b)"},
        Shape{.expression = "a * -b", .text = "(* a (neg b))"},
        // Level 3 over 4.
        Shape{.expression = "a + b * c", .text = "(+ a (* b c))"},
        Shape{.expression = "a * b + c", .text = "(+ (* a b) c)"},
        Shape{.expression = "a - b / c", .text = "(- a (/ b c))"},
        Shape{.expression = "a % b - c", .text = "(- (% a b) c)"},
        // Level 4 over 5: sums over catch, so the right side of a catch is a sum.
        Shape{.expression = "a + b catch c", .text = "(catch (+ a b) c)"},
        Shape{.expression = "x catch 0 + 1", .text = "(catch x (+ 0 1))"},
        Shape{.expression = "a catch b * c", .text = "(catch a (* b c))"},
        // Level 5 over 6: catch over comparison.
        Shape{.expression = "a == b catch c", .text = "(== a (catch b c))"},
        Shape{.expression = "a catch b == c", .text = "(== (catch a b) c)"},
        Shape{.expression = "a catch b < c", .text = "(< (catch a b) c)"},
        // Level 6 over 7.
        Shape{.expression = "a < b && c", .text = "(&& (< a b) c)"},
        Shape{.expression = "a && b < c", .text = "(&& a (< b c))"},
        // Level 7 over 8.
        Shape{.expression = "a && b || c", .text = "(|| (&& a b) c)"},
        Shape{.expression = "a || b && c", .text = "(|| a (&& b c))"},
        // All eight in one expression.
        Shape{.expression = "a || b && c < d catch e + f * -g.h()",
              .text = "(|| a (&& b (< c (catch d (+ e (* f (neg (call g.h))))))))"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionLevels, EachOperatorOfEachLevelMapsToItsBinaryOperator) {
    const std::array shapes{
        Shape{.expression = "a * b", .text = "(* a b)"},
        Shape{.expression = "a / b", .text = "(/ a b)"},
        Shape{.expression = "a % b", .text = "(% a b)"},
        Shape{.expression = "a + b", .text = "(+ a b)"},
        Shape{.expression = "a - b", .text = "(- a b)"},
        Shape{.expression = "a == b", .text = "(== a b)"},
        Shape{.expression = "a != b", .text = "(!= a b)"},
        Shape{.expression = "a < b", .text = "(< a b)"},
        Shape{.expression = "a <= b", .text = "(<= a b)"},
        Shape{.expression = "a > b", .text = "(> a b)"},
        Shape{.expression = "a >= b", .text = "(>= a b)"},
        Shape{.expression = "a && b", .text = "(&& a b)"},
        Shape{.expression = "a || b", .text = "(|| a b)"},
    };
    expect_shapes(shapes);
}

// ----- Associativity -----

TEST(ExpressionAssociativity, EveryBinaryOperatorAndCatchIsLeftAssociative) {
    const std::array shapes{
        Shape{.expression = "a * b * c", .text = "(* (* a b) c)"},
        Shape{.expression = "a / b / c", .text = "(/ (/ a b) c)"},
        Shape{.expression = "a % b % c", .text = "(% (% a b) c)"},
        Shape{.expression = "a + b + c", .text = "(+ (+ a b) c)"},
        Shape{.expression = "a - b - c", .text = "(- (- a b) c)"},
        Shape{.expression = "a && b && c", .text = "(&& (&& a b) c)"},
        Shape{.expression = "a || b || c", .text = "(|| (|| a b) c)"},
        Shape{.expression = "a catch b catch c", .text = "(catch (catch a b) c)"},
        Shape{.expression = "a - b + c - d", .text = "(- (+ (- a b) c) d)"},
        Shape{.expression = "a * b / c % d", .text = "(% (/ (* a b) c) d)"},
        Shape{.expression = "a catch |e| b catch |f| c", .text = "(catch (catch a |e| b) |f| c)"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionAssociativity, PrefixOperatorsAreRightAssociative) {
    const std::array shapes{
        Shape{.expression = "- -a", .text = "(neg (neg a))"},
        Shape{.expression = "!!a", .text = "(not (not a))"},
        Shape{.expression = "-!a", .text = "(neg (not a))"},
        Shape{.expression = "!-a", .text = "(not (neg a))"},
        Shape{.expression = "!!!-a.b", .text = "(not (not (not (neg a.b))))"},
        Shape{.expression = "!a == b", .text = "(== (not a) b)"},
        Shape{.expression = "-a + -b", .text = "(+ (neg a) (neg b))"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionAssociativity, ComparisonsAreNonAssociativeButMayBeParenthesised) {
    const std::array shapes{
        Shape{.expression = "(a < b) < c", .text = "(< (paren (< a b)) c)"},
        Shape{.expression = "a < (b < c)", .text = "(< a (paren (< b c)))"},
        Shape{.expression = "a < b && c < d", .text = "(&& (< a b) (< c d))"},
        Shape{.expression = "a == b || c != d", .text = "(|| (== a b) (!= c d))"},
        Shape{.expression = "(a == b) == (c == d)",
              .text = "(== (paren (== a b)) (paren (== c d)))"},
    };
    expect_shapes(shapes);
}

// ----- catch -----

TEST(ExpressionCatch, ARightOperandIsASumAndACaptureIsKept) {
    const std::array shapes{
        Shape{.expression = "load() catch 0", .text = "(catch (call load) 0)"},
        Shape{.expression = "load() catch |err| 0", .text = "(catch (call load) |err| 0)"},
        Shape{.expression = "x catch -1", .text = "(catch x (neg 1))"},
        Shape{.expression = "x catch f(y)?", .text = "(catch x (? (call f y)))"},
        Shape{.expression = "x catch 0 + 1 catch 2", .text = "(catch (catch x (+ 0 1)) 2)"},
        Shape{.expression = "(x catch 0) + 1", .text = "(+ (paren (catch x 0)) 1)"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionCatch, TheCaptureIsTheSpanOfItsName) {
    const ParsedExpression parsed = nex_test::parse_expression_text("load() catch |err| 0");
    const auto& catch_expr = std::get<nex::CatchExpr>(root_node(parsed).data);
    ASSERT_TRUE(catch_expr.capture.has_value());
    EXPECT_EQ(catch_expr.capture->begin, 10U + 14U);
    EXPECT_EQ(catch_expr.capture->end, 10U + 17U);
    const ParsedExpression plain = nex_test::parse_expression_text("load() catch 0");
    EXPECT_FALSE(std::get<nex::CatchExpr>(root_node(plain).data).capture.has_value());
}

// ----- Postfix forms -----

TEST(ExpressionPostfix, CallsMembersIndexesAndPropagationApplyInSourceOrder) {
    const std::array shapes{
        Shape{.expression = "fetch()?.decode()?", .text = "(? (call (. (? (call fetch)) decode)))"},
        Shape{.expression = "send(connect()?, read_message()?)?",
              .text = "(? (call send (? (call connect)) (? (call read_message))))"},
        Shape{.expression = "usize(input[0])", .text = "(call usize (index input [0]))"},
        Shape{.expression = "f()()", .text = "(call (call f))"},
        Shape{.expression = "f(a)(b, c)", .text = "(call (call f a) b c)"},
        Shape{.expression = "f(a,)", .text = "(call f a)"},
        Shape{.expression = "f(\n    a,\n    b,\n)", .text = "(call f a b)"},
        Shape{.expression = "a[0][1]", .text = "(index (index a [0]) [1])"},
        Shape{.expression = "f().x.y", .text = "(. (. (call f) x) y)"},
        Shape{.expression = "a??", .text = "(? (? a))"},
        Shape{.expression = "(a).b", .text = "(. (paren a) b)"},
        Shape{.expression = "(a)(b)", .text = "(call (paren a) b)"},
        Shape{.expression = "self.count", .text = "(. self count)"},
        Shape{.expression = "self.items[0].len", .text = "(. (index (. self items) [0]) len)"},
        Shape{.expression = "\"s\".len", .text = "(. \"s\" len)"},
        Shape{.expression = "1.x", .text = "(. 1 x)"},
        Shape{.expression = "[1, 2][0]", .text = "(index (array 1 2) [0])"},
        Shape{.expression = "S { a: 1 }.a", .text = "(. (struct S (a 1)) a)"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionPostfix, APathIsOneNodeAndAMemberOfAnythingElseIsAMember) {
    const ParsedExpression path = nex_test::parse_expression_text("a.b.c");
    const auto* named = std::get_if<nex::PathExpr>(&root_node(path).data);
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(tree_of(path.parsed).list(named->path.segments).size(), 3U);
    EXPECT_EQ(tree_of(path.parsed).expr_count(), 1U);

    const ParsedExpression member = nex_test::parse_expression_text("a.b().c.d");
    EXPECT_TRUE(std::holds_alternative<nex::Member>(root_node(member).data));
    EXPECT_EQ(show("a.b().c.d"), "(. (. (call a.b) c) d)");
}

TEST(ExpressionPostfix, TheSpansOfASuffixChainRunFromTheStartOfTheFirstPrimary) {
    const ParsedExpression parsed = nex_test::parse_expression_text("f(a)[1].m?");
    const nex::SyntaxTree& tree = tree_of(parsed.parsed);
    const auto& propagate = std::get<nex::Propagate>(root_node(parsed).data);
    EXPECT_EQ(root_node(parsed).span.begin, 10U);
    EXPECT_EQ(root_node(parsed).span.end, 10U + 10U);
    const nex::ExprNode& member = tree.expr(propagate.operand);
    EXPECT_EQ(member.span.begin, 10U);
    EXPECT_EQ(member.span.end, 10U + 9U);
    const auto& named = std::get<nex::Member>(member.data);
    const nex::ExprNode& index = tree.expr(named.base);
    EXPECT_EQ(index.span.begin, 10U);
    EXPECT_EQ(index.span.end, 10U + 7U);
    const nex::ExprNode& call = tree.expr(std::get<nex::Index>(index.data).base);
    EXPECT_EQ(call.span.begin, 10U);
    EXPECT_EQ(call.span.end, 10U + 4U);
}

TEST(ExpressionPostfix, AParenthesisedExpressionKeepsItsParenthesesInItsSpan) {
    const ParsedExpression parsed = nex_test::parse_expression_text("(a + b) * c");
    const nex::SyntaxTree& tree = tree_of(parsed.parsed);
    const auto& product = std::get<nex::Binary>(root_node(parsed).data);
    const nex::ExprNode& group = tree.expr(product.lhs);
    EXPECT_TRUE(std::holds_alternative<nex::Paren>(group.data));
    EXPECT_EQ(group.span.begin, 10U);
    EXPECT_EQ(group.span.end, 10U + 7U);
    EXPECT_EQ(root_node(parsed).span.begin, 10U);
    EXPECT_EQ(root_node(parsed).span.end, 10U + 11U);
    EXPECT_EQ(show("(a + b) * c", false), "(* (+ a b) c)");
}

// ----- Subscripts -----

TEST(ExpressionSubscript, ABoundOrARangeWithOptionalEndsAndFromEndBounds) {
    const std::array shapes{
        Shape{.expression = "input[1..]", .text = "(index input [1..])"},
        Shape{.expression = "body[..count]", .text = "(index body [..count])"},
        Shape{.expression = "tail[^1]", .text = "(index tail [^1])"},
        Shape{.expression = "x[a..b]", .text = "(index x [a..b])"},
        Shape{.expression = "x[..]", .text = "(index x [..])"},
        Shape{.expression = "x[^1..]", .text = "(index x [^1..])"},
        Shape{.expression = "x[..^1]", .text = "(index x [..^1])"},
        Shape{.expression = "x[^2..^1]", .text = "(index x [^2..^1])"},
        Shape{.expression = "x[a + 1..b * 2]", .text = "(index x [(+ a 1)..(* b 2)])"},
        Shape{.expression = "x[y[0]]", .text = "(index x [(index y [0])])"},
        Shape{.expression = "x[a.b..c.d]", .text = "(index x [a.b..c.d])"},
        Shape{.expression = "x[f(1)..]", .text = "(index x [(call f 1)..])"},
        Shape{.expression = "x[-1]", .text = "(index x [(neg 1)])"},
        Shape{.expression = "x[\n    1..2\n]", .text = "(index x [1..2])"},
    };
    expect_shapes(shapes);
}

// The flags of a subscript as text: L and U for the bounds, ^ before a bound counted from the end,
// and .. for a range.
[[nodiscard]] std::string_view bound_flag(bool present, bool from_end, std::string_view plain,
                                          std::string_view counted) {
    if (!present) {
        return "";
    }
    return from_end ? counted : plain;
}

[[nodiscard]] std::string flags_of(const nex::Subscript& subscript) {
    std::string flags;
    flags += bound_flag(subscript.lower.has_value(), subscript.lower_from_end, "L", "^L");
    flags += subscript.is_range ? ".." : "";
    flags += bound_flag(subscript.upper.has_value(), subscript.upper_from_end, "U", "^U");
    return flags;
}

TEST(ExpressionSubscript, EachFormSetsItsFlags) {
    const std::array forms{
        Shape{.expression = "x[a]", .text = "L"},
        Shape{.expression = "x[^a]", .text = "^L"},
        Shape{.expression = "x[a..]", .text = "L.."},
        Shape{.expression = "x[..b]", .text = "..U"},
        Shape{.expression = "x[..^b]", .text = "..^U"},
        Shape{.expression = "x[..]", .text = ".."},
        Shape{.expression = "x[a..b]", .text = "L..U"},
        Shape{.expression = "x[^a..^b]", .text = "^L..^U"},
    };
    for (const Shape& form : forms) {
        const ParsedExpression parsed = nex_test::parse_expression_text(form.expression);
        const nex::Subscript& subscript = std::get<nex::Index>(root_node(parsed).data).subscript;
        EXPECT_EQ(flags_of(subscript), form.text) << form.expression;
    }
}

// ----- Array literals -----

TEST(ExpressionArray, ElementsSpreadsAndTrailingCommas) {
    const std::array shapes{
        Shape{.expression = "[]", .text = "(array)"},
        Shape{.expression = "[0, ..a]", .text = "(array 0 ..a)"},
        Shape{.expression = "[a]", .text = "(array a)"},
        Shape{.expression = "[a, b,]", .text = "(array a b)"},
        Shape{.expression = "[..a, ..b]", .text = "(array ..a ..b)"},
        Shape{.expression = "[..a, b, ..c]", .text = "(array ..a b ..c)"},
        Shape{.expression = "[[1], [2, 3]]", .text = "(array (array 1) (array 2 3))"},
        Shape{.expression = "[..[..a]]", .text = "(array ..(array ..a))"},
        Shape{.expression = "[a + b, f(c), -d]", .text = "(array (+ a b) (call f c) (neg d))"},
        Shape{.expression = "[.a, ..b]", .text = "(array .a ..b)"},
        Shape{.expression = "[\n    1,\n    2,\n]", .text = "(array 1 2)"},
    };
    expect_shapes(shapes);
}

// ----- Struct literals and contextual cases -----

TEST(ExpressionStructLiteral, FieldsSeparatedByCommasOrLineBreaks) {
    const std::array shapes{
        Shape{.expression = "Counter { count: block_size }",
              .text = "(struct Counter (count block_size))"},
        Shape{.expression = "Counter {}", .text = "(struct Counter)"},
        Shape{.expression = "Config { port: 8080, retries: 3 }",
              .text = "(struct Config (port 8080) (retries 3))"},
        Shape{.expression = "Config { port: 8080, retries: 3, }",
              .text = "(struct Config (port 8080) (retries 3))"},
        Shape{.expression = "Config {\n    port: 8080\n    retries: 3\n}",
              .text = "(struct Config (port 8080) (retries 3))"},
        Shape{.expression = "Config {\n    port: 8080,\n    retries: 3,\n}",
              .text = "(struct Config (port 8080) (retries 3))"},
        Shape{.expression = "net.Config { port: 1 }", .text = "(struct net.Config (port 1))"},
        Shape{.expression = "Outer { inner: Inner { a: 1 }, b: [1, 2] }",
              .text = "(struct Outer (inner (struct Inner (a 1))) (b (array 1 2)))"},
        Shape{.expression = "S { a: x + 1, b: f(y) }",
              .text = "(struct S (a (+ x 1)) (b (call f y)))"},
        Shape{.expression = "f(S { a: 1 }, 2)", .text = "(call f (struct S (a 1)) 2)"},
        Shape{.expression = "[S { a: 1 }]", .text = "(array (struct S (a 1)))"},
        Shape{.expression = "S { a: 1 } == S { a: 2 }",
              .text = "(== (struct S (a 1)) (struct S (a 2)))"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionStructLiteral, ACrLfSeparatesFieldsLikeAnLf) {
    EXPECT_EQ(show("Config {\r\n    port: 8080\r\n    retries: 3\r\n}"),
              "(struct Config (port 8080) (retries 3))");
}

TEST(ExpressionStructLiteral, ANameFollowedByABraceIsAStructLiteralOutsideAHead) {
    // The head restriction (step 7) is the only place that a path before "{" is not a literal.
    EXPECT_EQ(show("a {}"), "(struct a)");
    EXPECT_EQ(show("(S { a: 1 })"), "(paren (struct S (a 1)))");
}

TEST(ExpressionContextCase, ADotAndANameWithOrWithoutAPayload) {
    const std::array shapes{
        Shape{.expression = ".missing_length", .text = ".missing_length"},
        Shape{.expression = ".found(user)", .text = "(call .found user)"},
        Shape{.expression = ".ok()", .text = "(call .ok)"},
        Shape{.expression = ".some(.ok(x))", .text = "(call .some (call .ok x))"},
        Shape{.expression = ".a.b", .text = "(. .a b)"},
        Shape{.expression = "x == .a", .text = "(== x .a)"},
        Shape{.expression = "f(.a, .b)", .text = "(call f .a .b)"},
        Shape{.expression = "-.a", .text = "(neg .a)"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionContextCase, TheSpanStartsAtTheDotAndTheNameIsTheIdentifier) {
    const ParsedExpression parsed = nex_test::parse_expression_text(".missing_length");
    const auto& context_case = std::get<nex::ContextCase>(root_node(parsed).data);
    EXPECT_EQ(root_node(parsed).span.begin, 10U);
    EXPECT_EQ(root_node(parsed).span.end, 10U + 15U);
    EXPECT_EQ(context_case.name.begin, 10U + 1U);
    EXPECT_EQ(context_case.name.end, 10U + 15U);
}

// ----- Primaries -----

TEST(ExpressionPrimary, EveryKindOfLiteralAndSelf) {
    const std::array kinds{
        std::pair{std::string_view{"42"}, nex::LiteralKind::integer},
        std::pair{std::string_view{"0x1F"}, nex::LiteralKind::integer},
        std::pair{std::string_view{"1_000"}, nex::LiteralKind::integer},
        std::pair{std::string_view{"2.5e-3"}, nex::LiteralKind::floating},
        std::pair{std::string_view{"1e9"}, nex::LiteralKind::floating},
        std::pair{std::string_view{"\"text\""}, nex::LiteralKind::string},
        std::pair{std::string_view{"true"}, nex::LiteralKind::boolean_true},
        std::pair{std::string_view{"false"}, nex::LiteralKind::boolean_false},
    };
    for (const auto& [spelling, kind] : kinds) {
        const ParsedExpression parsed = nex_test::parse_expression_text(spelling);
        const auto* literal = std::get_if<nex::Literal>(&root_node(parsed).data);
        ASSERT_NE(literal, nullptr) << spelling;
        EXPECT_EQ(literal->kind, kind) << spelling;
        EXPECT_EQ(show(spelling), spelling);
    }
    const ParsedExpression self_expr = nex_test::parse_expression_text("self");
    EXPECT_TRUE(std::holds_alternative<nex::SelfExpr>(root_node(self_expr).data));
}

TEST(ExpressionPrimary, ParenthesesNestAndHoldAnyExpression) {
    const std::array shapes{
        Shape{.expression = "(a)", .text = "(paren a)"},
        Shape{.expression = "((a))", .text = "(paren (paren a))"},
        Shape{.expression = "(a + b) * c", .text = "(* (paren (+ a b)) c)"},
        Shape{.expression = "-(a)", .text = "(neg (paren a))"},
        Shape{.expression = "(a catch b) + 1", .text = "(+ (paren (catch a b)) 1)"},
        Shape{.expression = "(\n    a\n)", .text = "(paren a)"},
    };
    expect_shapes(shapes);
}

// ----- Continuation lines -----

TEST(ExpressionContinuation, AnOperatorAtTheEndOfALineAndALeadingDotContinue) {
    const std::array shapes{
        Shape{.expression = "a +\n    b", .text = "(+ a b)"},
        Shape{.expression = "a &&\n    b ||\n    c", .text = "(|| (&& a b) c)"},
        Shape{.expression = "a\n    .b()", .text = "(call a.b)"},
        Shape{.expression = "f()\n    .g()\n    .h", .text = "(. (call (. (call f) g)) h)"},
        Shape{.expression = "x catch\n    0", .text = "(catch x 0)"},
        Shape{.expression = "a ==\r\n    b", .text = "(== a b)"},
    };
    expect_shapes(shapes);
}

// ----- Constants -----

TEST(ExpressionConstants, APlainConstantHasNoTypeAndItsNameIsTheIdentifier) {
    const Parsed plain = parse_checked("const block_size = 4_096");
    ASSERT_TRUE(plain.result.diagnostics.empty());
    const auto& constant =
        std::get<nex::ConstDecl>(tree_of(plain).decl(tree_of(plain).items()[0]).data);
    EXPECT_FALSE(constant.pub);
    EXPECT_FALSE(constant.type.has_value());
    EXPECT_EQ(constant.name.begin, 6U);
    EXPECT_EQ(constant.name.end, 16U);
}

TEST(ExpressionConstants, APublicTypedConstantSpansFromPubToTheEndOfItsInitializer) {
    const Parsed typed = parse_checked("pub const capacity: usize = 4_096");
    ASSERT_TRUE(typed.result.diagnostics.empty());
    const nex::DeclNode& node = tree_of(typed).decl(tree_of(typed).items()[0]);
    const auto& constant = std::get<nex::ConstDecl>(node.data);
    EXPECT_TRUE(constant.pub);
    ASSERT_TRUE(constant.type.has_value());
    EXPECT_EQ(node.span.begin, 0U);
    EXPECT_EQ(node.span.end, 33U);
    EXPECT_TRUE(std::holds_alternative<nex::NamedType>(tree_of(typed).type(*constant.type).data));
}

TEST(ExpressionConstants, ConstantsWithArrayTypesAndSeveralInOneFile) {
    const Parsed array = parse_checked("const a: [u8; 4] = [1, 2, 3, 4]");
    EXPECT_TRUE(array.result.diagnostics.empty());
    const Parsed several = parse_checked("const a = 1\npub const b = a + 1\nconst c = [a, b]");
    EXPECT_TRUE(several.result.diagnostics.empty());
    EXPECT_EQ(tree_of(several).items().size(), 3U);
}

TEST(ExpressionConstants, AGreaterEqualAfterTheTypeArgumentsIsSplit) {
    const Parsed split = parse_checked("const c: Option<u8>= 1");
    EXPECT_TRUE(split.result.diagnostics.empty());
    const auto& constant =
        std::get<nex::ConstDecl>(tree_of(split).decl(tree_of(split).items()[0]).data);
    ASSERT_TRUE(constant.type.has_value());
    EXPECT_EQ(tree_of(split).type(*constant.type).span.end, 19U);
    EXPECT_TRUE(std::holds_alternative<nex::Literal>(tree_of(split).expr(constant.init).data));
}

TEST(ExpressionConstants, AnExpressionInAnArrayLengthIsTheSameParser) {
    const Parsed parsed = parse_checked("type T = [u8; (a + 1) * 2]");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const Parsed unary = parse_checked("type T = [u8; -n]");
    EXPECT_TRUE(unary.result.diagnostics.empty());
}

// ----- The accepted expression lines of the reference -----

TEST(ExpressionReference, EveryAcceptedLineOfTheExpressionsSectionParses) {
    // The line `load() catch |err| { return 0 }` has a block handler, which step 7 adds.
    const std::array lines{
        std::string_view{"a + b * c"},
        std::string_view{"-x"},
        std::string_view{"!ok"},
        std::string_view{"a.len != dst.len || b.len != dst.len"},
        std::string_view{"fetch()?.decode()?"},
        std::string_view{"send(connect()?, read_message()?)?"},
        std::string_view{"input[1..]"},
        std::string_view{"body[..count]"},
        std::string_view{"tail[^1]"},
        std::string_view{"[]"},
        std::string_view{"[0, ..a]"},
        std::string_view{"Counter { count: block_size }"},
        std::string_view{".missing_length"},
        std::string_view{".found(user)"},
        std::string_view{"load() catch 0"},
        std::string_view{"usize(input[0])"},
    };
    for (const std::string_view line : lines) {
        const ParsedExpression parsed = nex_test::parse_expression_text(line);
        EXPECT_TRUE(parsed.parsed.result.diagnostics.empty()) << line;
    }
}

// ----- Rejected lines -----

// The text of a source in one of the four forms: LF or CR LF, with or without a byte order mark.
struct Variant {
    bool crlf;
    bool bom;
};

constexpr std::array kVariants{
    Variant{.crlf = false, .bom = false},
    Variant{.crlf = true, .bom = false},
    Variant{.crlf = false, .bom = true},
    Variant{.crlf = true, .bom = true},
};

[[nodiscard]] std::string in_variant(std::string_view lf, Variant variant) {
    std::string text = variant.bom ? "\xEF\xBB\xBF" : "";
    for (const char character : lf) {
        text += (character == '\n' && variant.crlf) ? "\r\n" : std::string(1, character);
    }
    return text;
}

// The offset of the LF source in its variant.
[[nodiscard]] std::uint32_t offset_in(std::string_view lf, std::size_t offset, Variant variant) {
    std::size_t shifted = offset + (variant.bom ? 3U : 0U);
    if (variant.crlf) {
        shifted += static_cast<std::size_t>(std::ranges::count(lf.substr(0, offset), '\n'));
    }
    return static_cast<std::uint32_t>(shifted);
}

// A rejected expression: the first token that cannot continue the parse is at `at` in the
// expression (a needle, and which occurrence of it).
struct Rejection {
    std::string_view expression;
    std::string_view needle;
    std::size_t occurrence;
    // The items of the file: the import, the constant (complete or the error item), and, when the
    // constant is complete and a token cannot follow it, the error item that starts at that token.
    std::size_t items;
    // The text of the one diagnostic.
    std::string_view message;
};

// The offset of the nth occurrence of the needle in the text. An empty needle is the end.
[[nodiscard]] std::size_t offset_of_needle(std::string_view text, const Rejection& row) {
    if (row.needle.empty()) {
        return text.size();
    }
    std::size_t at = 0;
    for (std::size_t seen = 0;; ++seen) {
        at = text.find(row.needle, seen == 0 ? 0 : at + 1);
        EXPECT_NE(at, std::string_view::npos) << row.expression;
        if (at == std::string_view::npos || seen == row.occurrence) {
            return at;
        }
    }
}

// The exact items of a rejected file: the import first and the error item last. With three, the
// middle one is a complete constant, and the error item starts at the token that cannot follow it.
void expect_items(const Parsed& parsed, std::size_t count) {
    const std::span<const nex::DeclId> items = tree_of(parsed).items();
    ASSERT_EQ(items.size(), count);
    EXPECT_TRUE(std::holds_alternative<nex::ImportDecl>(tree_of(parsed).decl(items[0]).data));
    EXPECT_TRUE(std::holds_alternative<nex::ErrorDecl>(tree_of(parsed).decl(items.back()).data));
    if (count == 3U) {
        EXPECT_TRUE(std::holds_alternative<nex::ConstDecl>(tree_of(parsed).decl(items[1]).data));
    }
}

// The diagnostic of a rejected file: its code, message, offset and line.
void expect_diagnostic(const Parsed& parsed, const Rejection& row, nex::DiagnosticCode code,
                       std::uint32_t offset, std::uint64_t line) {
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, code);
    EXPECT_EQ(diagnostic.message, row.message);
    EXPECT_EQ(span_of(diagnostic).begin, offset);
    EXPECT_EQ(line_at(parsed, span_of(diagnostic).begin), line);
}

// The one diagnostic of a rejected expression: code and message at the offset, on the line of the
// offset, and the exact items. Each of the four forms of the text (LF or CR LF, with or without a
// byte order mark) gives the same.
void expect_rejected(const Rejection& row, nex::DiagnosticCode code) {
    const std::string source = "import a\nconst c = " + std::string{row.expression};
    const std::size_t at = offset_of_needle(source, row);
    const auto line =
        static_cast<std::uint64_t>(std::ranges::count(source.substr(0, at), '\n')) + 1;
    for (const Variant variant : kVariants) {
        SCOPED_TRACE(std::string{row.expression});
        const Parsed parsed = parse_checked(in_variant(source, variant));
        expect_diagnostic(parsed, row, code, offset_in(source, at, variant), line);
        expect_items(parsed, row.items);
    }
}

TEST(ExpressionRejected, ComparisonsDoNotChain) {
    const std::array rows{
        Rejection{.expression = "a < b < c",
                  .needle = "<",
                  .occurrence = 1,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `<`"},
        Rejection{.expression = "a == b != c",
                  .needle = "!=",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `!=`"},
        Rejection{.expression = "a < b == c",
                  .needle = "==",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `==`"},
        Rejection{.expression = "a <= b > c",
                  .needle = ">",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `>`"},
        Rejection{.expression = "a >= b >= c",
                  .needle = ">=",
                  .occurrence = 1,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `>=`"},
        Rejection{.expression = "a < b catch c < d",
                  .needle = "<",
                  .occurrence = 1,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `<`"},
        Rejection{.expression = "a < b + 1 > c",
                  .needle = ">",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `>`"},
        Rejection{.expression = "a == b && c == d == e",
                  .needle = "==",
                  .occurrence = 2,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `==`"},
        // foo<u8>(x) parses as two comparisons, which do not chain.
        Rejection{.expression = "foo<u8>(x)",
                  .needle = ">",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `&&`, `||` or the end of the expression, found `>`"},
    };
    for (const Rejection& row : rows) {
        expect_rejected(row, nex::kUnexpectedToken);
    }
}

TEST(ExpressionRejected, TokensThatTheGrammarDoesNotHave) {
    const std::array rows{
        // a ?? b is a?? then b: the name cannot continue.
        Rejection{.expression = "a ?? b",
                  .needle = "b",
                  .occurrence = 0,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found a name"},
        Rejection{.expression = "a ? b : c",
                  .needle = "b",
                  .occurrence = 0,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found a name"},
        Rejection{.expression = "x as u8",
                  .needle = "as",
                  .occurrence = 0,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found `as`"},
        Rejection{.expression = "1..5",
                  .needle = "..",
                  .occurrence = 0,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found `..`"},
        Rejection{.expression = "(a, b)",
                  .needle = ",",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `)`, found `,`"},
        Rejection{.expression = "()",
                  .needle = ")",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `)`"},
        Rejection{.expression = "x[1..2..3]",
                  .needle = "..",
                  .occurrence = 1,
                  .items = 2,
                  .message = "expected `]`, found `..`"},
        Rejection{.expression = "x[]",
                  .needle = "]",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `]`"},
        Rejection{.expression = "x[a, b]",
                  .needle = ",",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `]`, found `,`"},
        Rejection{.expression = "x[a b]",
                  .needle = "b",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `]`, found a name"},
        Rejection{.expression = "x[..",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found the end of the file"},
        Rejection{.expression = "[a..b]",
                  .needle = "..",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `,` or `]`, found `..`"},
        Rejection{.expression = "[a b]",
                  .needle = "b",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `,` or `]`, found a name"},
        Rejection{.expression = "[,]",
                  .needle = ",",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `,`"},
        Rejection{.expression = "[..]",
                  .needle = "]",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `]`"},
        Rejection{.expression = "f(,)",
                  .needle = ",",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `,`"},
        Rejection{.expression = "f(a b)",
                  .needle = "b",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `,` or `)`, found a name"},
        Rejection{.expression = "f(a",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `,` or `)`, found the end of the file"},
        Rejection{.expression = "a.",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected a name, found the end of the file"},
        Rejection{.expression = "a.1",
                  .needle = "1",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected a name, found a literal"},
        Rejection{.expression = "f().type",
                  .needle = "type",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected a name, found `type`"},
        Rejection{.expression = ".",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected a name, found the end of the file"},
        Rejection{.expression = "-",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found the end of the file"},
        Rejection{.expression = "!",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found the end of the file"},
        Rejection{.expression = "if",
                  .needle = "if",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `if`"},
        Rejection{.expression = "let",
                  .needle = "let",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `let`"},
        Rejection{.expression = "a +",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found the end of the file"},
        Rejection{.expression = "a || || b",
                  .needle = "||",
                  .occurrence = 1,
                  .items = 2,
                  .message = "expected an expression, found `||`"},
        Rejection{.expression = "a catch",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found the end of the file"},
        Rejection{.expression = "a catch |e",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `|`, found the end of the file"},
        Rejection{.expression = "a catch |e 0",
                  .needle = "0",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `|`, found a literal"},
        Rejection{.expression = "a catch || 0",
                  .needle = "||",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `||`"},
        Rejection{.expression = "a = b",
                  .needle = "=",
                  .occurrence = 1,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found `=`"},
        Rejection{.expression = "a b",
                  .needle = "b",
                  .occurrence = 0,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found a name"},
        Rejection{.expression = "a; b",
                  .needle = ";",
                  .occurrence = 0,
                  .items = 3,
                  .message = "expected a line break or the end of the file, found `;`"},
        Rejection{.expression = "(a",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `)`, found the end of the file"},
        Rejection{.expression = "S { x }",
                  .needle = "}",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `:`, found `}`"},
        Rejection{.expression = "S { 1: 2 }",
                  .needle = "1",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected a name, found a literal"},
        Rejection{.expression = "S { x: }",
                  .needle = "}",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected an expression, found `}`"},
        Rejection{.expression = "S { x: 1 y: 2 }",
                  .needle = "y",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `,`, a line break or `}`, found a name"},
        Rejection{.expression = "S { x: 1,, }",
                  .needle = ",",
                  .occurrence = 1,
                  .items = 2,
                  .message = "expected a name, found `,`"},
        Rejection{.expression = "S { x: 1",
                  .needle = "",
                  .occurrence = 0,
                  .items = 2,
                  .message = "expected `,`, a line break or `}`, found the end of the file"},
    };
    for (const Rejection& row : rows) {
        expect_rejected(row, nex::kUnexpectedToken);
    }
}

TEST(ExpressionRejected, ALineBreakWhereTheGrammarWantsNone) {
    // A line that starts with an operator is a new item, and `+ b` cannot start one. The
    // reference lists `let total = a` followed by `+ b` as an error.
    const Parsed leading = parse_checked("const c = a\n    + b");
    ASSERT_EQ(leading.result.diagnostics.size(), 1U);
    EXPECT_EQ(leading.result.diagnostics.front().code, nex::kUnexpectedToken);
    EXPECT_EQ(line_at(leading, span_of(leading.result.diagnostics.front()).begin), 2U);

    // A trailing > does not continue the line: the break is a token on the line it ends.
    const Parsed trailing = parse_checked("const ok = a >\n    b");
    ASSERT_EQ(trailing.result.diagnostics.size(), 1U);
    EXPECT_EQ(trailing.result.diagnostics.front().code, nex::kUnexpectedToken);
    EXPECT_EQ(line_at(trailing, span_of(trailing.result.diagnostics.front()).begin), 1U);
}

// A malformed token (the lexer reported it as NX0101) is one operand where an operand is wanted,
// and the parser makes no diagnostic of its own: the expression has an ErrorExpr of that token.
// Where the grammar wants a line break or the end of the file, the malformed token ends the item
// silently, and the rest of its line is an error declaration with no syntax diagnostic.
struct Malformed {
    std::string_view expression;
    std::string_view needle;
};

void expect_malformed_alone(const Parsed& parsed, std::uint32_t offset) {
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& lexical = parsed.result.diagnostics.front();
    EXPECT_EQ(lexical.code, nex::codes::kMalformedToken);
    EXPECT_EQ(span_of(lexical).begin, offset);
    EXPECT_EQ(line_at(parsed, offset), 2U);
}

// The constant after `import a` is complete, and the `&` and the `b` after it are the error
// declaration.
void expect_constant_then_error_declaration(const Parsed& parsed) {
    const std::span<const nex::DeclId> items = tree_of(parsed).items();
    ASSERT_EQ(items.size(), 3U);
    EXPECT_TRUE(std::holds_alternative<nex::ConstDecl>(tree_of(parsed).decl(items[1]).data));
    EXPECT_TRUE(std::holds_alternative<nex::ErrorDecl>(tree_of(parsed).decl(items[2]).data));
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 2U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
}

TEST(ExpressionRejected, AMalformedTokenAfterAnOperandIsNx0101AloneAndEndsTheItemSilently) {
    const std::string source = "import a\nconst c = a & b";
    const std::size_t at = source.find('&');
    for (const Variant variant : kVariants) {
        const Parsed parsed = parse_checked(in_variant(source, variant));
        expect_malformed_alone(parsed, offset_in(source, at, variant));
        expect_constant_then_error_declaration(parsed);
    }
}

// The ErrorExpr of the tree, one token wide at the offset, and no other: the token is an operand.
void expect_one_error_operand(const Parsed& parsed, std::uint32_t offset) {
    bool found = false;
    for (std::uint32_t index = 0; index < tree_of(parsed).expr_count(); ++index) {
        const nex::ExprNode& node = tree_of(parsed).expr(nex::ExprId{.index = index});
        if (std::holds_alternative<nex::ErrorExpr>(node.data)) {
            found = true;
            EXPECT_EQ(node.span.begin, offset);
            EXPECT_EQ(node.span.end, node.span.begin + 1U);
        }
    }
    EXPECT_TRUE(found);
}

void expect_malformed_operand(const Malformed& row, Variant variant) {
    SCOPED_TRACE(std::string{row.expression});
    const std::string source = "import a\nconst c = " + std::string{row.expression};
    const std::uint32_t offset = offset_in(source, source.find(row.needle), variant);
    const Parsed parsed = parse_checked(in_variant(source, variant));
    expect_malformed_alone(parsed, offset);
    // No error region: the constant is complete, with an ErrorExpr for the token.
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    EXPECT_TRUE(std::holds_alternative<nex::ConstDecl>(
        tree_of(parsed).decl(tree_of(parsed).items()[1]).data));
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
    expect_one_error_operand(parsed, offset);
}

TEST(ExpressionRejected, AMalformedTokenWhereAnOperandIsWantedIsOneOperandAndNx0101Alone) {
    const std::array rows{
        Malformed{.expression = "a + $", .needle = "$"},
        Malformed{.expression = "f($)", .needle = "$"},
        Malformed{.expression = "[$]", .needle = "$"},
        Malformed{.expression = "x[$]", .needle = "$"},
    };
    for (const Malformed& row : rows) {
        for (const Variant variant : kVariants) {
            expect_malformed_operand(row, variant);
        }
    }
}

// ----- The mut marker of a call argument (ADR 0054) -----

// The parse says nothing about a marker: the type checker does (NX0212).
TEST(ExpressionMut, AMarkerBeforeANameOrSelfIsKeptOnItsArgument) {
    const std::array shapes{
        Shape{.expression = "f(mut x)", .text = "(call f (mut x))"},
        Shape{.expression = "f(y, mut a.b[0])", .text = "(call f y (mut (index a.b [0])))"},
        Shape{.expression = "f(mut self)", .text = "(call f (mut self))"},
        Shape{.expression = "f(mut mut)", .text = "(call f (mut mut))"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionMut, TheSpanOfAMarkedArgumentExcludesTheMarker) {
    const ParsedExpression parsed = nex_test::parse_expression_text("f(mut xy)");
    const nex::SyntaxTree& tree = tree_of(parsed.parsed);
    const auto& call = std::get<nex::Call>(root_node(parsed).data);
    ASSERT_EQ(tree.list(call.args).size(), 1U);
    const nex::ExprNode& argument = tree.expr(tree.list(call.args).front().value());
    EXPECT_EQ(argument.span.begin, 10U + 6U);
    EXPECT_EQ(argument.span.end, 10U + 8U);
}

TEST(ExpressionMut, MutIsAnOrdinaryNameWhereNoNameFollowsIt) {
    const std::array shapes{
        Shape{.expression = "f(mut)", .text = "(call f mut)"},
        Shape{.expression = "f(mut, mut)", .text = "(call f mut mut)"},
        Shape{.expression = "f(mut(x))", .text = "(call f (call mut x))"},
        Shape{.expression = "f(mut (x))", .text = "(call f (call mut x))"},
        Shape{.expression = "f(mut[0])", .text = "(call f (index mut [0]))"},
        Shape{.expression = "f(mut.g)", .text = "(call f mut.g)"},
        Shape{.expression = "f(mut + x)", .text = "(call f (+ mut x))"},
        Shape{.expression = "mut(x)", .text = "(call mut x)"},
        Shape{.expression = "[mut]", .text = "(array mut)"},
    };
    expect_shapes(shapes);
}

TEST(ExpressionMut, AMarkerIsOnlyAtTheStartOfACallArgument) {
    for (const std::string_view expression : {"f(mut 1)", "(mut x)", "[mut x]", "f(a mut x)"}) {
        SCOPED_TRACE(std::string{expression});
        const ParsedExpression parsed = nex_test::parse_expression_text(expression);
        ASSERT_EQ(parsed.parsed.result.diagnostics.size(), 1U);
        EXPECT_EQ(parsed.parsed.result.diagnostics.front().code, nex::kUnexpectedToken);
    }
}

// ----- The mode words (ADR 0061) -----

TEST(ExpressionMut, MutIsTheModeWordAndEditIsNot) {
    const auto program = [](std::string_view word) {
        return std::format("struct S {{\n    x: u8\n    {0} fn set() {{}}\n}}\n"
                           "fn f({0} s: S, o: S) {{\n    g({0} s)\n    match {0} o {{}}\n}}\n",
                           word);
    };
    EXPECT_TRUE(parse_checked(std::string{program("mut")}).result.diagnostics.empty());
    for (const std::string_view source :
         {"struct S {\n    edit fn set() {}\n}\n", "fn f(edit s: S) {}\n", "const c = g(edit s)\n",
          "const c = match edit o {}\n"}) {
        SCOPED_TRACE(std::string{source});
        EXPECT_FALSE(parse_checked(std::string{source}).result.diagnostics.empty());
    }
}

// ----- The mode of a match (ADR 0056) -----

TEST(ExpressionMatchMode, AModeIsOneOnlyBeforeANameOrSelf) {
    struct Mode {
        std::string_view scrutinee;
        bool written;
    };

    const std::array rows{
        Mode{.scrutinee = "MODE x", .written = true},
        Mode{.scrutinee = "MODE self", .written = true},
        Mode{.scrutinee = "MODE MODE", .written = true},
        Mode{.scrutinee = "MODE a.b", .written = true},
        Mode{.scrutinee = "MODE", .written = false},
        Mode{.scrutinee = "MODE(x)", .written = false},
        Mode{.scrutinee = "MODE.f", .written = false},
        Mode{.scrutinee = "x", .written = false},
    };
    for (const auto& [word, mode] : {std::pair{std::string_view{"take"}, nex::AccessMode::take},
                                     std::pair{std::string_view{"mut"}, nex::AccessMode::mut}}) {
        for (const Mode& row : rows) {
            std::string text = std::format("match {} {{ _ => 1 }}", row.scrutinee);
            for (std::size_t at = text.find("MODE"); at != std::string::npos;
                 at = text.find("MODE")) {
                text.replace(at, 4, word);
            }
            SCOPED_TRACE(text);
            const ParsedExpression parsed = nex_test::parse_expression_text(text);
            EXPECT_TRUE(parsed.parsed.result.diagnostics.empty());
            expect_same(std::get<nex::Match>(root_node(parsed).data).mode,
                        row.written ? std::optional{mode} : std::nullopt);
        }
    }
    // One is written once.
    for (const std::string_view twice :
         {"match mut take x { _ => 1 }", "match mut mut x { _ => 1 }"}) {
        expect_same(nex_test::parse_expression_text(twice).parsed.result.diagnostics.size(), 1U,
                    twice);
    }
}

struct NotAConstant {
    std::string_view source;
    std::string_view needle;
    std::string_view message;
};

void expect_not_a_constant(const NotAConstant& row) {
    SCOPED_TRACE(std::string{row.source});
    const Parsed parsed = parse_checked(std::string{row.source});
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kUnexpectedToken);
    EXPECT_EQ(diagnostic.message, row.message);
    const std::size_t at = row.needle.empty() ? row.source.size() : row.source.rfind(row.needle);
    EXPECT_EQ(span_of(diagnostic).begin, at);
}

TEST(ExpressionRejected, ConstantsThatAreNotConstants) {
    const std::array rows{
        NotAConstant{.source = "const = 1", .needle = "=", .message = "expected a name, found `=`"},
        NotAConstant{
            .source = "const n: = 1", .needle = "=", .message = "expected a type, found `=`"},
        NotAConstant{
            .source = "const n 1", .needle = "1", .message = "expected `=`, found a literal"},
        NotAConstant{.source = "const n =",
                     .needle = "",
                     .message = "expected an expression, found the end of the file"},
        NotAConstant{.source = "const n = 1 2",
                     .needle = "2",
                     .message = "expected a line break or the end of the file, found a literal"},
        NotAConstant{.source = "pub const",
                     .needle = "",
                     .message = "expected a name, found the end of the file"},
        NotAConstant{
            .source = "const 1 = 2", .needle = "1", .message = "expected a name, found a literal"},
        NotAConstant{.source = "const type = 1",
                     .needle = "type",
                     .message = "expected a name, found `type`"},
        NotAConstant{.source = "const n: u8 u8 = 1",
                     .needle = "u8 =",
                     .message = "expected `=`, found a name"},
        NotAConstant{.source = "const n",
                     .needle = "",
                     .message = "expected `=`, found the end of the file"},
    };
    for (const NotAConstant& row : rows) {
        expect_not_a_constant(row);
    }
}

}  // namespace
