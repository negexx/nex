// The dump names every field of every node (slice 3, step 4b). Three kinds of check:
//   - Rows: a pair of parsed programs that differ in one field, and the label of that field. The
//     full dump tells the programs apart; with the field left out (and the offsets and the header
//     off) they are the same, so the field is the only difference.
//   - Spans and literal kinds: hand-built trees, where one node's span or kind changes and nothing
//     else does. A span change shows in the offsets and in nothing else.
//   - Mutation self-check: a dump that drops a field's label cannot tell its row apart, so the row
//     check would fail on it.
// The error nodes are built by hand, as a valid parse does not reach them in a row's position.
#include "frontend/lexer.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
#include "source_fixture.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using nex_test::range_in;

// The dump with no offsets and no header: only the shape and the fields are compared.
constexpr nex_test::DumpOptions kShape{
    .offsets = false, .header = false, .omit = std::string_view{}};

// A span of the fixture's file.
[[nodiscard]] nex::Span span_in(nex::FileId file, std::uint32_t begin, std::uint32_t end) noexcept {
    return nex::Span{.file = file, .begin = begin, .end = end};
}

// The dump of a program that parses without a diagnostic: a row is about the tree, not an error.
[[nodiscard]] std::string dump_of(std::string_view program, nex_test::DumpOptions options = {}) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{program});
    EXPECT_TRUE(parsed.result.diagnostics.empty()) << "a row program has a diagnostic: " << program;
    return nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value(),
                          options);
}

// The dump of a program that has a syntax error, which is the point of the error-node test.
[[nodiscard]] std::string dump_program(std::string_view program,
                                       nex_test::DumpOptions options = {}) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{program});
    return nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value(),
                          options);
}

// One row: two programs that differ in one field, the field's name, and the label that the dump
// writes for it.
struct Row {
    std::string_view field;
    std::string_view before;
    std::string_view after;
    std::string_view label;
};

// True when the dump, with the options, tells the two programs of a row apart.
[[nodiscard]] bool tells_apart(const Row& row, nex_test::DumpOptions options) {
    return dump_of(row.before, options) != dump_of(row.after, options);
}

// The dump that drops one field: the mutant of a row.
[[nodiscard]] nex_test::DumpOptions without(std::string_view label) noexcept {
    return nex_test::DumpOptions{.offsets = false, .header = false, .omit = label};
}

