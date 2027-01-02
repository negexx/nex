// The recovery of the parser from syntax errors (slice 3, step 10b). After an error the parser
// reports one NX0102 for the region, rolls the item or the statement back, skips to the next item
// start or the next statement boundary, and puts one error node in its place: an ErrorDecl among
// the items, an ErrorStmt in a block. The tests pin, with exact nodes and diagnostics:
//   - item recovery: an unclosed `(` or `[` or `@attr(`, a statement that cannot go on, a broken
//     member of a struct, errors in separate items, errors at the end and at the start of a file;
//   - statement recovery: errors in two statements of one block, in the last statement before `}`,
//     in a method of an impl, with the neighbours that stay;
//   - the unclosed body rule (D4) and its two token sets, one row for each token, and the stale
//     bracket case `fn a() {` / `f(` / `fn b() { }` / `fn c() { }`;
//   - what is not changed: multi-line lists, `f(\n test)` and the contextual words;
//   - a malformed token of the lexer: one operand, a name, a type or a pattern, or a silent end of
//     the statement or the item, and its NX0101 as the only diagnostic;
//   - progress, linear work on error-dense files, and the depth counter in balance after an error.
// Every source is also parsed with CR LF line breaks and with a byte order mark: the nodes (kinds,
// not offsets) and the diagnostics (code, line, column, message) are the same.
#include "frontend/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/parser_recovery.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;

// ----- What a parse looks like -----

// The nodes that matter, in the order of the dump: each declaration and statement and each error
// node of an expression, a type or a pattern, as "Kind begin..end".
[[nodiscard]] std::vector<std::string> outline(const Parsed& parsed, bool offsets) {
    const std::string_view source = parsed.fixture.map.text(parsed.fixture.id).value();
    const std::string text =
        nex_test::dump(parsed.result.tree, source,
                       nex_test::DumpOptions{.offsets = true, .header = false, .omit = {}});
    std::vector<std::string> nodes;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        end = end == std::string::npos ? text.size() : end;
        const std::string_view line = std::string_view{text}.substr(at, end - at);
        at = end + 1;
        std::vector<std::string_view> fields;
        std::size_t from = line.find_first_not_of(' ');
        while (from != std::string_view::npos && fields.size() < 4) {
            const std::size_t stop = line.find(' ', from);
            fields.push_back(
                line.substr(from, stop == std::string_view::npos ? stop : stop - from));
            from = stop == std::string_view::npos ? stop : line.find_first_not_of(' ', stop);
        }
        if (fields.size() < 4) {
            continue;
        }
        const std::string_view category = fields[0];
        const std::string_view kind = fields[2];
        if (category == "decl" || category == "stmt" || kind.starts_with("Error")) {
            nodes.push_back(offsets ? std::format("{} {}", kind, fields[3]) : std::string{kind});
        }
    }
    return nodes;
}

// The diagnostics as "NX0102 line:column message".
[[nodiscard]] std::vector<std::string> diagnostics_of(const Parsed& parsed) {
    std::vector<std::string> shown;
    for (const nex::Diagnostic& diagnostic : parsed.result.diagnostics) {
        const nex::Span span = std::get<nex::Span>(diagnostic.primary);
        const nex::LineColumn place =
            parsed.fixture.map.locate(parsed.fixture.id, span.begin).value();
        shown.push_back(std::format("{} {}:{} {}", diagnostic.code.text(), place.line, place.column,
                                    diagnostic.message));
    }
    return shown;
}

// The text with CR LF line breaks, and with a byte order mark in front.
[[nodiscard]] std::string with_crlf(std::string_view lf) {
    std::string text;
    for (const char character : lf) {
        if (character == '\n') {
            text += '\r';
        }
        text += character;
    }
    return text;
}

[[nodiscard]] std::string with_bom(std::string_view lf) { return "\xEF\xBB\xBF" + std::string{lf}; }

struct Case {
    std::string_view name;
    std::string_view source;
    std::vector<std::string> nodes;
    std::vector<std::string> diagnostics;
};

// The exact nodes and diagnostics of the LF source, and the same kinds of node and the same
// diagnostics (with other offsets) in the CR LF form and the form with a byte order mark.
void expect_case(const Case& row) {
    SCOPED_TRACE(std::string{row.name});
    const Parsed parsed = parse_checked(std::string{row.source});
    EXPECT_EQ(outline(parsed, true), row.nodes);
    EXPECT_EQ(diagnostics_of(parsed), row.diagnostics);
    const std::vector<std::string> kinds = outline(parsed, false);
    for (const std::string& form : {with_crlf(row.source), with_bom(row.source)}) {
        const Parsed other = parse_checked(form);
        EXPECT_EQ(outline(other, false), kinds) << form;
        EXPECT_EQ(diagnostics_of(other), row.diagnostics) << form;
    }
}

[[nodiscard]] std::size_t count_nodes_of(const Parsed& parsed, std::string_view kind) {
    const std::vector<std::string> nodes = outline(parsed, false);
    return static_cast<std::size_t>(std::ranges::count(nodes, std::string{kind}));
}

// ----- Item recovery -----

TEST(RecoveryItems, AnUnclosedParenthesisBeforeTwoItems) {
    // One NX0102 on line 1: the line break of rule R ends the parameter list, and the two items
    // after it are as if the first line were not there.
    expect_case(
        {.name = "paren",
         .source = "fn broken(\nfn good() { }\nstruct S { a: u8 }\n",
         .nodes = {"ErrorDecl 0..10", "FnDecl 11..24", "BlockStmt 21..24", "StructDecl 25..43"},
         .diagnostics = {"NX0102 1:11 expected a name, found a line break"}});
}

TEST(RecoveryItems, AnUnclosedBracketBeforeAnItem) {
    expect_case({.name = "bracket",
                 .source = "fn f(a: [u8\nfn good() { }\n",
                 .nodes = {"ErrorDecl 0..11", "FnDecl 12..25", "BlockStmt 22..25"},
                 .diagnostics = {"NX0102 1:12 expected `;`, found a line break"}});
}

TEST(RecoveryItems, AnUnclosedAttributeBeforeAStruct) {
    expect_case({.name = "attribute",
                 .source = "@repr(C\nstruct S { a: u8 }\n",
                 .nodes = {"ErrorDecl 0..7", "StructDecl 8..26"},
                 .diagnostics = {"NX0102 1:8 expected `,` or `)`, found a line break"}});
}

TEST(RecoveryItems, ARegionEndsAtTheLineBreakAndTheNextItemHasNoSpuriousBreak) {
    // The `.g()` that continues `f()` on the next line is one call chain: the break between the
    // regions and the function is taken once, and none is invented inside the function.
    expect_case(
        {.name = "match without a body",
         .source = "const c = match x\nfn good() {\n  f()\n  .g()\n}\n",
         .nodes = {"ErrorDecl 0..17", "FnDecl 18..44", "BlockStmt 28..44", "ExprStmt 32..42"},
         .diagnostics = {"NX0102 1:18 expected `{`, found a line break"}});
}

TEST(RecoveryItems, ABrokenMemberMakesTheWholeStructOneErrorDeclaration) {
    // Recovery is for items and statements: a member that cannot be read is no region of its own,
    // so the struct is one error declaration, and the next item parses. The sync is at depth 0
    // counted from the start of the item: the `pub` at the start of a line inside the braces is no
    // item.
    expect_case({.name = "broken member",
                 .source = "struct S {\n  a: u8 ,,\n  pub b: u8\n}\nfn good() { }\n",
                 .nodes = {"ErrorDecl 0..35", "FnDecl 36..49", "BlockStmt 46..49"},
                 .diagnostics = {"NX0102 2:10 expected a field or a method, found `,`"}});
}

TEST(RecoveryItems, SeparateErrorsInSeparateItemsGiveOneDiagnosticEach) {
    expect_case({.name = "two items",
                 .source = "import a.*\ntype T = u8\nimport b.*\n",
                 .nodes = {"ErrorDecl 0..10", "TypeAlias 11..22", "ErrorDecl 23..33"},
                 .diagnostics = {"NX0102 1:10 expected a name, found `*`",
                                 "NX0102 3:10 expected a name, found `*`"}});
}

TEST(RecoveryItems, EveryItemOfAChainOfUnclosedParenthesesIsOneRegion) {
    expect_case(
        {.name = "chain",
         .source = "fn a(\nfn b(\nfn c() { }\n",
         .nodes = {"ErrorDecl 0..5", "ErrorDecl 6..11", "FnDecl 12..22", "BlockStmt 19..22"},
         .diagnostics = {"NX0102 1:6 expected a name, found a line break",
                         "NX0102 2:6 expected a name, found a line break"}});
}

