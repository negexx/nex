// The dump names every field of every node (slice 3, step 4b). Each row is a pair of programs that
// differ in exactly one field, or in the position of one child, and the two dumps must differ. The
// rows cover every field of every node that the parser makes. The error nodes, which the parser
// stops before making in a valid position, are built by hand in the last test.
#include "frontend/syntax.hpp"
#include "parse_fixture.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

// A span of the fixture's file.
[[nodiscard]] nex::Span span_in(nex::FileId file, std::uint32_t begin, std::uint32_t end) noexcept {
    return nex::Span{.file = file, .begin = begin, .end = end};
}

// The dump of a program. The program must parse without a diagnostic, or the row is not about the
// tree.
[[nodiscard]] std::string dump_of(std::string_view program) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{program});
    EXPECT_TRUE(parsed.result.diagnostics.empty()) << "a row program has a diagnostic: " << program;
    return nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value());
}

// The dump of a program that is expected to have a syntax error, such as the ErrorDecl rows.
[[nodiscard]] std::string dump_program(std::string_view program) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{program});
    return nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value());
}

struct Row {
    std::string_view field;
    std::string_view before;
    std::string_view after;
};

constexpr std::array kRows{
    // ImportDecl: pub, span, path (segments), tail (plain, alias, list), alias name, list items
    // (name, alias, order, count).
    Row{.field = "ImportDecl.pub", .before = "import a.b", .after = "pub import a.b"},
    Row{.field = "ImportDecl.span", .before = "import a", .after = " import a"},
    Row{.field = "ImportDecl.path segment name", .before = "import a.b", .after = "import a.c"},
    Row{.field = "ImportDecl.path segment count", .before = "import a", .after = "import a.a"},
    Row{.field = "ImportDecl.tail alias", .before = "import a", .after = "import a as b"},
    Row{.field = "ImportDecl.tail list", .before = "import m", .after = "import m.{m}"},
    Row{.field = "ImportAlias.name", .before = "import a as b", .after = "import a as c"},
    Row{.field = "ImportList item name", .before = "import m.{x}", .after = "import m.{y}"},
    Row{.field = "ImportList item alias", .before = "import m.{x}", .after = "import m.{x as x}"},
    Row{.field = "ImportList item alias name",
        .before = "import m.{x as y}",
        .after = "import m.{x as z}"},
    Row{.field = "ImportList item order", .before = "import m.{x, y}", .after = "import m.{y, x}"},
    Row{.field = "ImportList item count", .before = "import m.{x, y}", .after = "import m.{x}"},
    // TypeAlias: pub, span, name, type.
    Row{.field = "TypeAlias.pub", .before = "type T = u8", .after = "pub type T = u8"},
    Row{.field = "TypeAlias.name", .before = "type T = u8", .after = "type U = u8"},
    Row{.field = "TypeAlias.type", .before = "type T = u8", .after = "type T = u16"},
    // NamedType: span, path, type arguments (count, order, presence).
    Row{.field = "NamedType.path", .before = "type T = a.b", .after = "type T = a.c"},
    Row{.field = "NamedType.path count", .before = "type T = a.b", .after = "type T = a"},
    Row{.field = "NamedType.type arguments",
        .before = "type T = Option",
        .after = "type T = Option<u8>"},
    Row{.field = "NamedType.type argument count",
        .before = "type T = Option<u8>",
        .after = "type T = Option<u8, u8>"},
    Row{.field = "NamedType.type argument order",
        .before = "type T = Option<a, b>",
        .after = "type T = Option<b, a>"},
    // ArrayType: span, element, length. Literal: span, kind, spelling. PathExpr: span, path.
    Row{.field = "ArrayType.element", .before = "type T = [u8; 4]", .after = "type T = [u16; 4]"},
    Row{.field = "ArrayType.length", .before = "type T = [u8; 4]", .after = "type T = [u8; n]"},
    Row{.field = "Literal.spelling", .before = "type T = [u8; 4]", .after = "type T = [u8; 5]"},
    Row{.field = "Literal.kind", .before = "type T = [u8; true]", .after = "type T = [u8; false]"},
    Row{.field = "PathExpr.path", .before = "type T = [u8; n.m]", .after = "type T = [u8; n.k]"},
};

TEST(FieldSensitivity, EveryFieldOfAParsedNodeChangesTheDump) {
    for (const Row& row : kRows) {
        EXPECT_NE(dump_of(row.before), dump_of(row.after)) << "field " << row.field;
    }
}

TEST(FieldSensitivity, TheSameProgramGivesTheSameDump) {
    for (const Row& row : kRows) {
        EXPECT_EQ(dump_of(row.after), dump_of(row.after)) << "field " << row.field;
    }
}

// The error nodes, built by hand: a valid parse does not make them in a position that a row can
// reach. An ErrorType is the type of an alias, and an ErrorExpr is the length of an array type. The
// dump shows their kind and their span.
[[nodiscard]] std::string dump_with_error_type(std::uint32_t begin, std::uint32_t end) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type =
        tree.add(nex::TypeNode{.span = span_in(fixture.id, begin, end), .data = nex::ErrorType{}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = type}}));
    return nex_test::dump(tree, fixture.map.text(fixture.id).value());
}

[[nodiscard]] std::string dump_with_error_expr(std::uint32_t begin, std::uint32_t end) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = [u8; 4]");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 10, 12)};
    const nex::TypeId element = tree.add(nex::TypeNode{
        .span = span_in(fixture.id, 10, 12),
        .data =
            nex::NamedType{.path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                           .type_args = {}}});
    const nex::ExprId length =
        tree.add(nex::ExprNode{.span = span_in(fixture.id, begin, end), .data = nex::ErrorExpr{}});
    const nex::TypeId array =
        tree.add(nex::TypeNode{.span = span_in(fixture.id, 9, 16),
                               .data = nex::ArrayType{.element = element, .length = length}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 16),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = array}}));
    return nex_test::dump(tree, fixture.map.text(fixture.id).value());
}

TEST(FieldSensitivity, ErrorNodesShowTheirSpan) {
    EXPECT_NE(dump_with_error_type(9, 11), dump_with_error_type(9, 9));
    EXPECT_NE(dump_with_error_expr(14, 15), dump_with_error_expr(14, 16));
    // The ErrorDecl of a file with a syntax error: the span runs from the first token of the failed
    // item to the last token of the file, so a longer file gives a longer span.
    EXPECT_NE(dump_program("import a\nfn f()"), dump_program("import a\nfn f() + 1"));
}

}  // namespace