constexpr std::array kRows{
    // ImportDecl: pub, path (segments), tail (plain, alias, list), and the items of a list.
    Row{.field = "ImportDecl.pub",
        .before = "import a.b",
        .after = "pub import a.b",
        .label = "pub"},
    Row{.field = "ImportDecl.path segment name",
        .before = "import a.b",
        .after = "import a.c",
        .label = "path"},
    Row{.field = "ImportDecl.path segment count",
        .before = "import a",
        .after = "import a.a",
        .label = "path"},
    Row{.field = "ImportDecl.tail alternative (plain to alias)",
        .before = "import a",
        .after = "import a as b",
        .label = "tail"},
    Row{.field = "ImportDecl.tail alternative (plain to list)",
        .before = "import m",
        .after = "import m.{m}",
        .label = "tail"},
    Row{.field = "ImportAlias.name",
        .before = "import a as b",
        .after = "import a as c",
        .label = "tail"},
    Row{.field = "ImportList item name",
        .before = "import m.{x}",
        .after = "import m.{y}",
        .label = "tail"},
    Row{.field = "ImportList item alias presence",
        .before = "import m.{x}",
        .after = "import m.{x as x}",
        .label = "alias"},
    Row{.field = "ImportList item alias name",
        .before = "import m.{x as y}",
        .after = "import m.{x as z}",
        .label = "alias"},
    Row{.field = "ImportList item order",
        .before = "import m.{x, y}",
        .after = "import m.{y, x}",
        .label = "tail"},
    Row{.field = "ImportList item count",
        .before = "import m.{x, y}",
        .after = "import m.{x}",
        .label = "tail"},
    // TypeAlias: pub, name, type.
    Row{.field = "TypeAlias.pub",
        .before = "type T = u8",
        .after = "pub type T = u8",
        .label = "pub"},
    Row{.field = "TypeAlias.name",
        .before = "type T = u8",
        .after = "type U = u8",
        .label = "name"},
    Row{.field = "TypeAlias.type",
        .before = "type T = u8",
        .after = "type T = u16",
        .label = "type"},
    // NamedType: path, type arguments (presence, count, order, each argument).
    Row{.field = "NamedType.path segment",
        .before = "type T = a.b",
        .after = "type T = a.c",
        .label = "path"},
    Row{.field = "NamedType.path count",
        .before = "type T = a.b",
        .after = "type T = a",
        .label = "path"},
    Row{.field = "NamedType.type arguments presence",
        .before = "type T = Option",
        .after = "type T = Option<u8>",
        .label = "args"},
    Row{.field = "NamedType.type argument count",
        .before = "type T = Option<u8>",
        .after = "type T = Option<u8, u8>",
        .label = "args"},
    Row{.field = "NamedType.type argument order",
        .before = "type T = Option<a, b>",
        .after = "type T = Option<b, a>",
        .label = "args"},
    Row{.field = "NamedType.type argument",
        .before = "type T = Option<u8>",
        .after = "type T = Option<u16>",
        .label = "args"},
    // ArrayType: element, length. Literal: spelling. PathExpr: path.
    Row{.field = "ArrayType.element",
        .before = "type T = [u8; 4]",
        .after = "type T = [u16; 4]",
        .label = "element"},
    Row{.field = "ArrayType.length",
        .before = "type T = [u8; 4]",
        .after = "type T = [u8; n]",
        .label = "length"},
    Row{.field = "Literal.spelling",
        .before = "type T = [u8; 4]",
        .after = "type T = [u8; 5]",
        .label = "spelling"},
    Row{.field = "PathExpr.path",
        .before = "type T = [u8; n.m]",
        .after = "type T = [u8; n.k]",
        .label = "path"},
    // ConstDecl and the expressions (step 5): each field of each node, in a constant.
    Row{.field = "ConstDecl.pub",
        .before = "const c = 1",
        .after = "pub const c = 1",
        .label = "pub"},
    Row{.field = "ConstDecl.name",
        .before = "const c = 1",
        .after = "const d = 1",
        .label = "name"},
    Row{.field = "ConstDecl.type presence",
        .before = "const c = 1",
        .after = "const c: u8 = 1",
        .label = "type"},
    Row{.field = "ConstDecl.type",
        .before = "const c: u8 = 1",
        .after = "const c: u16 = 1",
        .label = "type"},
    Row{.field = "ConstDecl.init",
        .before = "const c = 1",
        .after = "const c = 2",
        .label = "init"},
    Row{.field = "Paren.inner",
        .before = "const c = (a)",
        .after = "const c = (b)",
        .label = "inner"},
    Row{.field = "Unary.op (negate to not)",
        .before = "const c = -a",
        .after = "const c = !a",
        .label = "op"},
    Row{.field = "Unary.operand",
        .before = "const c = -a",
        .after = "const c = -b",
        .label = "operand"},
    Row{.field = "Binary.op (additive)",
        .before = "const c = a + b",
        .after = "const c = a - b",
        .label = "op"},
    Row{.field = "Binary.op (multiplicative)",
        .before = "const c = a * b",
        .after = "const c = a / b",
        .label = "op"},
    Row{.field = "Binary.op (comparison)",
        .before = "const c = a < b",
        .after = "const c = a <= b",
        .label = "op"},
    Row{.field = "Binary.op (equality)",
        .before = "const c = a == b",
        .after = "const c = a != b",
        .label = "op"},
    Row{.field = "Binary.op (logical)",
        .before = "const c = a && b",
        .after = "const c = a || b",
        .label = "op"},
    Row{.field = "Binary.lhs",
        .before = "const c = a + b",
        .after = "const c = c + b",
        .label = "lhs"},
    Row{.field = "Binary.rhs",
        .before = "const c = a + b",
        .after = "const c = a + c",
        .label = "rhs"},
    Row{.field = "Call.callee",
        .before = "const c = f(x)",
        .after = "const c = g(x)",
        .label = "callee"},
    Row{.field = "Call.args count",
        .before = "const c = f(x)",
        .after = "const c = f(x, x)",
        .label = "args"},
    Row{.field = "Call.args presence",
        .before = "const c = f()",
        .after = "const c = f(x)",
        .label = "args"},
    Row{.field = "Call.args value",
        .before = "const c = f(x)",
        .after = "const c = f(y)",
        .label = "args"},
    Row{.field = "Call.args order",
        .before = "const c = f(a, b)",
        .after = "const c = f(b, a)",
        .label = "args"},
    Row{.field = "Index.base",
        .before = "const c = a[0]",
        .after = "const c = b[0]",
        .label = "base"},
    Row{.field = "Index.subscript (bound to range)",
        .before = "const c = a[1]",
        .after = "const c = a[1..]",
        .label = "subscript"},
    Row{.field = "Index.subscript (lower from the end)",
        .before = "const c = a[1]",
        .after = "const c = a[^1]",
        .label = "subscript"},
    Row{.field = "Index.subscript (upper from the end)",
        .before = "const c = a[..1]",
        .after = "const c = a[..^1]",
        .label = "subscript"},
    Row{.field = "Index.subscript (lower to upper)",
        .before = "const c = a[1..]",
        .after = "const c = a[..1]",
        .label = "subscript"},
    Row{.field = "Index.lower",
        .before = "const c = a[x..]",
        .after = "const c = a[y..]",
        .label = "lower"},
    Row{.field = "Index.upper",
        .before = "const c = a[..x]",
        .after = "const c = a[..y]",
        .label = "upper"},
    Row{.field = "Member.base",
        .before = "const c = f().x",
        .after = "const c = g().x",
        .label = "base"},
    Row{.field = "Member.name",
        .before = "const c = f().x",
        .after = "const c = f().y",
        .label = "name"},
    Row{.field = "ContextCase.name",
        .before = "const c = .a",
        .after = "const c = .b",
        .label = "name"},
    Row{.field = "Propagate.operand",
        .before = "const c = a?",
        .after = "const c = b?",
        .label = "operand"},
    Row{.field = "ArrayLiteral.elements value",
        .before = "const c = [a]",
        .after = "const c = [b]",
        .label = "elements"},
    Row{.field = "ArrayLiteral.elements count",
        .before = "const c = [a]",
        .after = "const c = [a, a]",
        .label = "elements"},
    Row{.field = "ArrayLiteral.elements spread",
        .before = "const c = [a]",
        .after = "const c = [..a]",
        .label = "elements"},
    Row{.field = "ArrayLiteral.elements order",
        .before = "const c = [a, ..b]",
        .after = "const c = [..a, b]",
        .label = "elements"},
    Row{.field = "StructLiteral.path",
        .before = "const c = S {}",
        .after = "const c = T {}",
        .label = "path"},
    Row{.field = "StructLiteral.fields name",
        .before = "const c = S { a: 1 }",
        .after = "const c = S { b: 1 }",
        .label = "fields"},
    Row{.field = "StructLiteral.fields value",
        .before = "const c = S { a: 1 }",
        .after = "const c = S { a: 2 }",
        .label = "fields"},
    Row{.field = "StructLiteral.fields count",
        .before = "const c = S { a: 1 }",
        .after = "const c = S { a: 1, b: 1 }",
        .label = "fields"},
    Row{.field = "CatchExpr.lhs",
        .before = "const c = a catch 0",
        .after = "const c = b catch 0",
        .label = "lhs"},
    Row{.field = "CatchExpr.capture presence",
        .before = "const c = a catch 0",
        .after = "const c = a catch |e| 0",
        .label = "capture"},
    Row{.field = "CatchExpr.capture name",
        .before = "const c = a catch |e| 0",
        .after = "const c = a catch |f| 0",
        .label = "capture"},
    Row{.field = "CatchExpr.handler",
        .before = "const c = a catch 0",
        .after = "const c = a catch 1",
        .label = "handler"},
    // FnDecl: pub, name, generics (names and constraints), params (count, order, mode, name and
    // type), result, from (name and self), throws and the body (block or expression).
    Row{.field = "FnDecl.pub", .before = "fn f() {}", .after = "pub fn f() {}", .label = "pub"},
    Row{.field = "FnDecl.name", .before = "fn f() {}", .after = "fn g() {}", .label = "name"},
    Row{.field = "FnDecl.generics presence",
        .before = "fn f() {}",
        .after = "fn f<T>() {}",
        .label = "generics"},
    Row{.field = "GenericParam.name",
        .before = "fn f<T>() {}",
        .after = "fn f<U>() {}",
        .label = "generics"},
    Row{.field = "FnDecl.generics count",
        .before = "fn f<T>() {}",
        .after = "fn f<T, U>() {}",
        .label = "generics"},
    Row{.field = "GenericParam.constraints presence",
        .before = "fn f<T>() {}",
        .after = "fn f<T: C>() {}",
        .label = "generics"},
    Row{.field = "GenericParam.constraints path",
        .before = "fn f<T: C>() {}",
        .after = "fn f<T: D>() {}",
        .label = "generics"},
    Row{.field = "GenericParam.constraints count",
        .before = "fn f<T: C>() {}",
        .after = "fn f<T: C + D>() {}",
        .label = "generics"},
    Row{.field = "GenericParam.constraints order",
        .before = "fn f<T: C + D>() {}",
        .after = "fn f<T: D + C>() {}",
        .label = "generics"},
    Row{.field = "FnDecl.params presence",
        .before = "fn f() {}",
        .after = "fn f(a: u8) {}",
        .label = "params"},
    Row{.field = "Param.name",
        .before = "fn f(a: u8) {}",
        .after = "fn f(b: u8) {}",
        .label = "params"},
    Row{.field = "Param.mode (implicit to edit)",
        .before = "fn f(a: u8) {}",
        .after = "fn f(edit a: u8) {}",
        .label = "params"},
    Row{.field = "Param.mode (implicit read to read)",
        .before = "fn f(a: u8) {}",
        .after = "fn f(read a: u8) {}",
        .label = "params"},
    Row{.field = "Param.mode (read to take)",
        .before = "fn f(read a: u8) {}",
        .after = "fn f(take a: u8) {}",
        .label = "params"},
    Row{.field = "FnDecl.params order",
        .before = "fn f(a: u8, b: u16) {}",
        .after = "fn f(b: u16, a: u8) {}",
        .label = "params"},
    Row{.field = "Param.type",
        .before = "fn f(a: u8) {}",
        .after = "fn f(a: u16) {}",
        .label = "params"},
    Row{.field = "FnDecl.result presence",
        .before = "fn f() {}",
        .after = "fn f() -> u8 {}",
        .label = "result"},
    Row{.field = "FnDecl.result type",
        .before = "fn f() -> u8 {}",
        .after = "fn f() -> u16 {}",
        .label = "result"},
    Row{.field = "FnDecl.from presence",
        .before = "fn f(a: u8) -> u8 {}",
        .after = "fn f(a: u8) -> u8 from a {}",
        .label = "from"},
    Row{.field = "FromClause.name",
        .before = "fn f(a: u8, b: u8) -> u8 from a {}",
        .after = "fn f(a: u8, b: u8) -> u8 from b {}",
        .label = "from"},
    Row{.field = "FromClause.self",
        .before = "fn f() -> u8 from self {}",
        .after = "fn f() -> u8 from s {}",
        .label = "from"},
    Row{.field = "FromClause.static_data",
        .before = "fn f() -> u8 from static {}",
        .after = "fn f() -> u8 from s {}",
        .label = "from"},
    Row{.field = "FnDecl.throws presence",
        .before = "fn f() {}",
        .after = "fn f() throws(E) {}",
        .label = "throws"},
    Row{.field = "FnDecl.throws type",
        .before = "fn f() throws(E) {}",
        .after = "fn f() throws(F) {}",
        .label = "throws"},
    Row{.field = "FnDecl.body (block to expression)",
        .before = "fn f() {}",
        .after = "fn f() => 1",
        .label = "body"},
    Row{.field = "FnDecl.body (a statement of the block)",
        .before = "fn f() {\n    save()\n}",
        .after = "fn f() {\n    load()\n}",
        .label = "body"},
    Row{.field = "FnDecl.body (the expression)",
        .before = "fn f() => 1",
        .after = "fn f() => 2",
        .label = "body"},
    // TestDecl: name (the string) and body. ComptimeAssert: its condition, as an item.
    Row{.field = "TestDecl.name",
        .before = "test \"a\" {}",
        .after = "test \"b\" {}",
        .label = "name"},
    Row{.field = "TestDecl.body",
        .before = "test \"a\" {\n    return\n}",
        .after = "test \"a\" {\n    throw .a\n}",
        .label = "body"},
    Row{.field = "ComptimeAssert.condition (item)",
        .before = "comptime assert(a)",
        .after = "comptime assert(b)",
        .label = "condition"},
    // Statements: Binding (kind, name, type, init), ConstStmt, Discard, Assignment (op, place,
    // value), Return, Throw, ExprStmt and BlockStmt (count and order of its statements).
    Row{.field = "Binding.kind",
        .before = "fn f() {\n    let a = 1\n}",
        .after = "fn f() {\n    var a = 1\n}",
        .label = "kind"},
    Row{.field = "Binding.name",
        .before = "fn f() {\n    let a = 1\n}",
        .after = "fn f() {\n    let b = 1\n}",
        .label = "name"},
    Row{.field = "Binding.type presence",
        .before = "fn f() {\n    let a = 1\n}",
        .after = "fn f() {\n    let a: u8 = 1\n}",
        .label = "type"},
    Row{.field = "Binding.type",
        .before = "fn f() {\n    let a: u8 = 1\n}",
        .after = "fn f() {\n    let a: u16 = 1\n}",
        .label = "type"},
    Row{.field = "Binding.init",
        .before = "fn f() {\n    let a = 1\n}",
        .after = "fn f() {\n    let a = 2\n}",
        .label = "init"},
    Row{.field = "ConstStmt.name",
        .before = "fn f() {\n    const a = 1\n}",
        .after = "fn f() {\n    const b = 1\n}",
        .label = "name"},
    Row{.field = "ConstStmt.type",
        .before = "fn f() {\n    const a: u8 = 1\n}",
        .after = "fn f() {\n    const a: u16 = 1\n}",
        .label = "type"},
    Row{.field = "ConstStmt.init",
        .before = "fn f() {\n    const a = 1\n}",
        .after = "fn f() {\n    const a = 2\n}",
        .label = "init"},
    Row{.field = "Discard.expr",
        .before = "fn f() {\n    _ = a\n}",
        .after = "fn f() {\n    _ = b\n}",
        .label = "expr"},
    Row{.field = "Assignment.op",
        .before = "fn f() {\n    a = 1\n}",
        .after = "fn f() {\n    a += 1\n}",
        .label = "op"},
    Row{.field = "Assignment.place",
        .before = "fn f() {\n    a = 1\n}",
        .after = "fn f() {\n    b = 1\n}",
        .label = "place"},
    Row{.field = "Assignment.value",
        .before = "fn f() {\n    a = 1\n}",
        .after = "fn f() {\n    a = 2\n}",
        .label = "value"},
    Row{.field = "Return.value presence",
        .before = "fn f() {\n    return\n}",
        .after = "fn f() {\n    return a\n}",
        .label = "value"},
    Row{.field = "Return.value",
        .before = "fn f() {\n    return a\n}",
        .after = "fn f() {\n    return b\n}",
        .label = "value"},
    Row{.field = "Throw.value",
        .before = "fn f() {\n    throw .a\n}",
        .after = "fn f() {\n    throw .b\n}",
        .label = "value"},
    Row{.field = "ExprStmt.expr",
        .before = "fn f() {\n    save()\n}",
        .after = "fn f() {\n    load()\n}",
        .label = "expr"},
    Row{.field = "BlockStmt.statements count",
        .before = "fn f() {\n    save()\n}",
        .after = "fn f() {\n    save()\n    save()\n}",
        .label = "statements"},
    Row{.field = "BlockStmt.statements order",
        .before = "fn f() {\n    save()\n    load()\n}",
        .after = "fn f() {\n    load()\n    save()\n}",
        .label = "statements"},
    // Step 7: If (condition, then, else), For (binding, from, to, body), Match (scrutinee and
    // arms), BlockExpr, and the patterns. A leading dot is part of the path of a case in the dump,
    // so it has no row of its own: the golden dump of the control-flow test pins it.
    Row{.field = "If.condition",
        .before = "fn f() {\n    if a { }\n}",
        .after = "fn f() {\n    if b { }\n}",
        .label = "condition"},
    Row{.field = "If.then",
        .before = "fn f() {\n    if a { }\n}",
        .after = "fn f() {\n    if a { f() }\n}",
        .label = "then"},
    Row{.field = "If.else presence",
        .before = "fn f() {\n    if a { }\n}",
        .after = "fn f() {\n    if a { } else { }\n}",
        .label = "else"},
    Row{.field = "If.else block content",
        .before = "fn f() {\n    if a { } else { }\n}",
        .after = "fn f() {\n    if a { } else { f() }\n}",
        .label = "else"},
    Row{.field = "If.else (block to if)",
        .before = "fn f() {\n    if a { } else { }\n}",
        .after = "fn f() {\n    if a { } else if b { }\n}",
        .label = "else"},
    Row{.field = "If.else chain length",
        .before = "fn f() {\n    if a { } else if b { }\n}",
        .after = "fn f() {\n    if a { } else if b { } else if c { }\n}",
        .label = "else"},
    Row{.field = "For.binding name",
        .before = "fn f() {\n    for i in 0..n { }\n}",
        .after = "fn f() {\n    for j in 0..n { }\n}",
        .label = "binding"},
    Row{.field = "For.binding (name to wildcard)",
        .before = "fn f() {\n    for i in 0..n { }\n}",
        .after = "fn f() {\n    for _ in 0..n { }\n}",
        .label = "binding"},
    Row{.field = "For.from",
        .before = "fn f() {\n    for i in 0..n { }\n}",
        .after = "fn f() {\n    for i in 1..n { }\n}",
        .label = "from"},
    Row{.field = "For.to",
        .before = "fn f() {\n    for i in 0..n { }\n}",
        .after = "fn f() {\n    for i in 0..m { }\n}",
        .label = "to"},
    Row{.field = "For.body",
        .before = "fn f() {\n    for i in 0..n { }\n}",
        .after = "fn f() {\n    for i in 0..n { f() }\n}",
        .label = "body"},
    Row{.field = "Match.scrutinee",
        .before = "fn f() {\n    match a { _ => 1 }\n}",
        .after = "fn f() {\n    match b { _ => 1 }\n}",
        .label = "scrutinee"},
    Row{.field = "Match.mode (none to take)",
        .before = "fn f() {\n    match a { _ => 1 }\n}",
        .after = "fn f() {\n    match take a { _ => 1 }\n}",
        .label = "mode"},
    Row{.field = "Match.mode (take to edit)",
        .before = "fn f() {\n    match take a { _ => 1 }\n}",
        .after = "fn f() {\n    match edit a { _ => 1 }\n}",
        .label = "mode"},
    Row{.field = "Match.arms count",
        .before = "fn f() {\n    match a { _ => 1 }\n}",
        .after = "fn f() {\n    match a { _ => 1, _ => 1 }\n}",
        .label = "arms"},
    Row{.field = "Match.arms order",
        .before = "fn f() {\n    match a { .b => 1, .c => 2 }\n}",
        .after = "fn f() {\n    match a { .c => 2, .b => 1 }\n}",
        .label = "arms"},
    Row{.field = "Arm.pattern (wildcard to binding)",
        .before = "fn f() {\n    match a { _ => 1 }\n}",
        .after = "fn f() {\n    match a { b => 1 }\n}",
        .label = "arms"},
    Row{.field = "Arm.pattern (binding to case)",
        .before = "fn f() {\n    match a { b => 1 }\n}",
        .after = "fn f() {\n    match a { .b => 1 }\n}",
        .label = "arms"},
    Row{.field = "Arm.body",
        .before = "fn f() {\n    match a { _ => 1 }\n}",
        .after = "fn f() {\n    match a { _ => 2 }\n}",
        .label = "arms"},
    Row{.field = "Arm.body (expression to block)",
        .before = "fn f() {\n    match a { _ => 1 }\n}",
        .after = "fn f() {\n    match a { _ => { } }\n}",
        .label = "arms"},
    Row{.field = "BlockExpr.block (match arm)",
        .before = "fn f() {\n    match a { _ => { } }\n}",
        .after = "fn f() {\n    match a { _ => { f() } }\n}",
        .label = "arms"},
    Row{.field = "BlockExpr.block (catch)",
        .before = "const c = a catch { f() }",
        .after = "const c = a catch { g() }",
        .label = "block"},
    Row{.field = "CatchExpr.handler (expression to block)",
        .before = "const c = a catch 0",
        .after = "const c = a catch { f() }",
        .label = "handler"},
    Row{.field = "CatchExpr.capture with a block",
        .before = "const c = a catch { f() }",
        .after = "const c = a catch |e| { f() }",
        .label = "capture"},
    Row{.field = "BindingPattern.name",
        .before = "fn f() {\n    match a { b => 1 }\n}",
        .after = "fn f() {\n    match a { c => 1 }\n}",
        .label = "name"},
    Row{.field = "CasePattern.path segment",
        .before = "fn f() {\n    match a { .b => 1 }\n}",
        .after = "fn f() {\n    match a { .c => 1 }\n}",
        .label = "path"},
    Row{.field = "CasePattern.path segment count",
        .before = "fn f() {\n    match a { T.b => 1 }\n}",
        .after = "fn f() {\n    match a { T.c.b => 1 }\n}",
        .label = "path"},
    Row{.field = "CasePattern.path (leading dot to type)",
        .before = "fn f() {\n    match a { .b => 1 }\n}",
        .after = "fn f() {\n    match a { T.b => 1 }\n}",
        .label = "path"},
    Row{.field = "CasePattern.payload presence",
        .before = "fn f() {\n    match a { .b => 1 }\n}",
        .after = "fn f() {\n    match a { .b() => 1 }\n}",
        .label = "payload"},
    Row{.field = "CasePattern.payload count",
        .before = "fn f() {\n    match a { .b() => 1 }\n}",
        .after = "fn f() {\n    match a { .b(_) => 1 }\n}",
        .label = "payload"},
    Row{.field = "CasePattern.payload element",
        .before = "fn f() {\n    match a { .b(c) => 1 }\n}",
        .after = "fn f() {\n    match a { .b(d) => 1 }\n}",
        .label = "payload"},
    Row{.field = "CasePattern.payload element kind",
        .before = "fn f() {\n    match a { .b(_) => 1 }\n}",
        .after = "fn f() {\n    match a { .b(c) => 1 }\n}",
        .label = "payload"},
    Row{.field = "CasePattern.payload order",
        .before = "fn f() {\n    match a { .b(c, _) => 1 }\n}",
        .after = "fn f() {\n    match a { .b(_, c) => 1 }\n}",
        .label = "payload"},
    Row{.field = "CasePattern.payload nested case",
        .before = "fn f() {\n    match a { .b(.c) => 1 }\n}",
        .after = "fn f() {\n    match a { .b(.d) => 1 }\n}",
        .label = "payload"},
    Row{.field = "CasePattern.payload nested payload",
        .before = "fn f() {\n    match a { .b(.c) => 1 }\n}",
        .after = "fn f() {\n    match a { .b(.c(_)) => 1 }\n}",
        .label = "payload"},
    // AttributedDecl: the attributes (name, count, order, argument forms, values, parentheses) and
    // the
    // declaration under them. The attributes of a struct member are the same list.
    Row{.field = "AttributedDecl.attributes name",
        .before = "@a\nstruct S { }",
        .after = "@b\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttributedDecl.attributes count",
        .before = "@a\nstruct S { }",
        .after = "@a @a\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttributedDecl.attributes order",
        .before = "@a @b\nstruct S { }",
        .after = "@b @a\nstruct S { }",
        .label = "attributes"},
    Row{.field = "Attribute.parentheses",
        .before = "@a\nstruct S { }",
        .after = "@a()\nstruct S { }",
        .label = "attributes"},
    Row{.field = "Attribute.args count",
        .before = "@a(1)\nstruct S { }",
        .after = "@a(1, 1)\nstruct S { }",
        .label = "attributes"},
    Row{.field = "Attribute.args order",
        .before = "@a(1, x)\nstruct S { }",
        .after = "@a(x, 1)\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttrArg.form (path to integer)",
        .before = "@a(x)\nstruct S { }",
        .after = "@a(1)\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttrArg.form (integer to string)",
        .before = "@a(1)\nstruct S { }",
        .after = "@a(\"1\")\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttrArg.integer value",
        .before = "@a(1)\nstruct S { }",
        .after = "@a(2)\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttrArg.string value",
        .before = "@a(\"x\")\nstruct S { }",
        .after = "@a(\"y\")\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttrArg.path segment name",
        .before = "@a(x.y)\nstruct S { }",
        .after = "@a(x.z)\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttrArg.path segment count",
        .before = "@a(x)\nstruct S { }",
        .after = "@a(x.x)\nstruct S { }",
        .label = "attributes"},
    Row{.field = "AttributedDecl.item",
        .before = "@a\nfn f() { }",
        .after = "@a\nfn g() { }",
        .label = "item"},
    Row{.field = "MemberNode.attributes name",
        .before = "struct S { @a x: u8 }",
        .after = "struct S { @b x: u8 }",
        .label = "attributes"},
    Row{.field = "MemberNode.attributes count",
        .before = "struct S { @a x: u8 }",
        .after = "struct S { @a @a x: u8 }",
        .label = "attributes"},
    Row{.field = "MemberNode.attributes args",
        .before = "struct S { @a(1) fn f() { } }",
        .after = "struct S { @a(2) fn f() { } }",
        .label = "attributes"},
    // StructDecl: pub, name, generics, conformance and the members (count, order, kind of member).
    Row{.field = "StructDecl.pub",
        .before = "struct S { }",
        .after = "pub struct S { }",
        .label = "pub"},
    Row{.field = "StructDecl.name",
        .before = "struct S { }",
        .after = "struct T { }",
        .label = "name"},
    Row{.field = "StructDecl.generics presence",
        .before = "struct S { }",
        .after = "struct S<T> { }",
        .label = "generics"},
    Row{.field = "StructDecl.generics constraint",
        .before = "struct S<T: A> { }",
        .after = "struct S<T: B> { }",
        .label = "generics"},
    Row{.field = "StructDecl.conformance presence",
        .before = "struct S { }",
        .after = "struct S: I { }",
        .label = "conformance"},
    Row{.field = "StructDecl.conformance path",
        .before = "struct S: I { }",
        .after = "struct S: J { }",
        .label = "conformance"},
    Row{.field = "StructDecl.conformance segment count",
        .before = "struct S: I { }",
        .after = "struct S: I.I { }",
        .label = "conformance"},
    Row{.field = "StructDecl.members count",
        .before = "struct S { }",
        .after = "struct S { a: u8 }",
        .label = "members"},
    Row{.field = "StructDecl.members order",
        .before = "struct S { a: u8, b: u8 }",
        .after = "struct S { b: u8, a: u8 }",
        .label = "members"},
    Row{.field = "StructDecl.members (field to method)",
        .before = "struct S { a: u8 }",
        .after = "struct S { fn a() { } }",
        .label = "members"},
    // Field: pub, name, type, and the default (presence and value).
    Row{.field = "Field.pub",
        .before = "struct S { a: u8 }",
        .after = "struct S { pub a: u8 }",
        .label = "pub"},
    Row{.field = "Field.name",
        .before = "struct S { a: u8 }",
        .after = "struct S { b: u8 }",
        .label = "name"},
    Row{.field = "Field.type",
        .before = "struct S { a: u8 }",
        .after = "struct S { a: u16 }",
        .label = "type"},
    Row{.field = "Field.default presence",
        .before = "struct S { a: u8 }",
        .after = "struct S { a: u8 = 1 }",
        .label = "default"},
    Row{.field = "Field.default value",
        .before = "struct S { a: u8 = 1 }",
        .after = "struct S { a: u8 = 2 }",
        .label = "default"},
    // MethodDecl: the receiver, and the function (pub, name, generics, params, result, throws,
    // body).
    Row{.field = "MethodDecl.receiver (none to edit)",
        .before = "struct S { fn f() { } }",
        .after = "struct S { edit fn f() { } }",
        .label = "receiver"},
    Row{.field = "MethodDecl.receiver (edit to take)",
        .before = "struct S { edit fn f() { } }",
        .after = "struct S { take fn f() { } }",
        .label = "receiver"},
    Row{.field = "MethodDecl.receiver (take to read)",
        .before = "struct S { take fn f() { } }",
        .after = "struct S { read fn f() { } }",
        .label = "receiver"},
    Row{.field = "MethodDecl.receiver (read to static)",
        .before = "struct S { read fn f() { } }",
        .after = "struct S { static fn f() { } }",
        .label = "receiver"},
    Row{.field = "MethodDecl.fn pub",
        .before = "struct S { fn f() { } }",
        .after = "struct S { pub fn f() { } }",
        .label = "pub"},
    Row{.field = "MethodDecl.fn name",
        .before = "struct S { fn f() { } }",
        .after = "struct S { fn g() { } }",
        .label = "name"},
    Row{.field = "MethodDecl.fn params",
        .before = "struct S { fn f() { } }",
        .after = "struct S { fn f(a: u8) { } }",
        .label = "params"},
    Row{.field = "MethodDecl.fn result",
        .before = "struct S { fn f() { } }",
        .after = "struct S { fn f() -> u8 { } }",
        .label = "result"},
    Row{.field = "MethodDecl.fn throws",
        .before = "struct S { fn f() -> u8 { } }",
        .after = "struct S { fn f() -> u8 throws(E) { } }",
        .label = "throws"},
    Row{.field = "MethodDecl.fn body (block to expression)",
        .before = "struct S { fn f() { } }",
        .after = "struct S { fn f() => 1 }",
        .label = "body"},
    Row{.field = "MethodDecl.fn body statements",
        .before = "struct S { fn f() { return } }",
        .after = "struct S { fn f() { return 1 } }",
        .label = "body"},
    // DropBlock: its body.
    Row{.field = "DropBlock.body",
        .before = "struct S { drop { return } }",
        .after = "struct S { drop { f() } }",
        .label = "body"},
    // EnumDecl and EnumCase: pub, name, generics, conformance and the cases (name, count, order,
    // payload count, type and order).
    Row{.field = "EnumDecl.pub", .before = "enum E { }", .after = "pub enum E { }", .label = "pub"},
    Row{.field = "EnumDecl.name", .before = "enum E { }", .after = "enum F { }", .label = "name"},
    Row{.field = "EnumDecl.generics presence",
        .before = "enum E { }",
        .after = "enum E<T> { }",
        .label = "generics"},
    Row{.field = "EnumDecl.conformance presence",
        .before = "enum E { }",
        .after = "enum E: I { }",
        .label = "conformance"},
    Row{.field = "EnumDecl.conformance path",
        .before = "enum E: I { }",
        .after = "enum E: J { }",
        .label = "conformance"},
    Row{.field = "EnumCase.name",
        .before = "enum E { a }",
        .after = "enum E { b }",
        .label = "cases"},
    Row{.field = "EnumDecl.cases count",
        .before = "enum E { a }",
        .after = "enum E { a, b }",
        .label = "cases"},
    Row{.field = "EnumDecl.cases order",
        .before = "enum E { a, b }",
        .after = "enum E { b, a }",
        .label = "cases"},
    Row{.field = "EnumCase.payload presence",
        .before = "enum E { a }",
        .after = "enum E { a(u8) }",
        .label = "cases"},
    Row{.field = "EnumCase.payload count",
        .before = "enum E { a(u8) }",
        .after = "enum E { a(u8, u8) }",
        .label = "cases"},
    Row{.field = "EnumCase.payload type",
        .before = "enum E { a(u8) }",
        .after = "enum E { a(u16) }",
        .label = "cases"},
    Row{.field = "EnumCase.payload order",
        .before = "enum E { a(u8, u16) }",
        .after = "enum E { a(u16, u8) }",
        .label = "cases"},
    Row{.field = "EnumCase.payload owner",
        .before = "enum E { a(u8), b }",
        .after = "enum E { a, b(u8) }",
        .label = "cases"},
    // InterfaceDecl and MethodSig: pub, name, the signatures (count, order) and each part of one.
    Row{.field = "InterfaceDecl.pub",
        .before = "interface I { }",
        .after = "pub interface I { }",
        .label = "pub"},
    Row{.field = "InterfaceDecl.name",
        .before = "interface I { }",
        .after = "interface J { }",
        .label = "name"},
    Row{.field = "InterfaceDecl.sigs count",
        .before = "interface I { }",
        .after = "interface I { fn f() }",
        .label = "sigs"},
    Row{.field = "InterfaceDecl.sigs order",
        .before = "interface I { fn f(), fn g() }",
        .after = "interface I { fn g(), fn f() }",
        .label = "sigs"},
    Row{.field = "MethodSig.receiver (none to edit)",
        .before = "interface I { fn f() }",
        .after = "interface I { edit fn f() }",
        .label = "receiver"},
    Row{.field = "MethodSig.receiver (edit to take)",
        .before = "interface I { edit fn f() }",
        .after = "interface I { take fn f() }",
        .label = "receiver"},
    Row{.field = "MethodSig.receiver (take to read)",
        .before = "interface I { take fn f() }",
        .after = "interface I { read fn f() }",
        .label = "receiver"},
    Row{.field = "MethodSig.receiver (read to static)",
        .before = "interface I { read fn f() }",
        .after = "interface I { static fn f() }",
        .label = "receiver"},
    Row{.field = "MethodSig.name",
        .before = "interface I { fn f() }",
        .after = "interface I { fn g() }",
        .label = "name"},
    Row{.field = "MethodSig.generics",
        .before = "interface I { fn f() }",
        .after = "interface I { fn f<T>() }",
        .label = "generics"},
    Row{.field = "MethodSig.params presence",
        .before = "interface I { fn f() }",
        .after = "interface I { fn f(a: u8) }",
        .label = "params"},
    Row{.field = "MethodSig.params mode",
        .before = "interface I { fn f(a: u8) }",
        .after = "interface I { fn f(edit a: u8) }",
        .label = "params"},
    Row{.field = "MethodSig.params type",
        .before = "interface I { fn f(a: u8) }",
        .after = "interface I { fn f(a: u16) }",
        .label = "params"},
    Row{.field = "MethodSig.result presence",
        .before = "interface I { fn f() }",
        .after = "interface I { fn f() -> u8 }",
        .label = "result"},
    Row{.field = "MethodSig.result type",
        .before = "interface I { fn f() -> u8 }",
        .after = "interface I { fn f() -> u16 }",
        .label = "result"},
    Row{.field = "MethodSig.from presence",
        .before = "interface I { fn f(a: u8) -> u8 }",
        .after = "interface I { fn f(a: u8) -> u8 from a }",
        .label = "from"},
    Row{.field = "MethodSig.from name",
        .before = "interface I { fn f(a: u8, b: u8) -> u8 from a }",
        .after = "interface I { fn f(a: u8, b: u8) -> u8 from b }",
        .label = "from"},
    Row{.field = "MethodSig.from self",
        .before = "interface I { fn f(a: u8) -> u8 from a }",
        .after = "interface I { fn f(a: u8) -> u8 from self }",
        .label = "from"},
    Row{.field = "MethodSig.throws presence",
        .before = "interface I { fn f() }",
        .after = "interface I { fn f() throws(E) }",
        .label = "throws"},
    Row{.field = "MethodSig.throws type",
        .before = "interface I { fn f() throws(E) }",
        .after = "interface I { fn f() throws(F) }",
        .label = "throws"},
    // ImplDecl: the interface path, the type and the methods (count, order, each part of one).
    Row{.field = "ImplDecl.path name",
        .before = "impl I for S { }",
        .after = "impl J for S { }",
        .label = "path"},
    Row{.field = "ImplDecl.path segment count",
        .before = "impl I for S { }",
        .after = "impl I.I for S { }",
        .label = "path"},
    Row{.field = "ImplDecl.type",
        .before = "impl I for S { }",
        .after = "impl I for T { }",
        .label = "type"},
    Row{.field = "ImplDecl.type arguments",
        .before = "impl I for S { }",
        .after = "impl I for S<u8> { }",
        .label = "type"},
    Row{.field = "ImplDecl.methods count",
        .before = "impl I for S { }",
        .after = "impl I for S { fn f() { } }",
        .label = "methods"},
    Row{.field = "ImplDecl.methods order",
        .before = "impl I for S { fn f() { }, fn g() { } }",
        .after = "impl I for S { fn g() { }, fn f() { } }",
        .label = "methods"},
    Row{.field = "ImplDecl.method receiver",
        .before = "impl I for S { fn f() { } }",
        .after = "impl I for S { take fn f() { } }",
        .label = "receiver"},
    Row{.field = "ImplDecl.method pub",
        .before = "impl I for S { fn f() { } }",
        .after = "impl I for S { pub fn f() { } }",
        .label = "pub"},
};