TEST(RecoveryItems, TheFirstTokenOfTheFileIsBroken) {
    expect_case({.name = "first token",
                 .source = ")\nfn good() { }\n",
                 .nodes = {"ErrorDecl 0..1", "FnDecl 2..15", "BlockStmt 12..15"},
                 .diagnostics = {"NX0102 1:1 expected an item, found `)`"}});
}

TEST(RecoveryItems, ARegionAtTheEndOfTheFileEndsThere) {
    expect_case({.name = "eof in params",
                 .source = "fn f(",
                 .nodes = {"ErrorDecl 0..5"},
                 .diagnostics = {"NX0102 1:6 expected a name, found the end of the file"}});
    expect_case({.name = "eof in a body",
                 .source = "fn f() {",
                 .nodes = {"ErrorDecl 0..8"},
                 .diagnostics = {"NX0102 1:9 expected `}`, found the end of the file"}});
    expect_case({.name = "eof in a struct",
                 .source = "struct S {\n  a: u8",
                 .nodes = {"ErrorDecl 0..18"},
                 .diagnostics = {"NX0102 2:8 expected `,`, a line break or `}`, found the end of "
                                 "the file"}});
}

TEST(RecoveryItems, ABrokenItemAfterABom) {
    const Parsed parsed = parse_checked(with_bom("fn a(\nfn b() { }\n"));
    EXPECT_EQ(outline(parsed, true),
              (std::vector<std::string>{"ErrorDecl 3..8", "FnDecl 9..19", "BlockStmt 16..19"}));
    EXPECT_EQ(diagnostics_of(parsed),
              (std::vector<std::string>{"NX0102 1:6 expected a name, found a line break"}));
}

// A source that is nothing but errors: every item is an error declaration of one token or more.
void expect_only_error_items(std::string_view source) {
    SCOPED_TRACE(std::string{source});
    const Parsed parsed = parse_checked(std::string{source});
    const nex::ParseStats& stats = parsed.result.parse_stats;
    EXPECT_GT(stats.error_regions, 0U);
    EXPECT_GE(stats.tokens_skipped, parsed.result.tree.items().size());
    for (const nex::DeclId item : parsed.result.tree.items()) {
        const nex::DeclNode& node = parsed.result.tree.decl(item);
        EXPECT_TRUE(std::holds_alternative<nex::ErrorDecl>(node.data));
        EXPECT_LT(node.span.begin, node.span.end);
    }
}

TEST(RecoveryItems, ARegionIsNeverEmptyAndTheCursorAlwaysMoves) {
    // Every region holds its first token, so a source that is nothing but errors still ends, and
    // each error node stands for a token or more.
    for (const std::string_view source :
         {")", ") ) )", "}\n}\n}", "= = =\n= =", "fn\nfn\nfn", "@\n@\n@", "pub\npub", "]\n[\n]"}) {
        expect_only_error_items(source);
    }
}

TEST(RecoveryItems, AnEmptyFileAndABlankOneHaveNoRegion) {
    for (const std::string_view source : {"", "\n\n", "// only\n", "\xEF\xBB\xBF"}) {
        const Parsed parsed = parse_checked(std::string{source});
        EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
        EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
        EXPECT_TRUE(parsed.result.diagnostics.empty());
    }
}

// ----- Statement recovery -----

TEST(RecoveryStatements, TwoBrokenStatementsOfOneBlockAreTwoRegionsAndTheNeighboursStay) {
    expect_case({.name = "two statements",
                 .source = "fn a() {\n  let = 1\n  let b = 2\n  let = 3\n}\nfn ok() { }\n",
                 .nodes = {"FnDecl 0..42", "BlockStmt 7..42", "ErrorStmt 11..18", "Binding 21..30",
                           "ErrorStmt 33..40", "FnDecl 43..54", "BlockStmt 51..54"},
                 .diagnostics = {"NX0102 2:7 expected a name, found `=`",
                                 "NX0102 4:7 expected a name, found `=`"}});
}

TEST(RecoveryStatements, AnErrorInTheLastStatementBeforeTheClosingBrace) {
    // The `}` ends the region and is not consumed: it closes the block.
    expect_case({.name = "last statement",
                 .source = "fn f() {\n  let a = 1\n  a +\n}\nfn g() { }\n",
                 .nodes = {"FnDecl 0..28", "BlockStmt 7..28", "Binding 11..20", "ErrorStmt 23..26",
                           "FnDecl 29..39", "BlockStmt 36..39"},
                 .diagnostics = {"NX0102 4:1 expected an expression, found `}`"}});
}

TEST(RecoveryStatements, ABrokenStatementInAMethodOfAnImplKeepsTheImplAndItsMethods) {
    const Parsed parsed = parse_checked("impl I for S {\n  fn a() { let = 1 }\n  fn b() { }\n}\n");
    EXPECT_EQ(outline(parsed, true),
              (std::vector<std::string>{"ImplDecl 0..50", "BlockStmt 24..35", "ErrorStmt 26..33",
                                        "BlockStmt 45..48"}));
    EXPECT_EQ(diagnostics_of(parsed),
              (std::vector<std::string>{"NX0102 2:16 expected a name, found `=`"}));
}

TEST(RecoveryStatements, ABrokenStatementInAMethodOfAStructKeepsTheStruct) {
    const Parsed parsed =
        parse_checked("struct S {\n  a: u8\n  fn m() {\n    let = 1\n  }\n  b: u8\n}\n");
    EXPECT_EQ(count_nodes_of(parsed, "StructDecl"), 1U);
    EXPECT_EQ(count_nodes_of(parsed, "ErrorStmt"), 1U);
    EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 0U);
    EXPECT_EQ(parsed.result.diagnostics.size(), 1U);
}

TEST(RecoveryStatements, ATestBodyRecoversLikeAFunctionBody) {
    expect_case({.name = "test body",
                 .source = "test \"t\" { let = 1 }\ntest \"u\" { }\n",
                 .nodes = {"TestDecl 0..20", "BlockStmt 9..20", "ErrorStmt 11..18",
                           "TestDecl 21..33", "BlockStmt 30..33"},
                 .diagnostics = {"NX0102 1:16 expected a name, found `=`"}});
}

TEST(RecoveryStatements, AnExpressionStatementThatIsNoCallIsOneErrorStatement) {
    // NX0103 is a syntax diagnostic too: one for the region, inside its error statement.
    expect_case({.name = "no call",
                 .source = "fn f() { x }\nfn g() { }\n",
                 .nodes = {"FnDecl 0..12", "BlockStmt 7..12", "ErrorStmt 9..10", "FnDecl 13..23",
                           "BlockStmt 20..23"},
                 .diagnostics = {"NX0103 1:10 an expression statement must be a call, a call "
                                 "followed by `?` or `catch`, or a `match`"}});
}

TEST(RecoveryStatements, AStatementAfterACompleteErrorInsideItDoesNotAddADiagnostic) {
    // `x: 1` fails inside the block that the head restriction ended early, and the `{` after it is
    // the rest of the same mistake: one diagnostic.
    const Parsed parsed = parse_checked(
        "struct Point { x: u32 }\nfn f(p: Point) {\n  if p == Point { x: 1 } {\n    return\n  }\n}\n");
    EXPECT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics.front().code, nex::kUnexpectedToken);
}

TEST(RecoveryStatements, AnErrorStatementEndsBeforeTheLineBreakOrTheBrace) {
    const Parsed parsed = parse_checked("fn f() {\n  let = 1\n  a()\n}\n");
    EXPECT_EQ(outline(parsed, true),
              (std::vector<std::string>{"FnDecl 0..26", "BlockStmt 7..26", "ErrorStmt 11..18",
                                        "ExprStmt 21..24"}));
    const Parsed braces = parse_checked("fn f() { let = 1 }\n");
    EXPECT_EQ(outline(braces, true),
              (std::vector<std::string>{"FnDecl 0..18", "BlockStmt 7..18", "ErrorStmt 9..16"}));
}

// ----- The unclosed body rule (D4) -----

struct Ender {
    std::string_view source;
    std::string_view found;
};

void expect_function_body_ends_at(const Ender& row) {
    SCOPED_TRACE(std::string{row.source});
    const std::string source = "fn f() {\n  x()\n" + std::string{row.source} + "\n";
    const Parsed parsed = parse_checked(source);
    EXPECT_EQ(
        diagnostics_of(parsed),
        (std::vector<std::string>{std::format("NX0102 3:1 expected `}}`, found {}", row.found)}));
    const std::vector<std::string> nodes = outline(parsed, true);
    ASSERT_GE(nodes.size(), 2U);
    EXPECT_EQ(nodes.front(), "ErrorDecl 0..14");
    EXPECT_FALSE(nodes[1].starts_with("ErrorDecl"));
    EXPECT_EQ(parsed.result.tree.items().size(), 2U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
}

void expect_type_body_ends_at(std::string_view head, const Ender& row) {
    SCOPED_TRACE(std::string{head} + std::string{row.source});
    const std::string source = std::string{head} + std::string{row.source} + "\n";
    const Parsed parsed = parse_checked(source);
    const std::size_t line = static_cast<std::size_t>(std::ranges::count(head, '\n')) + 1;
    EXPECT_EQ(diagnostics_of(parsed),
              (std::vector<std::string>{
                  std::format("NX0102 {}:1 expected `}}`, found {}", line, row.found)}));
    EXPECT_EQ(parsed.result.tree.items().size(), 2U);
    EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 1U);
}

