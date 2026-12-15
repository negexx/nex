// Functions, blocks, simple statements, tests and compile-time asserts (slice 3, step 6). Each
// accepted program parses with no diagnostic and has the given number of items. Each rejected one
// has exactly one diagnostic: its code and message, at the offset of a needle of the program, on
// that offset's line, with the given number of items. Every program is checked in the four forms of
// the text: LF or CR LF, with or without a byte order mark.
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace {

// The four forms of a program: LF or CR LF, with or without a byte order mark.
struct Form {
    bool crlf;
    bool bom;
};

constexpr std::array kForms{
    Form{.crlf = false, .bom = false},
    Form{.crlf = true, .bom = false},
    Form{.crlf = false, .bom = true},
    Form{.crlf = true, .bom = true},
};

// The text of an LF program in one form.
[[nodiscard]] std::string in_form(std::string_view lf, Form form) {
    std::string text = form.bom ? "\xEF\xBB\xBF" : "";
    for (const char character : lf) {
        if (character == '\n' && form.crlf) {
            text += "\r\n";
        } else {
            text += character;
        }
    }
    return text;
}

// The offset, in a form, of the byte at offset in the LF program. A CR LF form has one more byte
// for each line break before it, and a byte order mark has three.
[[nodiscard]] std::uint32_t offset_in(std::string_view lf, std::size_t offset, Form form) {
    std::size_t shifted = offset + (form.bom ? 3U : 0U);
    if (form.crlf) {
        shifted += static_cast<std::size_t>(std::ranges::count(lf.substr(0, offset), '\n'));
    }
    return static_cast<std::uint32_t>(shifted);
}

// The line of an offset in a text, 1 for the first line. A CR LF line break counts once, as an LF.
[[nodiscard]] std::uint64_t line_of(std::string_view text, std::size_t offset) {
    return static_cast<std::uint64_t>(std::ranges::count(text.substr(0, offset), '\n')) + 1U;
}

// The offset of the occurrence (from 0) of a needle in the LF program, or npos.
[[nodiscard]] std::size_t needle_at(std::string_view lf, std::string_view needle,
                                    std::size_t occurrence) {
    std::size_t at = lf.find(needle);
    for (std::size_t seen = 0; seen < occurrence && at != std::string_view::npos; ++seen) {
        at = lf.find(needle, at + 1);
    }
    return at;
}

// A program that parses with no diagnostic, and its item count.
struct Accepted {
    // Owned: a row may hold a program that is built by a call (in_body), which is a temporary.
    std::string program;
    std::size_t items;
};

// Every form of the program parses with no diagnostic and the given number of items.
void expect_accepted(const Accepted& row) {
    for (const Form form : kForms) {
        SCOPED_TRACE(std::string{row.program});
        const nex_test::Parsed parsed = nex_test::parse_checked(in_form(row.program, form));
        for (const nex::Diagnostic& diagnostic : parsed.result.diagnostics) {
            ADD_FAILURE() << "unexpected diagnostic: " << diagnostic.message;
        }
        EXPECT_EQ(parsed.result.tree.items().size(), row.items);
    }
}

// A program with one diagnostic. The needle names the token it is reported at.
struct Rejected {
    // Owned, as in Accepted.
    std::string program;
    std::string_view needle;
    std::size_t occurrence;
    std::size_t items;
    nex::DiagnosticCode code;
    std::string_view message;
};

// The code and the message of a row's diagnostic.
void expect_diagnostic_of(const Rejected& row, const nex::Diagnostic& diagnostic) {
    EXPECT_EQ(diagnostic.code, row.code);
    EXPECT_EQ(diagnostic.message, row.message);
}

// The diagnostic is at the needle's offset in the text of the form, and on the needle's line.
void expect_at_needle(const Rejected& row, std::string_view text, Form form,
                      const nex::Diagnostic& diagnostic) {
    const std::size_t at = needle_at(row.program, row.needle, row.occurrence);
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    ASSERT_NE(span, nullptr);
    EXPECT_EQ(span->begin, offset_in(row.program, at, form));
    EXPECT_EQ(line_of(text, span->begin), line_of(row.program, at));
}

// One form of a rejected program: the one diagnostic, then the items.
void expect_rejected_in(const Rejected& row, Form form) {
    SCOPED_TRACE(std::string{row.program});
    const std::string text = in_form(row.program, form);
    const nex_test::Parsed parsed = nex_test::parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U) << row.program;
    expect_diagnostic_of(row, parsed.result.diagnostics.front());
    expect_at_needle(row, text, form, parsed.result.diagnostics.front());
    EXPECT_EQ(parsed.result.tree.items().size(), row.items);
}