// Every row: the full dump tells its two programs apart.
TEST(FieldSensitivity, EveryRowIsShownByTheDump) {
    for (const Row& row : kRows) {
        EXPECT_TRUE(tells_apart(row, kShape)) << "the dump does not show " << row.field;
    }
}

// Every row: with its field left out, the two programs are the same, so the field is the only
// difference between them.
TEST(FieldSensitivity, EveryRowChangesOnlyItsField) {
    for (const Row& row : kRows) {
        EXPECT_EQ(dump_of(row.before, without(row.label)), dump_of(row.after, without(row.label)))
            << "more than the field " << row.field << " differs";
    }
}

// The mutation self-check: the row check passes on the real dump and fails on the mutant that drops
// the row's label. This covers pub, the item alias presence and the tail, among the others.
TEST(FieldSensitivity, EveryDroppedLabelIsCaughtByItsRow) {
    for (const Row& row : kRows) {
        EXPECT_TRUE(tells_apart(row, kShape)) << "the dump does not show " << row.field;
        EXPECT_FALSE(tells_apart(row, without(row.label)))
            << "a dump without " << row.label << " still shows " << row.field;
    }
}

// The same program gives the same dump, parse after parse.
TEST(FieldSensitivity, TheSameProgramGivesTheSameDump) {
    for (const Row& row : kRows) {
        EXPECT_EQ(dump_of(row.after), dump_of(row.after)) << "field " << row.field;
    }
}