// A function body that is not closed ends at the first token of an item that no statement starts
// with: one NX0102 "expected `}`" at that token, the function is one error declaration up to it,
// no token is inserted, and the item that starts there parses.
TEST(RecoveryUnclosedBody, EveryTokenThatEndsAFunctionBodyIsPinned) {
    const std::array rows{
        Ender{.source = "struct S { }", .found = "`struct`"},
        Ender{.source = "enum E { A }", .found = "`enum`"},
        Ender{.source = "interface I { }", .found = "`interface`"},
        Ender{.source = "impl I for S { }", .found = "`impl`"},
        Ender{.source = "import a", .found = "`import`"},
        Ender{.source = "type T = u8", .found = "`type`"},
        Ender{.source = "fn g() { }", .found = "`fn`"},
        Ender{.source = "pub fn g() { }", .found = "`pub`"},
        Ender{.source = "@a fn g() { }", .found = "`@`"},
        Ender{.source = "test \"t\" { }", .found = "`test`"},
    };
    EXPECT_EQ(rows.size(), nex::kFunctionBodyEnderKinds.size() + 1U);
    for (const Ender& row : rows) {
        expect_function_body_ends_at(row);
    }
}

// A struct, enum, interface or impl body that is not closed ends at the same tokens, and at the
// two that no member starts with, const and comptime.
TEST(RecoveryUnclosedBody, EveryTokenThatEndsATypeBodyIsPinned) {
    const std::array rows{
        Ender{.source = "struct T { }", .found = "`struct`"},
        Ender{.source = "enum E { A }", .found = "`enum`"},
        Ender{.source = "interface I { }", .found = "`interface`"},
        Ender{.source = "impl I for S { }", .found = "`impl`"},
        Ender{.source = "import a", .found = "`import`"},
        Ender{.source = "type T = u8", .found = "`type`"},
        Ender{.source = "const x = 1", .found = "`const`"},
        Ender{.source = "comptime assert(true)", .found = "`comptime`"},
        Ender{.source = "test \"t\" { }", .found = "`test`"},
    };
    EXPECT_EQ(rows.size(), nex::kTypeBodyEnderKinds.size() + 1U);
    for (const std::string_view head :
         {"struct S {\n  a: u8\n", "enum E {\n  A\n", "interface I {\n  fn m()\n",
          "impl I for S {\n  fn m() { }\n"}) {
        for (const Ender& row : rows) {
            expect_type_body_ends_at(head, row);
        }
    }
}

TEST(RecoveryUnclosedBody, TheTokensThatStartAStatementOrAMemberDoNotEndTheBody) {
    // const and comptime start statements, and fn, pub and @ start members: no diagnostic.
    for (
        const std::string_view source :
        {"fn f() {\n  const x = 1\n  comptime assert(x == 1)\n}\n",
         "struct S {\n  a: u8\n  pub b: u8\n  fn m() { }\n  @inline fn n() { }\n  static fn z() { }\n}\n",
         "impl I for S {\n  fn a() { }\n  pub fn b() { }\n}\n"}) {
        SCOPED_TRACE(std::string{source});
        const Parsed parsed = parse_checked(std::string{source});
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
    }
}

TEST(RecoveryUnclosedBody, AnOperandThatIsWantedEndsTheBodyAtAnEnderAndAKeywordAsANameDoesNot) {
    // Where an expression, a type or a pattern is wanted inside an open bracket (the lexer made no
    // line break), the token ends the body. As a name it is a mistake in its statement.
    const Parsed expression = parse_checked("fn a() {\n  let x = [1,\nstruct S { a: u8 }\n");
    EXPECT_EQ(diagnostics_of(expression),
              (std::vector<std::string>{"NX0102 3:1 expected an expression, found `struct`"}));
    EXPECT_EQ(outline(expression, true).front(), "ErrorDecl 0..22");
    EXPECT_EQ(expression.result.tree.items().size(), 2U);

    const Parsed type = parse_checked("enum E {\n  A\n  B(\nimpl I for S { }\n");
    EXPECT_EQ(diagnostics_of(type),
              (std::vector<std::string>{"NX0102 4:1 expected a type, found `impl`"}));
    EXPECT_EQ(type.result.tree.items().size(), 2U);

    const Parsed name = parse_checked("fn host() {\n  let fn = 3\n}\nfn next() { }\n");
    EXPECT_EQ(diagnostics_of(name),
              (std::vector<std::string>{"NX0102 2:7 expected a name, found `fn`"}));
    EXPECT_EQ(outline(name, true).at(2), "ErrorStmt 14..24");
    EXPECT_EQ(name.result.tree.items().size(), 2U);
}

TEST(RecoveryUnclosedBody, ATestItemInsideAnOpenCallEndsTheBodyAndATestNameDoesNot) {
    const Parsed item = parse_checked("fn a() {\n  f(\ntest \"t\" { }\n");
    EXPECT_EQ(diagnostics_of(item),
              (std::vector<std::string>{"NX0102 3:1 expected an expression, found `test`"}));
    EXPECT_EQ(outline(item, true),
              (std::vector<std::string>{"ErrorDecl 0..13", "TestDecl 14..26", "BlockStmt 23..26"}));
    // `test` alone is a name, so a call that holds it is valid.
    const Parsed name = parse_checked("fn g() {\n  f(\n  test)\n}\n");
    EXPECT_TRUE(name.result.diagnostics.empty());
}

// The stale bracket: the lexer's rule R is off inside a brace, so the `(` of `f(` is still open at
// the second `fn`, and no line break comes before it. The parser tests the token at the cursor:
// `fn` where an expression is wanted ends the body, with one NX0102 at it. It does not need a line
// break between a region and the item after it, so `fn b` and `fn c` parse, and no diagnostic is
// made for either.
TEST(RecoveryUnclosedBody, AStaleBracketInAnUnclosedBraceDoesNotHideTheItemsAfterIt) {
    expect_case({.name = "stale bracket",
                 .source = "fn a() {\n  f(\nfn b() { }\nfn c() { }\n",
                 .nodes = {"ErrorDecl 0..13", "FnDecl 14..24", "BlockStmt 21..24", "FnDecl 25..35",
                           "BlockStmt 32..35"},
                 .diagnostics = {"NX0102 3:1 expected an expression, found `fn`"}});
}

// ----- An unclosed brace of a constant -----

// The `{` of a struct literal or a match in a constant is not closed, and items follow. Spec: the
// independent valid items still parse. The tokens that end a function body end the brace too, so
// there is one NX0102 at the first of them ("expected `}`"), the constant is one error declaration
// up to it, and the items that follow parse. (The brace is read as a body of the module: see
// Body::module_brace in detail/parser_state.hpp, and braced_item in parser_recovery.hpp for the
// scan.)
TEST(RecoveryUnclosedBrace, AStructLiteralOfAConstantEndsAtTheNextItem) {
    expect_case({.name = "h",
                 .source = "const c = Foo {\n    x: 1\n\nfn good() { }\nfn good2() { }",
                 .nodes = {"ErrorDecl 0..24", "FnDecl 26..39", "BlockStmt 36..39", "FnDecl 40..54",
                           "BlockStmt 51..54"},
                 .diagnostics = {"NX0102 4:1 expected `}`, found `fn`"}});
}

TEST(RecoveryUnclosedBrace, AMatchOfAConstantEndsAtTheNextItem) {
    expect_case({.name = "l",
                 .source = "const c = match x {\n    .a => 1\n\nfn good() { }\nfn good2() { }",
                 .nodes = {"ErrorDecl 0..31", "FnDecl 33..46", "BlockStmt 43..46", "FnDecl 47..61",
                           "BlockStmt 58..61"},
                 .diagnostics = {"NX0102 4:1 expected `}`, found `fn`"}});
}

TEST(RecoveryUnclosedBrace, AStructLiteralInAFunctionIsOneDiagnosticForOneMistake) {
    // The function is one error declaration up to the `fn`, and both functions after it parse.
    expect_case({.name = "j",
                 .source = "fn a() {\n  let c = Foo {\n    x: 1\n\nfn good() { }\nfn good2() { }",
                 .nodes = {"ErrorDecl 0..33", "FnDecl 35..48", "BlockStmt 45..48", "FnDecl 49..63",
                           "BlockStmt 60..63"},
                 .diagnostics = {"NX0102 5:1 expected `}`, found `fn`"}});
}