// Every form of the program has the one diagnostic at the needle's offset, on its line, with the
// code and message of the row, and the given number of items.
void expect_rejected(const Rejected& row) {
    const std::size_t at = needle_at(row.program, row.needle, row.occurrence);
    ASSERT_NE(at, std::string_view::npos) << "the needle is not in " << row.program;
    for (const Form form : kForms) {
        expect_rejected_in(row, form);
    }
}

constexpr nex::DiagnosticCode kNx0102 = nex::kUnexpectedToken;
constexpr nex::DiagnosticCode kNx0103 = nex::kExpressionStatement;

constexpr std::string_view kNx0103Message =
    "an expression statement must be a call, a call followed by `?` or `catch`, or a `match`";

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
                 .message = "expected a name or `self`, found `{`"},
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
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected `=`, found a line break"},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// ----- Statements -----

// One statement in the body of a function. The function is named host, so that a call in the
// statement is the only f() of the program, and the needles of the rows stay unambiguous.
[[nodiscard]] std::string in_body(std::string_view statement) {
    return "fn host() {\n    " + std::string{statement} + "\n}\n";
}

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
        Rejected{.program = in_body("if (x) y"),
                 .needle = "if",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `if`"},
        Rejected{.program = in_body("for i in items { }"),
                 .needle = "for",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `for`"},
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

// TEMPORARY (step 10): a malformed token where a line break is expected is reported twice, by the
// lexer (NX0101) and by the parser (NX0102), at the same offset. Recovery removes the second one.
// Both diagnostics are pinned here, so the step that removes it has to change this test.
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
        Rejected{.program = in_body("throw }"),
                 .needle = "}",
                 .occurrence = 0,
                 .items = 1,
                 .code = kNx0102,
                 .message = "expected an expression, found `}`"},
        Rejected{.program = in_body("throw\n    x"),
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

// The lexer's diagnostic of a malformed token: NX0101.
void expect_lexical_malformed_token(const nex::Diagnostic& diagnostic) {
    EXPECT_EQ(diagnostic.code, nex::codes::kMalformedToken);
}

// The parser's diagnostic at the same token: NX0102 with the message.
void expect_syntax_error_at_token(const nex::Diagnostic& diagnostic, std::string_view message) {
    EXPECT_EQ(diagnostic.code, nex::kUnexpectedToken);
    EXPECT_EQ(diagnostic.message, message);
}

// The diagnostic begins at the offset.
void expect_begins_at(const nex::Diagnostic& diagnostic, std::size_t offset) {
    EXPECT_EQ(std::get<nex::Span>(diagnostic.primary).begin, offset);
}

// A malformed token at the end of a statement: the lexer's diagnostic, then the parser's, both at
// the token (the "$" of the text), with the message of the parser's.
void expect_malformed_token_twice(const std::string& text, std::string_view message) {
    const nex_test::Parsed parsed = nex_test::parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 2U);
    const nex::Diagnostic& lexical = parsed.result.diagnostics[0];
    const nex::Diagnostic& syntax = parsed.result.diagnostics[1];
    expect_lexical_malformed_token(lexical);
    expect_syntax_error_at_token(syntax, message);
    const std::size_t at = text.find('$');
    ASSERT_NE(at, std::string::npos);
    expect_begins_at(lexical, at);
    expect_begins_at(syntax, at);
}

TEST(TemporaryStatementRecovery, ErrorTokenAtAStatementEndGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("let a = 1 $"),
                                 "expected a line break or `}`, found a malformed token");
}

// The same at the end of an expression statement: the call is complete, and the malformed token is
// what follows it on the line.
TEST(TemporaryStatementRecovery, AnExpressionStatementEndGivesTwoDiagnostics) {
    expect_malformed_token_twice(in_body("save() $"),
                                 "expected a line break or `}`, found a malformed token");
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
    const nex::BlockStmt& block =
        std::get<nex::BlockStmt>(tree.stmt(std::get<nex::StmtId>(fn.body)).data);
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