// The marker of a call argument (ADR 0054). Not a row: until it is checked, a marker is reported.
TEST(FieldSensitivity, TheEditMarkerOfACallArgumentIsShown) {
    constexpr std::string_view kPlain = "const c = f(x, y)";
    constexpr std::string_view kMarked = "const c = f(x, edit y)";
    const nex_test::DumpOptions shape{.offsets = false, .header = false, .omit = {}};
    EXPECT_NE(dump_program(kPlain, shape), dump_program(kMarked, shape));
    EXPECT_EQ(dump_program(kPlain, without("marks")), dump_program(kMarked, without("marks")));
}

// A comptime assert is one node kind in two places: an item at module level (a decl) and a
// statement in a block (a stmt). Its fields are the same in both, so the two dumps differ in the
// category word only: the line of the statement is the line of the item, from the kind on.
TEST(FieldSensitivity, AComptimeAssertItemAndStatementDifferOnlyInTheirCategory) {
    const std::string item = dump_of("comptime assert(a)", kShape);
    const std::string statement = dump_of("fn f() {\n    comptime assert(a)\n}", kShape);
    ASSERT_TRUE(item.starts_with("decl ComptimeAssert")) << item;
    const std::size_t at = statement.find("stmt ComptimeAssert");
    ASSERT_NE(at, std::string::npos) << statement;
    const std::string_view item_line = std::string_view{item}.substr(0, item.find('\n'));
    const std::string_view statement_line =
        std::string_view{statement}.substr(at, statement.find('\n', at) - at);
    EXPECT_EQ(item_line.substr(std::string_view{"decl "}.size()),
              statement_line.substr(std::string_view{"stmt "}.size()));
}