// An unclosed brace, then the item, then one more function: one diagnostic at the item, and the
// brace is the only error node.
void expect_brace_ends_at(std::string_view head, const Ender& row, bool crlf) {
    SCOPED_TRACE(std::string{head} + std::string{row.source});
    const std::string lf = std::string{head} + std::string{row.source} + "\nfn after() { }\n";
    const Parsed parsed = parse_checked(crlf ? with_crlf(lf) : lf);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics.front().message,
              std::format("expected `}}`, found {}", row.found));
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
    EXPECT_EQ(parsed.result.tree.items().size(), 3U);
    EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 1U);
    EXPECT_EQ(outline(parsed, false).front(), "ErrorDecl");
}

TEST(RecoveryUnclosedBrace, EveryTokenThatStartsAnItemEndsTheBrace) {
    const std::array rows{
        Ender{.source = "pub fn good() { }", .found = "`pub`"},
        Ender{.source = "@inline fn good() { }", .found = "`@`"},
        Ender{.source = "struct S { }", .found = "`struct`"},
        Ender{.source = "enum E { A }", .found = "`enum`"},
        Ender{.source = "interface I { }", .found = "`interface`"},
        Ender{.source = "impl I for S { }", .found = "`impl`"},
        Ender{.source = "import a", .found = "`import`"},
        Ender{.source = "type T = u8", .found = "`type`"},
        Ender{.source = "test \"t\" { }", .found = "`test`"},
    };
    for (const std::string_view head :
         {"const c = Foo {\n  x: 1\n\n", "const c = match x {\n  .a => 1\n\n",
          "fn a() {\n  let c = Foo {\n  x: 1\n\n"}) {
        for (const Ender& row : rows) {
            expect_brace_ends_at(head, row, false);
            expect_brace_ends_at(head, row, true);
        }
    }
}

TEST(RecoveryUnclosedBrace, AnUnclosedParenthesisInsideTheBraceDoesNotHideTheNextItem) {
    // The lexer's rule R is off inside a brace, so the `(` is still open at the next item: the
    // item that starts there ends the brace where an expression is wanted.
    expect_case(
        {.name = "nested paren",
         .source = "const c = Foo {\n x: f(1,\n\nstruct S { }\nfn after() { }\n",
         .nodes = {"ErrorDecl 0..24", "StructDecl 26..38", "FnDecl 39..53", "BlockStmt 50..53"},
         .diagnostics = {"NX0102 4:1 expected an expression, found `struct`"}});
}

TEST(RecoveryUnclosedBrace, AnErrorInsideTheBraceEndsItAtTheNextItemToo) {
    // The mistake is skipped, not an unclosed brace: the scan stops at the line break before the
    // item.
    expect_case({.name = "skip",
                 .source = "const c = Foo {\n x: 1 +* 2\n\npub fn good() { }\n",
                 .nodes = {"ErrorDecl 0..26", "FnDecl 28..45", "BlockStmt 42..45"},
                 .diagnostics = {"NX0102 2:8 expected an expression, found `*`"}});
}

TEST(RecoveryUnclosedBrace, TheBraceThatIsOpenAtTheEndOfTheFileIsReportedOnce) {
    expect_case(
        {.name = "eof struct literal",
         .source = "const c = Foo {\n x: 1\n",
         .nodes = {"ErrorDecl 0..21"},
         .diagnostics = {"NX0102 3:1 expected `,`, a line break or `}`, found the end of the "
                         "file"}});
    expect_case(
        {.name = "eof match",
         .source = "const c = match x {\n .a => 1\n",
         .nodes = {"ErrorDecl 0..28"},
         .diagnostics = {"NX0102 3:1 expected `,`, a line break or `}`, found the end of the "
                         "file"}});
}

// A documented limitation: where a field name is wanted, a keyword that starts an item ends the
// brace, even when the literal is balanced. The constant is one error declaration up to the `{`,
// and the rest of the line, `fn: 1 }`, is a region of its own: two diagnostics for the one
// mistake. (A keyword is never a field name, so the mistake is rare.)
TEST(RecoveryUnclosedBrace, AKeywordAsAFieldNameInABalancedLiteralIsTwoRegions) {
    const Parsed parsed = parse_checked("const c = Foo { fn: 1 }\nfn after() { }\n");
    EXPECT_EQ(parsed.result.diagnostics.size(), 2U);
    EXPECT_EQ(parsed.result.tree.items().size(), 3U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 2U);
}

// ----- Limitations that are documented, and pinned so that a change of them is seen -----

// An error region has the diagnostic, and the rest of the same mistake has none: a token that
// cannot follow a statement or an item that held a region of its own is a silent error node
// (counted in ParseStats::silent_regions). The tokens that follow `}` on the same line are such a
// rest, and so is a valid item on the same line: the parser needs no line break between the region
// and what follows it, but a complete item after a region is swallowed when it does not start the
// line.
TEST(RecoveryLimits, TokensAfterTheClosingBraceOfAFunctionWithARegionAreASilentErrorDeclaration) {
    // `garbage` is a silent ErrorDecl: one diagnostic for the function, and `fn b` parses.
    expect_case({.name = "d",
                 .source = "fn a() {\n    let = 1\n}  garbage\nfn b() { }\n",
                 .nodes = {"FnDecl 0..22", "BlockStmt 7..22", "ErrorStmt 13..20",
                           "ErrorDecl 24..31", "FnDecl 32..42", "BlockStmt 39..42"},
                 .diagnostics = {"NX0102 2:9 expected a name, found `=`"}});
    const Parsed parsed = parse_checked("fn a() {\n    let = 1\n}  garbage\nfn b() { }\n");
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 2U);
    EXPECT_EQ(parsed.result.parse_stats.silent_regions, 1U);
}

TEST(RecoveryLimits, AValidItemOnTheLineOfAFunctionWithARegionIsSwallowedSilently) {
    // The valid `fn b() { }` after the `}` on the same line is part of the silent ErrorDecl: the
    // parser needs the line break that the lexer only emits at the end of a line.
    expect_case({.name = "o",
                 .source = "fn a() { let = 1 } fn b() { }\nfn c() { }\n",
                 .nodes = {"FnDecl 0..18", "BlockStmt 7..18", "ErrorStmt 9..16", "ErrorDecl 19..29",
                           "FnDecl 30..40", "BlockStmt 37..40"},
                 .diagnostics = {"NX0102 1:14 expected a name, found `=`"}});
    const Parsed parsed = parse_checked("fn a() { let = 1 } fn b() { }\nfn c() { }\n");
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 2U);
    EXPECT_EQ(parsed.result.parse_stats.silent_regions, 1U);
}

// A method of an impl with no closing brace: the `fn` ends the method as it ends a function body
// (the `fn pub @` enders), so the impl ends there, the two methods that follow are functions of the
// module, and the `}` that was the impl's is a stray token of its own: two diagnostics for the one
// missing `}`. Recovery of a member is out of scope (a broken member is the whole declaration).
TEST(RecoveryLimits, AMethodWithNoClosingBraceEndsTheImplAndLeavesAStrayBrace) {
    expect_case(
        {.name = "c",
         .source = "impl X for Y {\n    fn a() {\n        let x = 1\n\n    fn b() { }\n"
                   "    fn c() { }\n}\nfn d() { }\n",
         .nodes = {"ErrorDecl 0..45", "FnDecl 51..61", "BlockStmt 58..61", "FnDecl 66..76",
                   "BlockStmt 73..76", "ErrorDecl 77..78", "FnDecl 79..89", "BlockStmt 86..89"},
         .diagnostics = {"NX0102 5:5 expected `}`, found `fn`",
                         "NX0102 7:1 expected a line break or the end of the file, found `}`"}});
}

// There is no ErrorArm node: an arm that cannot be read makes the constant one error declaration,
// up to the end of the line of the failure (here the arm after the `+` at the line break), and the
// item after it parses.
TEST(RecoveryLimits, ABrokenMatchArmMakesTheWholeConstantOneErrorDeclaration) {
    expect_case({.name = "r",
                 .source = "const c = match x {\n  .a => 1 +\n  .b => 2\n}\nfn ok() { }\n",
                 .nodes = {"ErrorDecl 0..43", "FnDecl 44..55", "BlockStmt 52..55"},
                 .diagnostics = {"NX0102 3:6 expected `,`, a line break or `}`, found `=>`"}});
}

// ----- Items that an unclosed list, brace or call must not hide (slice 3, step 20) -----

