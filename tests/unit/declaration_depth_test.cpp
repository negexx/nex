// The depth limit and the long inputs of the declarations (slice 3, step 8c).
//
// A struct, an enum, an interface, an impl and an attribute are no level of the depth limit: none
// of their parsing functions calls itself or is called from an expression, a type or a block, so a
// declaration adds nothing to the counter. What they hold does: the type of a field, the default of
// a field, the payload types of an enum case, the types of a signature, the body of a method. The
// first test group checks that the limit is the same inside a declaration as outside: the 256th
// level fits, the 257th reports one NX0104 at the token that opens it and stops the parse, and a
// chain of 100,000 levels is one error and no crash.
//
// The second group is the long inputs: 10,000 fields, cases, methods, signatures, attributes and
// structs, each in one file that parse_checked parses twice and validates, as the statement scale
// tests do. No dump of such a tree is printed: the check compares the digests.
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
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace {

using nex_test::parse_checked;
using nex_test::Parsed;

constexpr std::size_t kLimit = nex::kMaxDepth;

// A program being built, with the offset of the token that opens the 257th level (no value when no
// level is that deep). A level opens at the next token: call level before the token is written.
struct Program {
    std::string source;
    std::size_t levels = 0;
    std::optional<std::size_t> level_257 = std::nullopt;
};

void level(Program& program) {
    ++program.levels;
    if (program.levels == kLimit + 1) {
        program.level_257 = program.source.size();
    }
}

// A type of the given depth, the leaf included: arrays of arrays of u8. Each type is a level, which
// opens where its "[" is written, and the leaf's where u8 is.
void add_type(Program& program, std::size_t depth) {
    for (std::size_t index = 1; index < depth; ++index) {
        level(program);
        program.source += '[';
    }
    level(program);
    program.source += "u8";
    for (std::size_t index = 1; index < depth; ++index) {
        program.source += "; 1]";
    }
}

// An expression of the given number of levels: a parenthesis around a parenthesis, around a 1.
void add_parens(Program& program, std::size_t levels) {
    level(program);
    for (std::size_t index = 1; index < levels; ++index) {
        program.source += '(';
        level(program);
    }
    program.source += '1';
    program.source.append(levels - 1, ')');
}

// A body of the given number of blocks, the outer one first, each a level.
void add_blocks(Program& program, std::size_t blocks) {
    for (std::size_t index = 0; index < blocks; ++index) {
        level(program);
        program.source += "{ ";
    }
    for (std::size_t index = 0; index < blocks; ++index) {
        program.source += "} ";
    }
}

// The kinds of declaration a program may be, and what a row builds from a depth.
struct Shape {
    std::string_view name;
    std::string_view head;
    std::string_view tail;
    void (*add)(Program&, std::size_t);
    // True when the level that is too deep is in the body of a method: the statement that holds it
    // is the error node, and the declaration stays. Otherwise the declaration is one error node.
    bool in_body = false;
};

[[nodiscard]] Program build(const Shape& shape, std::size_t depth) {
    Program program{.source = std::string{shape.head}, .levels = 0, .level_257 = std::nullopt};
    shape.add(program, depth);
    program.source += shape.tail;
    return program;
}

constexpr std::array kShapes{
    Shape{.name = "the type of a field", .head = "struct S { a: ", .tail = " }\n", .add = add_type},
    Shape{.name = "the default of a field",
          .head = "struct S { a: u8 = ",
          .tail = " }\n",
          .add = add_parens},
    Shape{.name = "the body of a method of a struct",
          .head = "struct S { fn f() ",
          .tail = "}\n",
          .add = add_blocks,
          .in_body = true},
    Shape{.name = "the payload of an enum case",
          .head = "enum E { a(",
          .tail = ") }\n",
          .add = add_type},
    Shape{.name = "the result of a method signature",
          .head = "interface I { fn f() -> ",
          .tail = " }\n",
          .add = add_type},
    Shape{.name = "the type of an impl", .head = "impl I for ", .tail = " { }\n", .add = add_type},
    Shape{.name = "the body of a method of an impl",
          .head = "impl I for S { fn f() ",
          .tail = "}\n",
          .add = add_blocks,
          .in_body = true},
};

// The one item of a program that parses with no diagnostic is the declaration of a kind.
void expect_fits(const Parsed& parsed) {
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
}

// The one diagnostic of a program that is too deep: NX0104 at the offset of its 257th level, on
// line 1.
void expect_nesting_diagnostic(const Parsed& parsed, const nex::Diagnostic& diagnostic,
                               std::size_t offset) {
    EXPECT_EQ(diagnostic.code, nex::kNestingTooDeep);
    const nex::Span span = std::get<nex::Span>(diagnostic.primary);
    EXPECT_EQ(span.begin, offset);
    EXPECT_EQ(parsed.fixture.map.locate(parsed.fixture.id, span.begin).value().line, 1U);
}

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

// One item, with one error region: an error statement in the body of a method that the declaration
// keeps, or the declaration itself as an error declaration.
void expect_one_error_region(const Parsed& parsed, bool in_body) {
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
    EXPECT_EQ(count_error_decls(parsed.result.tree), in_body ? 0U : 1U);
    EXPECT_EQ(count_error_stmts(parsed.result.tree), in_body ? 1U : 0U);
}

void expect_stops_at(const Parsed& parsed, std::size_t offset, bool in_body) {
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    expect_nesting_diagnostic(parsed, parsed.result.diagnostics.front(), offset);
    expect_one_error_region(parsed, in_body);
}

// A declaration is no level: the first level inside it is the first of the limit, so 255 and 256
// levels fit and 257 do not, in every place that a declaration holds a type, an expression or a
// block.
TEST(DeclarationDepth, EveryPlaceAcceptsTheLimitAndRejectsOneMore) {
    for (const Shape& shape : kShapes) {
        SCOPED_TRACE(std::string{shape.name});
        expect_fits(parse_checked(build(shape, kLimit - 1).source));
        expect_fits(parse_checked(build(shape, kLimit).source));
        const Program deep = build(shape, kLimit + 1);
        ASSERT_TRUE(deep.level_257.has_value());
        expect_stops_at(parse_checked(deep.source), *deep.level_257, shape.in_body);
    }
}

// The same chain of 100,000 levels in each of the seven places of kShapes. Each is one nesting
// error at the 257th level, and no crash.
TEST(DeclarationDepth, AChainOf100000LevelsIsOneNestingErrorAndNoCrash) {
    for (const Shape& shape : kShapes) {
        SCOPED_TRACE(std::string{shape.name});
        const Program deep = build(shape, 100000);
        ASSERT_TRUE(deep.level_257.has_value());
        expect_stops_at(parse_checked(deep.source), *deep.level_257, shape.in_body);
    }
}

// The levels of a declaration do not add up across declarations: each item starts at level 0, so a
// file of structs that are 256 levels deep each parses.
TEST(DeclarationDepth, SiblingDeclarationsMayBeAsDeep) {
    const std::string deep = build(kShapes[0], kLimit).source;
    const Parsed parsed = parse_checked(deep + deep + deep);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 3U);
}