// ----- Hand-built trees: one span or one kind changes, nothing else does -----

// A span as begin and end offsets, before it is made into a span of the fixture's file.
struct Range {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
};

// The texts that the hand-built trees are built over. A tree is built over the fixture of one of
// them, so its spans are offsets into that text.
constexpr std::string_view kArrayText = "type T = [u8; 4]";
constexpr std::string_view kImportText = "import a";
constexpr std::string_view kErrorTypeText = "type T = u8";

// The problems that validate_syntax finds in a tree built over the fixture's text, as messages. A
// hand-built tree is given what a parse gives the check: the fixture holds the text and the file,
// and the tokens come from the lexer.
[[nodiscard]] std::vector<std::string> problems_of(const nex_test::Fixture& fixture,
                                                   const nex::SyntaxTree& tree) {
    const std::string_view source = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    return nex_test::validate_syntax(tree, source, tokens, fixture.id);
}

// The verdict on one hand-built tree: a valid tree has no problem, and a tree built to break a rule
// of validate_syntax has at least one.
void expect_verdict(std::span<const std::string> problems, bool valid) {
    if (valid) {
        nex_test::expect_no_problems(problems);
    } else {
        EXPECT_FALSE(problems.empty()) << "a tree built to break a rule has no problem";
    }
}