// The source, in LF and CR LF form: that one diagnostic, one error declaration, which is the first
// item, and that many items in all.
void expect_one_error_first(std::string_view lf, const std::string& diagnostic, std::size_t items) {
    for (const std::string& source : {std::string{lf}, with_crlf(lf)}) {
        SCOPED_TRACE(source);
        const Parsed parsed = parse_checked(source);
        EXPECT_EQ(diagnostics_of(parsed), std::vector<std::string>{diagnostic});
        EXPECT_EQ(parsed.result.tree.items().size(), items);
        EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 1U);
        const std::vector<std::string> nodes = outline(parsed, false);
        EXPECT_EQ(nodes.empty() ? std::string{} : nodes.front(), "ErrorDecl");
    }
}

// No diagnostic, in LF and CR LF form.
void expect_valid(std::string_view lf) {
    for (const std::string& source : {std::string{lf}, with_crlf(lf)}) {
        SCOPED_TRACE(source);
        const Parsed parsed = parse_checked(source);
        EXPECT_EQ(diagnostics_of(parsed), std::vector<std::string>{});
        EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
    }
}

TEST(RecoveryImportList, AnUnclosedListBeforeTwoFunctions) {
    expect_case({.name = "import list",
                 .source = "import a.{x\nfn good() {}\nfn last() {}\n",
                 .nodes = {"ErrorDecl 0..11", "FnDecl 12..24", "BlockStmt 22..24", "FnDecl 25..37",
                           "BlockStmt 35..37"},
                 .diagnostics = {"NX0102 1:12 expected `,` or `}`, found a line break"}});
}

// Every token that starts an item, after each place of an unclosed list. After a `,` or a `{` the
// lexer makes no line break, so the item starts where a name is wanted.
TEST(RecoveryImportList, EveryItemStartEndsAnUnclosedList) {
    const std::array rows{
        Ender{.source = "fn good() {}", .found = "`fn`"},
        Ender{.source = "pub fn good() {}", .found = "`pub`"},
        Ender{.source = "@inline fn good() {}", .found = "`@`"},
        Ender{.source = "struct S { }", .found = "`struct`"},
        Ender{.source = "enum E { A }", .found = "`enum`"},
        Ender{.source = "interface I { }", .found = "`interface`"},
        Ender{.source = "impl I for S { }", .found = "`impl`"},
        Ender{.source = "import b", .found = "`import`"},
        Ender{.source = "type T = u8", .found = "`type`"},
        Ender{.source = "const k = 1", .found = "`const`"},
        Ender{.source = "comptime assert(true)", .found = "`comptime`"},
        Ender{.source = "test \"t\" { }", .found = "`test`"},
    };
    EXPECT_EQ(rows.size(), nex::kItemStartKinds.size() + 1U);
    for (const Ender& row : rows) {
        const std::string tail = std::string{row.source} + "\nfn last() {}\n";
        expect_one_error_first("import a.{x\n" + tail,
                               "NX0102 1:12 expected `,` or `}`, found a line break", 3);
        expect_one_error_first("import a.{x,\n" + tail,
                               std::format("NX0102 2:1 expected a name, found {}", row.found), 3);
        expect_one_error_first("import a.{\n" + tail,
                               std::format("NX0102 2:1 expected a name, found {}", row.found), 3);
        // `as` is no continuation token: the lexer makes a line break after it.
        expect_one_error_first("import a.{x as\n" + tail,
                               "NX0102 1:15 expected a name, found a line break", 3);
    }
}

TEST(RecoveryImportList, AKeywordOnTheLineOfTheListIsAWrongItem) {
    expect_one_error_first("import a.{x, fn}\nfn ok() {}\n",
                           "NX0102 1:14 expected a name, found `fn`", 2);
}

TEST(RecoveryImportList, MultiLineListsStayValid) {
    for (const std::string_view source :
         {"import a.{\n    x,\n    y as z,\n}\nfn f() {}\n", "import a.{\n    x,\n    test\n}\n",
          "import a.{test,\n    test as u,\n}\n", "import a.{x, y}\nimport b.{\n    z\n}\n"}) {
        expect_valid(source);
    }
}

// The source, in LF and CR LF form: one diagnostic, two items, no error declaration and one error
// statement.
void expect_one_error_statement(std::string_view lf) {
    for (const std::string& source : {std::string{lf}, with_crlf(lf)}) {
        SCOPED_TRACE(source);
        const Parsed parsed = parse_checked(source);
        EXPECT_EQ(parsed.result.diagnostics.size(), 1U);
        EXPECT_EQ(parsed.result.tree.items().size(), 2U);
        EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 0U);
        EXPECT_EQ(count_nodes_of(parsed, "ErrorStmt"), 1U);
    }
}

// An unclosed brace of a constant: `const` and `comptime` start no field and no arm, so they end
// the brace as the other item starts do.
TEST(RecoveryUnclosedBrace, ConstAndComptimeEndTheBraceOfAConstant) {
    expect_case({.name = "match",
                 .source = "const x = match a {\n    .a => 1\nconst y = 2\ncomptime assert(true)\n"
                           "fn f() {}\n",
                 .nodes = {"ErrorDecl 0..31", "ConstDecl 32..43", "ComptimeAssert 44..65",
                           "FnDecl 66..75", "BlockStmt 73..75"},
                 .diagnostics = {"NX0102 3:1 expected `}`, found `const`"}});
    expect_case({.name = "struct literal",
                 .source = "const x = S {\n    a: 1\nconst y = 2\ncomptime assert(true)\n"
                           "fn f() {}\n",
                 .nodes = {"ErrorDecl 0..22", "ConstDecl 23..34", "ComptimeAssert 35..56",
                           "FnDecl 57..66", "BlockStmt 64..66"},
                 .diagnostics = {"NX0102 3:1 expected `}`, found `const`"}});
    for (const std::string_view head :
         {"const x = match a {\n    .a => 1\n", "const x = S {\n    a: 1\n"}) {
        expect_one_error_first(std::string{head} + "comptime assert(true)\nfn f() {}\n",
                               "NX0102 3:1 expected `}`, found `comptime`", 3);
    }
}

// The same where the mistake is not the missing `}` itself: the scan of the region ends before the
// line that starts with `const` or `comptime`, and where the lexer made no line break, the word on
// a new line ends the brace.
TEST(RecoveryUnclosedBrace, ConstAndComptimeEndARegionInTheBraceOfAConstant) {
    for (const std::string_view next : {"const y = 2", "comptime assert(true)"}) {
        const std::string tail = std::string{next} + "\nfn f() {}\n";
        expect_one_error_first("const x = S {\n    a: )\n" + tail,
                               "NX0102 2:8 expected an expression, found `)`", 3);
        expect_one_error_first("const x = match a {\n    .a => )\n" + tail,
                               "NX0102 2:11 expected an expression, found `)`", 3);
        expect_one_error_first("const x = S {\n    a\n" + tail,
                               "NX0102 2:6 expected `:`, found a line break", 3);
    }
    expect_one_error_first("const x = match a {\n    .a => g(1\nconst y = 2\nfn f() {}\n",
                           "NX0102 3:1 expected `,` or `)`, found `const`", 3);
    expect_one_error_first("const x = S {\n    a: g(1\ncomptime assert(true)\nfn f() {}\n",
                           "NX0102 3:1 expected `,` or `)`, found `comptime`", 3);
}

// A block inside a match arm or a catch of a constant holds `const` and `comptime` statements, so
// an error of the constant does not end at one of them.
TEST(RecoveryUnclosedBrace, AnErrorBeforeABlockDoesNotSplitTheConstantAtAStatementOfIt) {
    const std::string block = "{\n        const y = 1\n        comptime assert(true)\n"
                              "        const z = 2\n    }\n}\nfn f() {}\n";
    expect_one_error_first("const x = match a {\n    .a => ),\n    .b => " + block,
                           "NX0102 2:11 expected an expression, found `)`", 2);
    expect_one_error_first("const x = S {\n    a: ),\n    b: load() catch " + block,
                           "NX0102 2:8 expected an expression, found `)`", 2);
    expect_one_error_first("const x = S {\n    a: ),\n    b: load() catch |e| " + block,
                           "NX0102 2:8 expected an expression, found `)`", 2);
    // A brace inside the block is part of it.
    expect_one_error_first("const x = match a {\n    .a => ),\n    .b => {\n        {\n"
                           "        }\n        const y = 1\n    }\n}\nfn f() {}\n",
                           "NX0102 2:11 expected an expression, found `)`", 2);
    // After the block the constant ends at `const` again.
    expect_one_error_first("const x = match a {\n    .a => ),\n    .b => {\n        const y = 1\n"
                           "    }\nconst k = 2\nfn f() {}\n",
                           "NX0102 2:11 expected an expression, found `)`", 3);
}