// The levels of the members of one struct are counted apart: a field whose type is 256 levels deep
// and a method whose body is 256 blocks deep, in one struct, parse.
TEST(DeclarationDepth, TheMembersOfOneStructEachHaveTheirOwnCount) {
    Program type;
    add_type(type, kLimit);
    Program body;
    add_blocks(body, kLimit);
    const Parsed parsed =
        parse_checked("struct S { a: " + type.source + ", fn f() " + body.source + "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
}

// ----- Long inputs -----

constexpr std::size_t kMany = 10000;

[[nodiscard]] std::string repeated(std::size_t count,
                                   const std::function<std::string(std::size_t)>& line_for) {
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += line_for(index);
    }
    return text;
}

TEST(DeclarationScale, AStructOfTenThousandFieldsParses) {
    const Parsed parsed = parse_checked(
        "struct S {\n" +
        repeated(kMany, [](std::size_t i) { return std::format("    a{}: u8 = {},\n", i, i); }) +
        "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(parsed.result.tree.member_count(), kMany);
}

TEST(DeclarationScale, AnEnumOfTenThousandCasesWithPayloadsParses) {
    const Parsed parsed = parse_checked(
        "enum E {\n" +
        repeated(kMany, [](std::size_t i) { return std::format("    c{}(u8, u16),\n", i); }) +
        "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(parsed.result.tree.enum_count(), 1U);
    EXPECT_EQ(parsed.result.tree.type_count(), 2 * kMany);
}

TEST(DeclarationScale, AnImplOfTenThousandMethodsParses) {
    const Parsed parsed = parse_checked(
        "impl I for S {\n" +
        repeated(kMany, [](std::size_t i) { return std::format("    fn m{}() {{ }}\n", i); }) +
        "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(parsed.result.tree.member_count(), kMany);
    EXPECT_EQ(parsed.result.tree.fn_count(), kMany);
}

TEST(DeclarationScale, AnInterfaceOfTenThousandSignaturesParses) {
    const Parsed parsed = parse_checked(
        "interface I {\n" +
        repeated(kMany, [](std::size_t i) { return std::format("    fn m{}() -> u8\n", i); }) +
        "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(parsed.result.tree.sig_count(), kMany);
}

TEST(DeclarationScale, AnItemOfTenThousandAttributesParses) {
    const Parsed parsed = parse_checked(
        repeated(kMany, [](std::size_t i) { return std::format("@a{}(1, \"s\", x.y)\n", i); }) +
        "struct S { }\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    const auto* wrapper = std::get_if<nex::AttributedDecl>(
        &parsed.result.tree.decl(parsed.result.tree.items()[0]).data);
    ASSERT_NE(wrapper, nullptr);
    EXPECT_EQ(parsed.result.tree.list(wrapper->attributes).size(), kMany);
}

TEST(DeclarationScale, AStructOfTenThousandAttributedFieldsParses) {
    const Parsed parsed = parse_checked(
        "struct S {\n" +
        repeated(kMany, [](std::size_t i) { return std::format("    @a{}(1) x{}: u8,\n", i, i); }) +
        "}\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), 1U);
    EXPECT_EQ(parsed.result.tree.member_count(), kMany);
}

TEST(DeclarationScale, AnAttributeOfTenThousandArgumentsParses) {
    const Parsed parsed = parse_checked(
        "@a(" + repeated(kMany, [](std::size_t i) { return std::format("{}, ", i); }) +
        ")\nstruct S { }\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    ASSERT_EQ(parsed.result.tree.items().size(), 1U);
    const auto* wrapper = std::get_if<nex::AttributedDecl>(
        &parsed.result.tree.decl(parsed.result.tree.items()[0]).data);
    ASSERT_NE(wrapper, nullptr);
    const auto attributes = parsed.result.tree.list(wrapper->attributes);
    ASSERT_EQ(attributes.size(), 1U);
    EXPECT_EQ(parsed.result.tree.list(attributes[0].args).size(), kMany);
}

TEST(DeclarationScale, AFileOfTenThousandStructsParses) {
    const Parsed parsed = parse_checked(repeated(
        kMany, [](std::size_t i) { return std::format("struct S{} {{ a: u8, b: u16 }}\n", i); }));
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(parsed.result.tree.items().size(), kMany);
    EXPECT_EQ(parsed.result.tree.struct_count(), kMany);
}

}  // namespace