// The spans of the nodes of "type T = [u8; 4]" and the literal kind: the defaults are the parse.
struct ArrayParts {
    Range alias{.begin = 0, .end = 16};
    Range element{.begin = 10, .end = 12};
    Range array{.begin = 9, .end = 16};
    Range length{.begin = 14, .end = 15};
    nex::LiteralKind kind{nex::LiteralKind::integer};
};

// The tree of kArrayText with the given spans and literal kind.
[[nodiscard]] nex::SyntaxTree array_tree(const nex_test::Fixture& fixture,
                                         const ArrayParts& parts) {
    const auto at = [](Range range) { return range_in(range.begin, range.end); };
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 10, 12)};
    const nex::TypeId element = tree.add(nex::TypeNode{
        .span = at(parts.element),
        .data =
            nex::NamedType{.path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                           .type_args = {}}});
    const nex::ExprId length =
        tree.add(nex::ExprNode{.span = at(parts.length), .data = nex::Literal{.kind = parts.kind}});
    const nex::TypeId array = tree.add(nex::TypeNode{
        .span = at(parts.array), .data = nex::ArrayType{.element = element, .length = length}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = at(parts.alias),
        .data =
            nex::TypeAlias{.pub = false, .name = at(Range{.begin = 5, .end = 6}), .type = array}}));
    return tree;
}