TEST(RecoveryUnclosedBrace, AnErrorInsideABlockOfAConstantIsOneErrorStatement) {
    for (const std::string_view source :
         {"const x = match a {\n    .a => {\n        let = 1\n        const y = 2\n"
          "        comptime assert(true)\n    }\n}\nfn f() {}\n",
          "const x = load() catch {\n    g(1 2)\n    const y = 2\n    comptime assert(true)\n}\n"
          "fn f() {}\n"}) {
        SCOPED_TRACE(std::string{source});
        expect_one_error_statement(source);
        // The statements after the error stay statements of the block.
        const Parsed parsed = parse_checked(std::string{source});
        EXPECT_EQ(count_nodes_of(parsed, "ConstStmt"), 1U);
        EXPECT_EQ(count_nodes_of(parsed, "ComptimeAssert"), 1U);
    }
}

TEST(RecoveryUnclosedBrace, ValidBlocksInAConstantKeepTheirStatements) {
    expect_valid("const x = match a {\n    .a => {\n        const y = 1\n"
                 "        comptime assert(true)\n    }\n    .b => load() catch {\n"
                 "        const z = 2\n    }\n}\nfn f() {}\n");
}

// An unclosed `(` or `[` hides the line breaks, so the item on the next line is found where `)`,
// `]` or `,` is wanted: the body ends there, as at an operand.
TEST(RecoveryUnclosedBody, AnUnclosedCallBeforeTwoFunctions) {
    expect_case({.name = "call",
                 .source = "fn foo() {\n    g(1\nfn good() {}\nfn last() {}\n",
                 .nodes = {"ErrorDecl 0..18", "FnDecl 19..31", "BlockStmt 29..31", "FnDecl 32..44",
                           "BlockStmt 42..44"},
                 .diagnostics = {"NX0102 3:1 expected `,` or `)`, found `fn`"}});
}

TEST(RecoveryUnclosedBody, EveryEnderOnANewLineEndsTheBodyWhereAClosingBracketIsWanted) {
    const std::array rows{
        Ender{.source = "struct S { }", .found = "`struct`"},
        Ender{.source = "enum E { A }", .found = "`enum`"},
        Ender{.source = "interface I { }", .found = "`interface`"},
        Ender{.source = "impl I for S { }", .found = "`impl`"},
        Ender{.source = "import a", .found = "`import`"},
        Ender{.source = "type T = u8", .found = "`type`"},
        Ender{.source = "fn good() { }", .found = "`fn`"},
        Ender{.source = "pub fn good() { }", .found = "`pub`"},
        Ender{.source = "@a fn good() { }", .found = "`@`"},
        Ender{.source = "test \"t\" { }", .found = "`test`"},
    };
    EXPECT_EQ(rows.size(), nex::kFunctionBodyEnderKinds.size() + 1U);
    const std::array<std::pair<std::string_view, std::string_view>, 6> open{{
        {"g(1", "`,` or `)`"},
        {"let v = a[1", "`]`"},
        {"let v = a[1..2", "`]`"},
        {"let v = [1, 2", "`,` or `]`"},
        {"let v = (1", "`)`"},
        {"a[0] = g(b[i", "`]`"},
    }};
    for (const Ender& row : rows) {
        for (const auto& [statement, wanted] : open) {
            expect_one_error_first(
                std::format("fn foo() {{\n    {}\n{}\nfn last() {{}}\n", statement, row.source),
                std::format("NX0102 3:1 expected {}, found {}", wanted, row.found), 3);
        }
    }
}

// A struct body ends in the same way at its own enders.
TEST(RecoveryUnclosedBody, AnEnderOnANewLineEndsATypeBodyWhereAClosingBracketIsWanted) {
    expect_one_error_first("struct S {\n    a: [u8; 4\nconst y = 2\nfn last() {}\n",
                           "NX0102 3:1 expected `]`, found `const`", 3);
}

// A keyword used as a name on the line of the statement is a wrong statement, and `test` without a
// string is a name wherever it is.
TEST(RecoveryUnclosedBody, AKeywordOnTheLineOfTheStatementIsAWrongStatement) {
    for (const std::string_view statement : {"g(1 fn)", "let v = a[1 struct]", "g(1 test \"t\")"}) {
        expect_one_error_statement(
            std::format("fn foo() {{\n    {}\n}}\nfn next() {{}}\n", statement));
    }
    expect_valid("fn foo() {\n    g(1,\n        test\n    )\n    let v = a[\n        1\n    ]\n"
                 "    let w = [\n        1,\n        2\n    ]\n}\n");
}

// `test` before a string at the start of a line is the item, also outside every body, where the
// lexer made no line break before it (recovery rule R does not know `test`).
TEST(RecoveryItems, ATestItemAfterAnUnfinishedConstantStays) {
    expect_case({.name = "const",
                 .source = "const x =\ntest \"ok\" {}\nfn ok() {}\n",
                 .nodes = {"ErrorDecl 0..9", "TestDecl 10..22", "BlockStmt 20..22", "FnDecl 23..33",
                           "BlockStmt 31..33"},
                 .diagnostics = {"NX0102 2:1 expected an expression, found `test`"}});
    expect_one_error_first("type T =\ntest \"ok\" {}\nfn ok() {}\n",
                           "NX0102 2:1 expected a type, found `test`", 3);
}

TEST(RecoveryItems, TestWithoutAStringStaysAName) {
    for (const std::string_view source :
         {"const x = test\n", "const x =\ntest\n", "const x =\n    test\nfn ok() {}\n",
          "type T =\ntest\n"}) {
        expect_valid(source);
    }
}

// ----- A keyword used as a name on a line of its own -----

// A word that starts an item begins a line, but what follows it is not what its item needs: it is
// a name that is wrong, not an item. One diagnostic, the declaration is one error node, and what
// follows it stays.
TEST(RecoveryKeywordName, AParameterNamedByAKeywordOnItsOwnLine) {
    expect_one_error_first("impl I for S {\n    read fn a(x: i32,\n        type: i32) {}\n"
                           "    pub fn new() {}\n}\nfn ok() {}\n",
                           "NX0102 3:9 expected a name, found `type`", 2);
    expect_one_error_first("interface I {\n    fn a(x: i32,\n        type: i32)\n    fn b()\n"
                           "    fn c()\n    fn d()\n}\nfn ok() {}\n",
                           "NX0102 3:9 expected a name, found `type`", 2);
    // At the module level the lexer makes a line break before the word (rule R), inside the `(`.
    expect_one_error_first("fn a(x: i32,\n    type: i32) {}\nfn ok() {}\n",
                           "NX0102 1:13 expected a name, found a line break", 2);
}

// After the mistake, the scan of the region passes such a word too.
TEST(RecoveryKeywordName, ARegionDoesNotEndAtAKeywordThatStartsNoItem) {
    expect_one_error_first("impl I for S {\n    fn a(x y,\n        type: i32,\n        struct)\n"
                           "    {}\n    pub fn new() {}\n}\nfn ok() {}\n",
                           "NX0102 2:12 expected `:`, found a name", 2);
    expect_one_error_first("import a.{\n    x y\n    type,\n    fn,\n}\nfn ok() {}\n",
                           "NX0102 2:7 expected `,` or `}`, found a name", 2);
    expect_one_error_first("const x = S {\n    a: )\n    const,\n    comptime: 1\n    type,\n}\n"
                           "fn ok() {}\n",
                           "NX0102 2:8 expected an expression, found `)`", 2);
    expect_one_error_statement("fn f() {\n    g(1 2,\n        fn)\n    y()\n}\nfn ok() {}\n");
}

TEST(RecoveryKeywordName, AnImportItemOrAFieldNamedByAKeywordOnItsOwnLine) {
    for (const std::string_view word : {"type", "const", "fn", "struct", "enum", "interface",
                                        "impl", "import", "pub", "comptime", "@"}) {
        const std::string name = std::format("expected a name, found `{}`", word);
        expect_one_error_first(
            std::format("import a.{{\n    x,\n    {},\n    y,\n}}\nfn ok() {{}}\n", word),
            "NX0102 3:5 " + name, 2);
        expect_one_error_first(
            std::format("const x = S {{\n    a: 1,\n    {}: 2,\n}}\nfn ok() {{}}\n", word),
            "NX0102 3:5 " + name, 2);
        // With a line break for a separator.
        expect_one_error_first(
            std::format("const x = S {{\n    a: 1\n    {}: 2\n}}\nfn ok() {{}}\n", word),
            "NX0102 3:5 " + name, 2);
        expect_one_error_first(std::format("import a.{{\n    x\n    {},\n}}\nfn ok() {{}}\n", word),
                               "NX0102 2:6 expected `,` or `}`, found a line break", 2);
    }
    expect_one_error_first("const x = match a {\n    .a => 1,\n    const => 2,\n}\nfn ok() {}\n",
                           "NX0102 3:5 expected a pattern, found `const`", 2);
    expect_one_error_first("const x = S { const: 1 }\nfn ok() {}\n",
                           "NX0102 1:15 expected a name, found `const`", 2);
}

