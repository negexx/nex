// Functions, blocks, simple statements, tests and compile-time asserts (slice 3, step 6). Each
// accepted program parses with no diagnostic and has the given number of items. Each rejected one
// has exactly one diagnostic: its code and message, at the offset of a needle of the program, on
// that offset's line, with the given number of items. Every program is checked in the four forms of
// the text: LF or CR LF, with or without a byte order mark.
#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"
#include "program_rows.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace {

using nex_test::Accepted;
using nex_test::expect_accepted;
using nex_test::expect_malformed_token_alone;
using nex_test::expect_rejected;
using nex_test::in_body;
using nex_test::kNx0102;
using nex_test::kNx0103;
using nex_test::kNx0103Message;
using nex_test::Rejected;

// ----- Functions -----

TEST(StatementFunctions, AcceptedSignaturesAndBodies) {
    const std::array rows{
        // The reference's function examples: visibility, generics, modes, from, throws.
        Accepted{.program = "pub fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {\n"
                            "    return input\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "fn main() throws(IoError) {\n    return\n}\n", .items = 1},
        Accepted{.program = "fn min<T: Ordered + Copy>(a: T, b: T) -> T {\n    return a\n}\n",
                 .items = 1},
        Accepted{.program = "fn add(a: View<f32>, b: View<f32>, edit dst: ViewMut<f32>)\n"
                            "    throws(MathError) {\n"
                            "    return\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "fn finish<T: Closable>(take resource: T) throws(IoError) {\n"
                            "    resource.close()?\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "fn area() -> f32 => width * height\n", .items = 1},
        Accepted{.program = "fn select_field(input: View<u8>, edit scratch: Buffer<u8>)\n"
                            "    -> View<u8> from input throws(DecodeError) {\n"
                            "    return input\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "fn first(items: View<u8>) -> Option<View<u8>> {\n"
                            "    return items\n"
                            "}\n",
                 .items = 1},
        Accepted{.program =
                     "fn find(key: usize, table: View<u8>) -> Result<View<u8>, FindError> {\n"
                     "    return table\n"
                     "}\n",
                 .items = 1},
        Accepted{.program = "fn head(other: View<u8>) -> View<u8> from self {\n"
                            "    return other\n"
                            "}\n",
                 .items = 1},
        Accepted{.program = "fn name(e: DecodeError) -> str {\n    return\n}\n", .items = 1},
        Accepted{.program = "fn edit_head(edit buf: Buffer<u8>) -> ViewMut<u8> {\n    return\n}\n",
                 .items = 1},
        // Trailing commas, contextual mode words used as names, dotted constraints, empty bodies.
        Accepted{.program = "fn f<T,>(x: T,) {\n}\n", .items = 1},
        Accepted{.program = "fn f(read x: u8, edit y: u8, take z: u8) {\n}\n", .items = 1},
        Accepted{.program = "fn f(read: u8, take: u8) {\n}\n", .items = 1},
        Accepted{.program = "fn f<A: X.Y, B>(a: A) {\n}\n", .items = 1},
        Accepted{.program = "fn f() {}\n", .items = 1},
        // A line break is allowed before -> and before throws, and after => (rule 4).
        Accepted{.program = "fn f()\n    -> u8 {\n    return 1\n}\n", .items = 1},
        Accepted{.program = "fn f() -> u8\n    throws(E) {\n}\n", .items = 1},
        Accepted{.program = "fn f() =>\n    1\n", .items = 1},
        Accepted{.program = "fn f(a: u8) -> View<u8> from a {\n}\n", .items = 1},
        // The origin lines of the reference (its origin section). Each signature parses; the origin
        // rules that reject some of them are checked later, not here.
        Accepted{.program = "fn pick(a: View<u8>, b: View<u8>) -> View<u8> {\n}\n", .items = 1},
        Accepted{.program = "fn make(n: usize) -> View<u8> {\n}\n", .items = 1},
        Accepted{.program = "fn f(take p: Buffer<u8>) -> View<u8> from p {\n}\n", .items = 1},
        Accepted{.program = "fn g(n: usize) -> View<u8> from n {\n}\n", .items = 1},
        Accepted{.program = "fn h(input: View<u8>) -> usize from input {\n}\n", .items = 1},
        Accepted{.program = "fn w(read src: View<u8>) -> ViewMut<u8> from src {\n}\n", .items = 1},
        Accepted{.program = "fn p(input: View<u8>) -> usize throws(Rest) {\n}\n", .items = 1},
        Accepted{.program = "fn m(input: View<u8>) -> View<u8> from other {\n}\n", .items = 1},
        Accepted{.program = "fn s() -> View<u8> from self {\n}\n", .items = 1},
        // A test is a string and a block, and a comptime assert is an item.
        Accepted{.program =
                     "test \"empty input\" {\n    expect.error(payload([]), .missing_length)\n"
                     "}\n",
                 .items = 1},
        Accepted{.program = "const block_size = 4_096\ncomptime assert(block_size > 0)\n",
                 .items = 2},
    };
    for (const Accepted& row : rows) {
        expect_accepted(row);
    }
}

// One program with every part of a signature and of a body: each access mode, let and var, each
// assignment operator, from with a name and with self, a result, a throws type, an => body and a
// block body. The golden dump pins what each field holds and in which order.
TEST(StatementFunctions, TheTreeOfEveryPartIsItsGoldenDump) {
    const nex_test::Parsed parsed = nex_test::parse_checked(
        "fn a(read x: u8, edit y: u16, take z: u32, w: u64) -> u8 from x throws(E) => x\n"
        "fn b(v: u8) -> u8 from self throws(E) {\n"
        "    let p = v\n"
        "    var q: u8 = 2\n"
        "    q = 3\n"
        "    q += 4\n"
        "    q -= 5\n"
        "    q *= 6\n"
        "    q /= 7\n"
        "    q %= 8\n"
        "    return q\n"
        "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value()),
        R"golden(tree file=0:1 items=2 decls=2 stmts=10 exprs=16 types=10 patterns=0
decl #0 FnDecl 0..78 pub=false name=a@3..4 generics=[] params=[read x@10..11,edit y@22..23,take z@35..36,implicit w@43..44] from=x@62..63 body=expression
  type #0 NamedType 13..15 path=[u8@13..15] args=0
  type #1 NamedType 25..28 path=[u16@25..28] args=0
  type #2 NamedType 38..41 path=[u32@38..41] args=0
  type #3 NamedType 46..49 path=[u64@46..49] args=0
  type #4 NamedType 54..56 path=[u8@54..56] args=0
  type #5 NamedType 71..72 path=[E@71..72] args=0
  expr #0 PathExpr 77..78 path=[x@77..78]
decl #1 FnDecl 79..230 pub=false name=b@82..83 generics=[] params=[implicit v@84..85] from=self body=block
  type #6 NamedType 87..89 path=[u8@87..89] args=0
  type #7 NamedType 94..96 path=[u8@94..96] args=0
  type #8 NamedType 114..115 path=[E@114..115] args=0
  stmt #9 BlockStmt 117..230 statements=9
    stmt #0 Binding 123..132 kind=let name=p@127..128
      expr #1 PathExpr 131..132 path=[v@131..132]
    stmt #1 Binding 137..150 kind=var name=q@141..142
      type #9 NamedType 144..146 path=[u8@144..146] args=0
      expr #2 Literal 149..150 kind=integer spelling="2"
    stmt #2 Assignment 155..160 op==
      expr #3 PathExpr 155..156 path=[q@155..156]
      expr #4 Literal 159..160 kind=integer spelling="3"
    stmt #3 Assignment 165..171 op=+=
      expr #5 PathExpr 165..166 path=[q@165..166]
      expr #6 Literal 170..171 kind=integer spelling="4"
    stmt #4 Assignment 176..182 op=-=
      expr #7 PathExpr 176..177 path=[q@176..177]
      expr #8 Literal 181..182 kind=integer spelling="5"
    stmt #5 Assignment 187..193 op=*=
      expr #9 PathExpr 187..188 path=[q@187..188]
      expr #10 Literal 192..193 kind=integer spelling="6"
    stmt #6 Assignment 198..204 op=/=
      expr #11 PathExpr 198..199 path=[q@198..199]
      expr #12 Literal 203..204 kind=integer spelling="7"
    stmt #7 Assignment 209..215 op=%=
      expr #13 PathExpr 209..210 path=[q@209..210]
      expr #14 Literal 214..215 kind=integer spelling="8"
    stmt #8 Return 220..228
      expr #15 PathExpr 227..228 path=[q@227..228]
)golden");
}

TEST(StatementFunctions, RejectedSignatures) {
    const std::array rows{
        Rejected{.program = "fn f(x) { }\n",
                 .needle = ")",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `:`, found `)`"},
        Rejected{.program = "fn f() -> { }\n",
                 .needle = "{",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a type, found `{`"},
        Rejected{.program = "fn f() throws IoError { }\n",
                 .needle = "IoError",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `(`, found a name"},
        Rejected{.program = "fn f(a: u8,, b: u8) { }\n",
                 .needle = ",",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `,`"},
        // The body brace stays on the signature's line: the line break is an NL there.
        // After the parameters the signature may go on with -> or throws, and a line break may come
        // before either of them, but not before the body.
        Rejected{.program = "fn f()\n{ }\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `->`, `throws`, `{` or `=>`, found a line break"},
        // -> comes before throws: after throws(E) only the body can follow, and a line break is not
        // allowed before it.
        Rejected{.program = "fn f() throws(E)\n    -> u8 { }\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `{` or `=>`, found a line break"},
        Rejected{.program = "fn f() throws(E) -> u8 { }\n",
                 .needle = "->",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `{` or `=>`, found `->`"},
        // The reference's module-level rules: no receiver modifiers on a free function.
        Rejected{.program = "static fn f() { }\n",
                 .needle = "static",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found `static`"},
        Rejected{.program = "edit fn reset() { }\n",
                 .needle = "edit",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found a name"},
        // from names one parameter: a second name is not accepted (ADR 0006).
        Rejected{.program = "fn k(a: View<u8>, b: View<u8>) -> View<u8> from a, b { }\n",
                 .needle = ", b { }",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `throws`, `{` or `=>`, found `,`"},
        Rejected{.program = "fn k(a: View<u8>) -> str from static, a { }\n",
                 .needle = ", a { }",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `throws`, `{` or `=>`, found `,`"},
        Rejected{.program = "fn f() from x { }\n",
                 .needle = "from",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `->`, `throws`, `{` or `=>`, found `from`"},
        Rejected{.program = "fn f() -> u8 from { }\n",
                 .needle = "{",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, `self` or `static`, found `{`"},
        // Generics: at least one parameter, and a name before any constraint.
        Rejected{.program = "fn f<>() { }\n",
                 .needle = ">",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `>`"},
        Rejected{.program = "fn f<T: >() { }\n",
                 .needle = ">",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `>`"},
        // A module has only items at its top level, so a let is not an item.
        Rejected{.program = "let x = 1\n",
                 .needle = "let",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found `let`"},
        // The test and comptime item forms.
        Rejected{.program = "test empty { }\n",
                 .needle = "test",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found a name"},
        Rejected{.program = "test \"a\" { } test \"b\" { }\n",
                 .needle = "test \"b\"",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected a line break or the end of the file, found a name"},
        Rejected{.program = "comptime assert(true, \"ok\")\n",
                 .needle = ",",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `)`, found `,`"},
        // A line break at the end of the file is dropped by the lexer, so the break here is the one
        // before the next item.
        Rejected{.program = "const n\nconst m = 1\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected `=`, found a line break"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// ----- Statements -----

TEST(StatementForms, AcceptedStatements) {
    const auto statements = std::to_array<std::string_view>({
        "let a = 1",
        "var b: u8 = 2",
        "const c = 3",
        "_ = write_statistics()",
        "_ = save()?",
        "x = 1",
        "self.count = count",
        "dst[i] = a[i] + b[i]",
        "available -= requested",
        "total *= 2",
        "return",
        "return input.len",
        "throw .truncated",
        "comptime assert(x > 0)",
        "let x: Option<u8>= y",
        "let v = [1, ..a]",
        "let p = Point { x: 1 }",
        "resource.close()?",
        "load() catch 0",
        "load() catch |err| 0",
        "save() catch 0 + 1",
        "send(connect()?, read_message()?)?",
        "fetch()?.decode()?",
    });
    for (const std::string_view statement : statements) {
        expect_accepted(Accepted{.program = in_body(statement), .items = 1});
    }
    // A bare block is a statement, and so is a nested one.
    expect_accepted(
        Accepted{.program = "fn f() {\n    {\n        let inner = 1\n    }\n}\n", .items = 1});
    // A return, or a throw, followed by a line that starts with a dot takes it as its operand
    // (rule 5 joins the lines, ADR 0005).
    expect_accepted(Accepted{.program = "fn f() {\n    return\n        .x\n}\n", .items = 1});
    expect_accepted(
        Accepted{.program = "fn f() {\n    throw\n        .truncated\n}\n", .items = 1});
}

// A slice is not an assignment target (reference, "Rules the productions do not state", rule 7: a
// name, a member or an index). The last operation of the left side decides.
TEST(StatementForms, ASliceIsNotAPlace) {
    for (const std::string_view statement :
         {"a[0] = b", "a[^1] += b", "a[..][0] = b", "a[1..2][0] += b", "a[..].len = b",
          "a[..][0].x = b"}) {
        SCOPED_TRACE(std::string{statement});
        expect_accepted(Accepted{.program = in_body(statement), .items = 1});
    }
    const std::array<std::pair<std::string_view, std::string_view>, 7> rows{{
        {"a[..] = b", "="},
        {"a[1..2] += b", "+="},
        {"a[1..] = b", "="},
        {"a[..2] = b", "="},
        {"a[^2..^1] -= b", "-="},
        {"a[0][..] = b", "="},
        {"a.x[..] = b", "="},
    }};
    for (const auto& [statement, op] : rows) {
        SCOPED_TRACE(std::string{statement});
        const std::string message = std::format("the left side of `{}` is not a place", op);
        expect_rejected(Rejected{.program = in_body(statement),
                                 .needle = op,
                                 .occurrence = 0,
                                 .items = 1,
                                 .code = kNx0102,
                                 .message = message});
    }
}

TEST(StatementForms, RejectedStatements) {
    const std::array rows{
        // Not statements: the reference's error lines without a code are NX0102.
        Rejected{.program = in_body("x := 1"),
                 .needle = ":",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a line break or `}`, found `:`"},
        // The lexer drops the line break before a closing brace, so the brace is what is found.
        Rejected{.program = in_body("let x"),
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `=`, found `}`"},
        Rejected{.program = in_body("x++"),
                 .needle = "+",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `+`"},
        Rejected{.program = in_body("a = b = c"),
                 .needle = "=",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a line break or `}`, found `=`"},
        Rejected{.program = in_body("f() = 1"),
                 .needle = "=",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "the left side of `=` is not a place"},
        Rejected{.program = in_body("f() += 1"),
                 .needle = "+=",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "the left side of `+=` is not a place"},
        Rejected{.program = in_body("let a = 1; let b = 2"),
                 .needle = ";",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a line break or `}`, found `;`"},
        Rejected{.program = in_body("-b"),
                 .needle = "-",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a statement, found `-`"},
        Rejected{.program = in_body("!ok"),
                 .needle = "!",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a statement, found `!`"},
        Rejected{.program = in_body("let _ = 1"),
                 .needle = "_",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `_`"},
        Rejected{.program = in_body("let fn = 3"),
                 .needle = "fn",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `fn`"},
        Rejected{.program = in_body("let async = 4"),
                 .needle = "async",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a name, found `async`"},
        // Step 7 gave if and for their statements: these rows were `expected an expression, found
        // `if`` and `found `for`` in step 6, and now fail inside the statement.
        Rejected{.program = in_body("if (x) y"),
                 .needle = "y",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `{`, found a name"},
        Rejected{.program = in_body("for i in items { }"),
                 .needle = "{ }",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `..`, found `{`"},
        // An else needs the if before it, so it is an expression start that is not one.
        Rejected{.program = in_body("else { }"),
                 .needle = "else",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `else`"},
        Rejected{.program = in_body("while x { }"),
                 .needle = "x {",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a line break or `}`, found a name"},
        Rejected{.program = in_body("return x y"),
                 .needle = "y",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected a line break or `}`, found a name"},
        Rejected{.program = in_body("_ x"),
                 .needle = "x",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `=`, found a name"},
        Rejected{.program = in_body("comptime assert(true, \"ok\")"),
                 .needle = ",",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `)`, found `,`"},
        Rejected{.program = in_body("comptime x"),
                 .needle = "x",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `assert`, found a name"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// ----- Expression statements (NX0103) -----

TEST(StatementExpressions, CallsAreAcceptedAndOtherExpressionsAreNx0103) {
    const auto accepted = std::to_array<std::string_view>({
        "save()",
        "save()?",
        "save() catch 0",
        "save()? catch 0",
        "self.reset()",
        "a.b.c()",
    });
    for (const std::string_view statement : accepted) {
        expect_accepted(Accepted{.program = in_body(statement), .items = 1});
    }
    const std::array rejected{
        Rejected{.program = in_body("count"),
                 .needle = "count",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("input.len"),
                 .needle = "input",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("load() + 1"),
                 .needle = "load",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("x catch 0"),
                 .needle = "x",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("load()?.x?"),
                 .needle = "load",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("f()[0]"),
                 .needle = "f()",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        // A call with a ? after an index is not a call followed by ?: the index is the expression.
        Rejected{.program = in_body("f(x)[0]?"),
                 .needle = "f(x)",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("f().len"),
                 .needle = "f()",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("self"),
                 .needle = "self",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        Rejected{.program = in_body("1"),
                 .needle = "1",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
        // A parenthesised call is not a call: the statement is the parenthesis.
        Rejected{.program = in_body("(f())"),
                 .needle = "(f())",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
    };
    for (const Rejected& row : rejected) {
        expect_rejected(row);
    }
}

// ----- Items -----

// A line break may come before the result and the throws clause, and not before from: a from on
// the next line ends the signature there, and its line is an error.
TEST(StatementFunctions, LineBreaksAroundTheSignatureTokens) {
    const std::array accepted{
        Accepted{.program = "fn f(a: u8)\n-> u8\nthrows(E) {}\n", .items = 1},
        Accepted{.program = "fn f(a: u8) -> u8\nthrows(E) {}\n", .items = 1},
        Accepted{.program = "fn f(a: u8) -> u8 from a\nthrows(E) {}\n", .items = 1},
    };
    for (const Accepted& row : accepted) {
        expect_accepted(row);
    }
    const std::array rejected{
        Rejected{.program = "fn f(a: u8) -> u8\nfrom a {}\n",
                 .needle = "\n",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `from`, `throws`, `{` or `=>`, found a line break"},
        Rejected{.program = "pub test \"a\" {}\n",
                 .needle = "test",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found a name"},
        Rejected{.program = "pub comptime assert(x)\n",
                 .needle = "comptime",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an item, found `comptime`"},
    };
    for (const Rejected& row : rejected) {
        expect_rejected(row);
    }
}

// Names that the contextual words of a signature are: read, edit and take are names, not keywords.
// The statement read = 1 is an assignment to the name read.
TEST(StatementFunctions, ReadEditAndTakeAreNamesAndAnAssignmentToReadIsAStatement) {
    const std::array accepted{
        Accepted{.program = "fn read() {}\nfn edit() {}\nfn take() {}\n", .items = 3},
        Accepted{.program = in_body("read = 1"), .items = 1},
    };
    for (const Accepted& row : accepted) {
        expect_accepted(row);
    }
}

// A return with no value is followed by a line break, so the statement after it is its own. A throw
// needs its value, which may not be a line break or a closing brace.
TEST(StatementForms, ABareReturnAndAThrowWithoutAValue) {
    const std::array accepted{
        Accepted{.program = in_body("return\n    save()"), .items = 1},
    };
    for (const Accepted& row : accepted) {
        expect_accepted(row);
    }
    const std::array rejected{
        // The `}` ends the body, so the one that the program has after it is a stray token: an
        // error declaration of its own, with no second diagnostic for the same mistake.
        Rejected{.program = in_body("throw }"),
                 .needle = "}",
                 .occurrence = 0,
                 .items = 2,
                 .code = kNx0102,
                 .message = "expected an expression, found `}`"},
        // The next statement is a call: it is valid, and the error statement of the throw is the
        // only region. (With `x` it would be a statement of its own that is no call, and NX0103.)
        Rejected{.program = in_body("throw\n    save()"),
                 .needle = "\n",
                 .occurrence = 1,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found a line break"},
    };
    for (const Rejected& row : rejected) {
        expect_rejected(row);
    }
}

[[nodiscard]] std::size_t count_error_statements(const nex::SyntaxTree& tree) {
    std::size_t found = 0;
    for (std::uint32_t index = 0; index < tree.stmt_count(); ++index) {
        if (std::holds_alternative<nex::ErrorStmt>(tree.stmt(nex::StmtId{.index = index}).data)) {
            ++found;
        }
    }
    return found;
}

// A throw with no value, and a statement after it that is no call: two statements, two regions.
// The throw is one error statement with the NX0102 at its line break; `x` is a statement of its own
// that is no call (NX0103), and an error statement of its own. Two mistakes, two diagnostics.
TEST(StatementForms, AThrowWithoutAValueBeforeAStatementThatIsNoCallIsTwoRegions) {
    const nex_test::Parsed parsed = nex_test::parse_checked(in_body("throw\n    x"));
    ASSERT_EQ(parsed.result.diagnostics.size(), 2U);
    EXPECT_EQ(parsed.result.diagnostics[0].code, kNx0102);
    EXPECT_EQ(parsed.result.diagnostics[0].message, "expected an expression, found a line break");
    EXPECT_EQ(parsed.result.diagnostics[1].code, kNx0103);
    EXPECT_EQ(parsed.result.diagnostics[1].message, kNx0103Message);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 2U);
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(count_error_statements(parsed.result.tree), 2U);
}

// A line that starts with an operator does not continue the line before it: the new statement
// starts at the operator, which cannot begin an expression.
TEST(StatementForms, ALineThatStartsWithAnOperatorIsNotAContinuation) {
    const std::array rejected{
        Rejected{.program = in_body("let total = a\n    + b"),
                 .needle = "+",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `+`"},
    };
    for (const Rejected& row : rejected) {
        expect_rejected(row);
    }
}

// A line that starts with a dot continues the line before it: count and .len are one expression,
// which is not a call, so the statement is NX0103 at its first line.
TEST(StatementExpressions, AMemberOnTheNextLineIsOneExpressionStatement) {
    const std::array rejected{
        Rejected{.program = in_body("count\n    .len"),
                 .needle = "count",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0103,
                 .message = kNx0103Message},
    };
    for (const Rejected& row : rejected) {
        expect_rejected(row);
    }
}

// A malformed token after a complete statement is the end of the statement, with no syntax
// diagnostic: the lexer's NX0101 is the only one.
TEST(StatementMalformedToken, AtAStatementEndGivesTheLexicalDiagnosticAlone) {
    expect_malformed_token_alone(in_body("let a = 1 $"));
}

// The same at the end of an expression statement: the call is complete, and the malformed token is
// what follows it on the line.
TEST(StatementMalformedToken, AtTheEndOfAnExpressionStatementGivesTheLexicalDiagnosticAlone) {
    expect_malformed_token_alone(in_body("save() $"));
}

// ----- Long inputs -----

// The program parses with no diagnostic.
void expect_no_diagnostics(const nex_test::Parsed& parsed) {
    EXPECT_TRUE(parsed.result.diagnostics.empty());
}

// The tree has one function, and its body is a block of the given number of statements.
void expect_one_function_with_a_block_of(const nex::SyntaxTree& tree, std::size_t statements) {
    ASSERT_EQ(tree.items().size(), 1U);
    const nex::FnDecl& fn = tree.fn(std::get<nex::FnId>(tree.decl(tree.items()[0]).data));
    ASSERT_EQ(fn.body.index(), 0U);
    const auto& block = std::get<nex::BlockStmt>(tree.stmt(std::get<nex::StmtId>(fn.body)).data);
    EXPECT_EQ(tree.list(block.statements).size(), statements);
}

// A function of 10,000 statements: each is a call, an expression statement with no error. The body
// is a block of all of them, in order.
TEST(StatementScale, AFunctionOfTenThousandStatementsParses) {
    std::string source = "fn f() {\n";
    for (std::size_t index = 0; index < 10000; ++index) {
        source += "    save()\n";
    }
    source += "}\n";
    const nex_test::Parsed parsed = nex_test::parse_checked(source);
    expect_no_diagnostics(parsed);
    expect_one_function_with_a_block_of(parsed.result.tree, 10000);
}

// A file of 10,000 functions, each with an empty body: one item for each.
TEST(StatementScale, AFileOfTenThousandFunctionsParses) {
    std::string source;
    for (std::size_t index = 0; index < 10000; ++index) {
        source += "fn f() {}\n";
    }
    const nex_test::Parsed parsed = nex_test::parse_checked(source);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 10000U);
}

}  // namespace