// The dump of the tree of kArrayText with the given spans and literal kind.
[[nodiscard]] std::string dump_array(const ArrayParts& parts, nex_test::DumpOptions options) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kArrayText});
    return nex_test::dump(array_tree(fixture, parts), fixture.map.text(fixture.id).value(),
                          options);
}

// The problems of the tree of kArrayText with the given spans and literal kind.
[[nodiscard]] std::vector<std::string> array_problems(const ArrayParts& parts) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kArrayText});
    return problems_of(fixture, array_tree(fixture, parts));
}

// Each node's span, changed by one byte: the full dump changes, and without the offsets the dump is
// the same. Only the span differs, so the span shows in the offsets and nowhere else. A literal's
// spelling is the text under its span, so for the literal the spelling is left out as well: the
// spelling is the one thing that a changed span moves.
TEST(FieldSensitivity, EverySpanOfAnArrayTypeChangesOnlyItsOffsets) {
    const ArrayParts base{};
    ArrayParts alias = base;
    alias.alias.end = 15;
    ArrayParts element = base;
    element.element.end = 11;
    ArrayParts array = base;
    array.array.end = 15;
    ArrayParts length = base;
    length.length.end = 14;
    expect_verdict(array_problems(base), true);

    struct Changed {
        std::string_view node;
        ArrayParts parts;
        std::string_view also_omit;
        // Whether validate_syntax accepts the tree with this span. A span that no longer holds its
        // child, or that ends inside a token, is refused. The array's span may end before its `]`:
        // the rules check containment and the token edges, not the brackets.
        bool valid;
    };

    const std::array<Changed, 4> changes{
        Changed{.node = "TypeAlias", .parts = alias, .also_omit = "", .valid = false},
        Changed{.node = "NamedType", .parts = element, .also_omit = "", .valid = false},
        Changed{.node = "ArrayType", .parts = array, .also_omit = "", .valid = true},
        Changed{.node = "Literal", .parts = length, .also_omit = "spelling", .valid = false}};
    for (const Changed& change : changes) {
        SCOPED_TRACE(std::string{change.node});
        expect_verdict(array_problems(change.parts), change.valid);
        EXPECT_NE(dump_array(base, {}), dump_array(change.parts, {})) << "span of " << change.node;
        const nex_test::DumpOptions shape{
            .offsets = false, .header = false, .omit = change.also_omit};
        EXPECT_EQ(dump_array(base, shape), dump_array(change.parts, shape))
            << "span of " << change.node << " changes more than its offsets";
    }
}