// The source, in LF and CR LF form: one diagnostic, and two items of which one is an error.
void expect_one_error_declaration_of_two(std::string_view lf) {
    for (const std::string& source : {std::string{lf}, with_crlf(lf)}) {
        SCOPED_TRACE(source);
        const Parsed parsed = parse_checked(source);
        EXPECT_EQ(parsed.result.diagnostics.size(), 1U);
        EXPECT_EQ(parsed.result.tree.items().size(), 2U);
        EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 1U);
    }
}

TEST(RecoveryKeywordName, AStatementOfAFunctionWithAKeywordOnItsOwnLine) {
    for (const std::string_view statement :
         {"type: u8", "type", "fn,", "fn(1)", "const,", "comptime, 1", "comptime x", "pub x",
          "struct)", "@,", "impl = 1", "import: 1", "g(1\n    type)", "g(1\n    fn: 2)",
          "let v = a[1\n    struct]", "let v = x.\n    type", "let v = x.\n    fn"}) {
        SCOPED_TRACE(std::string{statement});
        expect_one_error_statement(
            std::format("fn f() {{\n    x()\n    {}\n}}\nfn ok() {{}}\n", statement));
    }
    // A public field of that name.
    expect_one_error_first("struct S {\n    a: u8\n    pub type: u8\n}\nfn ok() {}\n",
                           "NX0102 3:9 expected a field or a method, found `type`", 2);
    // The last statement of the block, and a member of a type body.
    expect_one_error_statement("fn f() {\n    type\n}\nfn ok() {}\n");
    for (const std::string_view head : {"struct S {\n    a: u8\n", "enum E {\n    A\n"}) {
        for (const std::string_view member : {"type: u8", "const,", "comptime: u8", "struct"}) {
            expect_one_error_declaration_of_two(
                std::format("{}    {}\n}}\nfn ok() {{}}\n", head, member));
        }
    }
}

// The other direction: the forms of an item that the other tests of this file do not have. Where
// the item is one of a member only, or not of this grammar, it has a diagnostic of its own.
TEST(RecoveryKeywordName, EveryFormThatAnItemStartsWithStillEndsTheBody) {
    const std::array rows{
        Ender{.source = "pub static fn good() {}", .found = "`pub`"},
        Ender{.source = "pub read fn good() {}", .found = "`pub`"},
        Ender{.source = "pub mut fn good() {}", .found = "`pub`"},
        Ender{.source = "pub take fn good() {}", .found = "`pub`"},
        Ender{.source = "pub struct S {}", .found = "`pub`"},
        Ender{.source = "pub enum E { A }", .found = "`pub`"},
        Ender{.source = "pub interface I {}", .found = "`pub`"},
        Ender{.source = "pub type T = u8", .found = "`pub`"},
        Ender{.source = "pub const k = 1", .found = "`pub`"},
        Ender{.source = "pub import a", .found = "`pub`"},
        Ender{.source = "impl<T> I for S {}", .found = "`impl`"},
    };
    for (const Ender& row : rows) {
        const std::string lf = std::format("fn f() {{\n    g(1\n{}\n", row.source);
        for (const std::string& form : {lf, with_crlf(lf)}) {
            SCOPED_TRACE(form);
            const Parsed parsed = parse_checked(form);
            const std::vector<std::string> shown = diagnostics_of(parsed);
            EXPECT_EQ(shown.empty() ? std::string{} : shown.front(),
                      std::format("NX0102 3:1 expected `,` or `)`, found {}", row.found));
            EXPECT_EQ(outline(parsed, false).front(), "ErrorDecl");
        }
    }
}

// `test` before a string is an item only where it begins a line.
TEST(RecoveryKeywordName, TestAndAStringOnTheLineOfAConstantIsNoItem) {
    // The constant is complete, and the string that follows it is the mistake.
    expect_case(
        {.name = "one line",
         .source = "const x = test \"a\"\nfn ok() {}\n",
         .nodes = {"ConstDecl 0..14", "ErrorDecl 15..18", "FnDecl 19..29", "BlockStmt 27..29"},
         .diagnostics = {"NX0102 1:16 expected a line break or the end of the file, found "
                         "a literal"}});
}

// A documented limitation: a wrong token before the end of a line, with a ( left open inside the
// brace of a constant, leaves no line break for the scan to stop at, so a later `const` or `fn` is
// part of the one error declaration.
TEST(RecoveryLimits, AWrongTokenInAnOpenCallOfAConstantHidesTheNextItems) {
    expect_one_error_first("const x = match a {\n    .a => g(1 2\nconst y = 2\nfn f() {}\n",
                           "NX0102 2:15 expected `,` or `)`, found a literal", 1);
}

// The source, in LF and CR LF form: two diagnostics, and the constant that the split left.
void expect_the_constant_split_in_two(std::string_view lf) {
    for (const std::string& source : {std::string{lf}, with_crlf(lf)}) {
        SCOPED_TRACE(source);
        const Parsed parsed = parse_checked(source);
        EXPECT_EQ(parsed.result.diagnostics.size(), 2U);
        EXPECT_EQ(count_nodes_of(parsed, "ConstDecl"), 1U);
        EXPECT_EQ(count_nodes_of(parsed, "FnDecl"), 1U);
    }
}

// A documented limitation (ruling 23): a block is the `{` after `=>`, `catch` or the `|` of a
// capture. After a mistyped introducer it is not seen as a block, so a `const` on a later line of
// it ends the broken constant early, and the rest of the block is a second mistake.
TEST(RecoveryLimits, ABlockAfterAMistypedIntroducerIsNotSeenAsABlock) {
    for (const std::string_view source :
         {"const x = match a {\n    .a -> {\n        g()\n        const y = 1\n    }\n}\n"
          "fn f() {}\n",
          "const x = match a {\n    .a = {\n        g()\n        const y = 1\n    }\n}\n"
          "fn f() {}\n",
          "const x = S {\n    a: load() catch |e {\n        g()\n        const y = 1\n    }\n}\n"
          "fn f() {}\n"}) {
        expect_the_constant_split_in_two(source);
    }
}

// ----- What recovery leaves alone -----

TEST(RecoveryUnchanged, MultiLineListsAndContextualWordsAreValid) {
    for (
        const std::string_view source :
        {"fn f(\n  a: u8,\n  b: u8\n) { }\nfn g() {\n  f(\n  test)\n}\n",
         "fn f() {\n  const x = 1\n  comptime assert(x == 1)\n  let read = 1\n  let mut = 2\n  let edit = 3\n"
         "  let take = 3\n  let test = 4\n  let assert = 5\n}\n"}) {
        SCOPED_TRACE(std::string{source});
        const Parsed parsed = parse_checked(std::string{source});
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
        EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
        EXPECT_EQ(parsed.result.lex_stats.recovery_breaks, 0U);
    }
}

// ----- A malformed token of the lexer -----

// The NX0101 alone, and the node that stands for the token.
void expect_lexical_alone(std::string_view source, std::span<const std::string_view> nodes,
                          std::uint64_t regions) {
    SCOPED_TRACE(std::string{source});
    const Parsed parsed = parse_checked(std::string{source});
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics.front().code, nex::codes::kMalformedToken);
    EXPECT_EQ(outline(parsed, true), std::vector<std::string>(nodes.begin(), nodes.end()));
    EXPECT_EQ(parsed.result.parse_stats.error_regions, regions);
}

TEST(RecoveryMalformedToken, StandsForOneOperandOneTypeOrOnePattern) {
    expect_lexical_alone("const c = $\n",
                         std::to_array<std::string_view>({"ConstDecl 0..11", "ErrorExpr 10..11"}),
                         0);
    expect_lexical_alone(
        "type T = $\n", std::to_array<std::string_view>({"TypeAlias 0..10", "ErrorType 9..10"}), 0);
    expect_lexical_alone(
        "fn f() {\n  match x { $ => 1 }\n}\n",
        std::to_array<std::string_view>(
            {"FnDecl 0..31", "BlockStmt 7..31", "ExprStmt 11..29", "ErrorPattern 21..22"}),
        0);
    expect_lexical_alone("const c = a + $\n",
                         std::to_array<std::string_view>({"ConstDecl 0..15", "ErrorExpr 14..15"}),
                         0);
}

TEST(RecoveryMalformedToken, StandsForANameAndMakesNoDiagnosticOfItsOwn) {
    expect_lexical_alone("fn $() { }\n",
                         std::to_array<std::string_view>({"FnDecl 0..10", "BlockStmt 7..10"}), 0);
    expect_lexical_alone("struct $ { }\n", std::to_array<std::string_view>({"StructDecl 0..12"}),
                         0);
    expect_lexical_alone("import $\n", std::to_array<std::string_view>({"ImportDecl 0..8"}), 0);
}