// The literal kind: shown in the dump, and with it left out the two literals are the same.
TEST(FieldSensitivity, TheLiteralKindIsShownAndNothingElseIsChanged) {
    const ArrayParts integer{};
    ArrayParts quoted{};
    quoted.kind = nex::LiteralKind::string;
    expect_verdict(array_problems(integer), true);
    expect_verdict(array_problems(quoted), true);
    EXPECT_NE(dump_array(integer, kShape), dump_array(quoted, kShape));
    EXPECT_EQ(dump_array(integer, without("kind")), dump_array(quoted, without("kind")))
        << "more than the kind differs between the literals";
}

// The tree of kImportText with the declaration's end and the segment's begin given. Its span and
// its path segment's span are the only things that change between the calls.
[[nodiscard]] nex::SyntaxTree import_tree(const nex_test::Fixture& fixture, std::uint32_t decl_end,
                                          std::uint32_t segment_begin) {
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, segment_begin, 8)};
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, decl_end),
                      .data = nex::ImportDecl{
                          .pub = false,
                          .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                          .tail = nex::ImportPlain{}}}));
    return tree;
}

[[nodiscard]] std::string dump_import(std::uint32_t decl_end, std::uint32_t segment_begin,
                                      nex_test::DumpOptions options) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kImportText});
    return nex_test::dump(import_tree(fixture, decl_end, segment_begin),
                          fixture.map.text(fixture.id).value(), options);
}

[[nodiscard]] std::vector<std::string> import_problems(std::uint32_t decl_end,
                                                       std::uint32_t segment_begin) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kImportText});
    return problems_of(fixture, import_tree(fixture, decl_end, segment_begin));
}

// The span of an import declaration shows in the offsets, and the shape is the same without them.
// A name's text is the text under its span, so a segment's span is not changed alone here.
TEST(FieldSensitivity, TheSpanOfAnImportChangesOnlyItsOffsets) {
    // The span that holds its segment is valid. The one that ends before the segment puts the
    // segment outside its parent, which validate_syntax refuses.
    expect_verdict(import_problems(8, 7), true);
    expect_verdict(import_problems(7, 7), false);
    EXPECT_NE(dump_import(8, 7, {}), dump_import(7, 7, {}));
    EXPECT_EQ(dump_import(8, 7, kShape), dump_import(7, 7, kShape));
}

// ----- Error nodes -----

// The tree of kErrorTypeText with an ErrorType as the type of its alias, and the given span.
[[nodiscard]] nex::SyntaxTree error_type_tree(const nex_test::Fixture& fixture, std::uint32_t begin,
                                              std::uint32_t end) {
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type =
        tree.add(nex::TypeNode{.span = range_in(begin, end), .data = nex::ErrorType{}});
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    return tree;
}

// An ErrorType as the type of an alias, with the given span.
[[nodiscard]] std::string dump_with_error_type(std::uint32_t begin, std::uint32_t end) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kErrorTypeText});
    return nex_test::dump(error_type_tree(fixture, begin, end),
                          fixture.map.text(fixture.id).value());
}

[[nodiscard]] std::vector<std::string> error_type_problems(std::uint32_t begin, std::uint32_t end) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kErrorTypeText});
    return problems_of(fixture, error_type_tree(fixture, begin, end));
}

// The tree of kArrayText with an ErrorExpr as the length of its array type, and the given span.
[[nodiscard]] nex::SyntaxTree error_expr_tree(const nex_test::Fixture& fixture, std::uint32_t begin,
                                              std::uint32_t end) {
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 10, 12)};
    const nex::TypeId element = tree.add(nex::TypeNode{
        .span = range_in(10, 12),
        .data =
            nex::NamedType{.path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                           .type_args = {}}});
    const nex::ExprId length =
        tree.add(nex::ExprNode{.span = range_in(begin, end), .data = nex::ErrorExpr{}});
    const nex::TypeId array = tree.add(nex::TypeNode{
        .span = range_in(9, 16), .data = nex::ArrayType{.element = element, .length = length}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 16),
        .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = array}}));
    return tree;
}

// An ErrorExpr as the length of an array type, with the given span.
[[nodiscard]] std::string dump_with_error_expr(std::uint32_t begin, std::uint32_t end) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kArrayText});
    return nex_test::dump(error_expr_tree(fixture, begin, end),
                          fixture.map.text(fixture.id).value());
}

[[nodiscard]] std::vector<std::string> error_expr_problems(std::uint32_t begin, std::uint32_t end) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kArrayText});
    return problems_of(fixture, error_expr_tree(fixture, begin, end));
}

// The spans of the error nodes show in the dump. The error declaration of a file with a syntax
// error runs from the failed token to the end of the file, so a longer file has a longer span, and
// without the offsets the two are the same.
TEST(FieldSensitivity, ErrorNodesShowTheirSpan) {
    // An error node stands for one malformed token (validate_syntax checks it), and these texts
    // have none: each tree is built to break that rule, and the dump of its span is what is
    // compared.
    expect_verdict(error_type_problems(9, 11), false);
    expect_verdict(error_type_problems(9, 9), false);
    expect_verdict(error_expr_problems(14, 15), false);
    expect_verdict(error_expr_problems(14, 16), false);
    EXPECT_NE(dump_with_error_type(9, 11), dump_with_error_type(9, 9));
    EXPECT_NE(dump_with_error_expr(14, 15), dump_with_error_expr(14, 16));
    const std::string_view shorter = "import a\nfn f()";
    const std::string_view longer = "import a\nfn f() + 1";
    EXPECT_NE(dump_program(shorter), dump_program(longer));
    EXPECT_EQ(dump_program(shorter, kShape), dump_program(longer, kShape));
}

}  // namespace