TEST(RecoveryMalformedToken, WhereAKeywordOrAPunctuationIsRequiredItIsASilentSyntaxError) {
    // After a complete statement: the statement stays, and the token is a region with no
    // diagnostic.
    expect_lexical_alone("fn f() {\n  let a = 1 $\n}\n",
                         std::to_array<std::string_view>({"FnDecl 0..24", "BlockStmt 7..24",
                                                          "Binding 11..20", "ErrorStmt 21..22"}),
                         1);
    // After a complete item.
    expect_lexical_alone("const c = a & b\n",
                         std::to_array<std::string_view>({"ConstDecl 0..11", "ErrorDecl 12..15"}),
                         1);
    // Where a `{` or a `=>` is required.
    expect_lexical_alone(
        "fn f() {\n  match x $\n}\n",
        std::to_array<std::string_view>({"FnDecl 0..22", "BlockStmt 7..22", "ErrorStmt 11..20"}),
        1);
    expect_lexical_alone("struct S { $ }\n", std::to_array<std::string_view>({"ErrorDecl 0..14"}),
                         1);
}

TEST(RecoveryMalformedToken, InASkippedRegionItsLexicalDiagnosticIsKeptAndHasNoSyntaxOne) {
    const Parsed parsed = parse_checked("fn f() {\n  let = $x + 1\n}\n");
    EXPECT_EQ(diagnostics_of(parsed),
              (std::vector<std::string>{"NX0102 2:7 expected a name, found `=`",
                                        "NX0101 2:9 character starts no token"}));
    EXPECT_EQ(outline(parsed, true),
              (std::vector<std::string>{"FnDecl 0..25", "BlockStmt 7..25", "ErrorStmt 11..23"}));
}

TEST(RecoveryMalformedToken, AStatementWithAnErrorOperandIsNeverReportedAsNoCallOrNoPlace) {
    for (const std::string_view statement : {"$", "$ + 1", "a.b = $", "$ = 1", "f() + $"}) {
        SCOPED_TRACE(std::string{statement});
        const Parsed parsed = parse_checked(std::format("fn f() {{\n  {}\n}}\n", statement));
        ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
        EXPECT_EQ(parsed.result.diagnostics.front().code, nex::codes::kMalformedToken);
    }
}

// ----- The size of the work -----

// The diagnostics, the error regions and the work of a parse that has one region for each of count
// pieces. The work is linear in the tokens: the bounds are those of the generated programs
// (generated_program_test.cpp), 6 steps and 1 node for a token, plus a constant.
void expect_one_region_each(const Parsed& parsed, std::size_t count, std::size_t tokens) {
    const nex::ParseStats& stats = parsed.result.parse_stats;
    EXPECT_EQ(parsed.result.diagnostics.size(), count);
    EXPECT_EQ(stats.error_regions, count);
    EXPECT_LE(stats.cursor_steps, (6 * tokens) + 64);
    EXPECT_LE(stats.nodes_created, tokens + 64);
}

TEST(RecoveryWork, AFileOfBrokenItemsHasOneDiagnosticForEachAndLinearWork) {
    for (const std::size_t count : {100U, 1000U, 5000U}) {
        std::string source;
        for (std::size_t index = 0; index < count; ++index) {
            source += "fn f(\n";
        }
        const Parsed parsed = parse_checked(source);
        SCOPED_TRACE(count);
        expect_one_region_each(parsed, count, count * 4);
        EXPECT_EQ(parsed.result.tree.items().size(), count);
        EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, count * 3);
    }
}

TEST(RecoveryWork, ABlockOfBrokenStatementsHasOneDiagnosticForEachAndLinearWork) {
    for (const std::size_t count : {100U, 1000U, 5000U}) {
        std::string source = "fn f() {\n";
        for (std::size_t index = 0; index < count; ++index) {
            source += "  let = 1\n";
        }
        source += "}\n";
        const Parsed parsed = parse_checked(source);
        SCOPED_TRACE(count);
        expect_one_region_each(parsed, count, (count * 4) + 8);
        EXPECT_EQ(count_nodes_of(parsed, "ErrorStmt"), count);
    }
}

TEST(RecoveryWork, DiagnosticsAreInAscendingOrderWhateverFoundThem) {
    const Parsed parsed =
        parse_checked("fn a( $\nfn b() {\n  let = $ 1\n  let = 2\n}\nimport c.*\n");
    std::uint32_t previous = 0;
    for (const nex::Diagnostic& diagnostic : parsed.result.diagnostics) {
        const std::uint32_t begin = std::get<nex::Span>(diagnostic.primary).begin;
        EXPECT_GE(begin, previous);
        previous = begin;
    }
    EXPECT_GE(parsed.result.diagnostics.size(), 4U);
}

// ----- The depth counter in balance -----

// A function of the given number of nested blocks, the innermost empty.
[[nodiscard]] std::string nested_function(std::string_view name, std::size_t blocks) {
    std::string text = "fn " + std::string{name} + "() ";
    for (std::size_t index = 0; index < blocks; ++index) {
        text += "{ ";
    }
    for (std::size_t index = 0; index < blocks; ++index) {
        text += "} ";
    }
    return text;
}

TEST(RecoveryDepth, TheCounterIsInBalanceAfterAnErrorInsideTheDeepestLevel) {
    // 257 blocks: one NX0104 at the 257th, one error statement. The next function is 256 blocks
    // deep and parses: the counter is back at zero after the error unwound.
    const std::string source =
        nested_function("a", nex::kMaxDepth + 1) + "\n" + nested_function("b", nex::kMaxDepth);
    const Parsed parsed = parse_checked(source);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics.front().code, nex::kNestingTooDeep);
    EXPECT_EQ(count_nodes_of(parsed, "ErrorStmt"), 1U);
    EXPECT_EQ(parsed.result.tree.items().size(), 2U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
}

TEST(RecoveryDepth, AnErrorAt255And256LevelsIsAnOrdinaryRegion) {
    for (const std::size_t blocks : {nex::kMaxDepth - 1, nex::kMaxDepth}) {
        std::string source = "fn a() ";
        for (std::size_t index = 0; index < blocks - 1; ++index) {
            source += "{ ";
        }
        source += "{ let = 1 ";
        source.append(blocks, '}');
        source += "\nfn ok() { }\n";
        const Parsed parsed = parse_checked(source);
        SCOPED_TRACE(blocks);
        EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
        ASSERT_FALSE(parsed.result.diagnostics.empty());
        EXPECT_EQ(parsed.result.diagnostics.front().code, nex::kUnexpectedToken);
    }
}

// ----- Regressions -----

TEST(RecoveryRegressions, ACompleteStatementWithARegionInsideItAndTheEndOfTheFileAfterIt) {
    // The statement `if a { x: 1 }` holds an error region, and the end of the file follows it with
    // the body of the function still open. The end of the file is no separator to be silent about:
    // it ends the body (a cursor past the last token once made a hardened span assert).
    for (const std::string_view source :
         {"fn f() {\n    if a { x: 1 }", "fn f() {\n    if a { x: 1 }\n"}) {
        SCOPED_TRACE(std::string{source});
        const Parsed parsed = parse_checked(std::string{source});
        EXPECT_EQ(parsed.result.diagnostics.size(), 2U);
        EXPECT_EQ(parsed.result.tree.items().size(), 1U);
        EXPECT_EQ(count_nodes_of(parsed, "ErrorDecl"), 1U);
    }
}

// A statement whose malformed token explains its region, and a second statement on the next line
// that has an NX0103 of its own at its first token. The NX0103 is at the first token after the
// first region and at the begin of the second: it is the second statement's, and the validator once
// gave it to the first, which the malformed token already explained, and then reported the second
// as an error node with no diagnostic (found by the fuzz of step 10c, input 17,533).
void expect_a_malformed_token_then_a_statement_that_is_no_call(std::string_view source) {
    SCOPED_TRACE(std::string{source});
    const Parsed parsed = parse_checked(std::string{source});
    EXPECT_EQ(count_nodes_of(parsed, "ErrorStmt"), 2U);
    ASSERT_EQ(parsed.result.diagnostics.size(), 2U);
    EXPECT_EQ(parsed.result.diagnostics.at(0).code, nex::codes::kMalformedToken);
    EXPECT_EQ(parsed.result.diagnostics.at(1).code, nex::kExpressionStatement);
    EXPECT_EQ(parsed.result.parse_stats.silent_regions, 0U);
}

TEST(RecoveryRegressions, ADiagnosticAtTheStartOfARegionThatFollowsARegionOfAMalformedToken) {
    for (const std::string_view source :
         {"fn w(){\n$ = 2\nt}\n", "fn w(){\n$ + 2\nt\n}\n", "fn w(){\r=2\nt}"}) {
        expect_a_malformed_token_then_a_statement_that_is_no_call(source);
    }
}

}  // namespace
