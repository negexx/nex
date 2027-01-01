// The test support of the syntax tree (slice 3, step 4b): the dump, the validators, the digest and
// the command nex_syntax_dump. Each validator rule is shown twice: a planted fault (a tree built
// by hand with the public add functions) that the rule must report, and a control that it must
// accept. The stress shapes (a 255-level nesting, a file of 10,000 items) run through the iterative
// validator and digest only, never the indented dump.
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using nex_test::range_in;

// ----- Helpers -----

[[nodiscard]] nex::Span span_in(nex::FileId file, std::uint32_t begin, std::uint32_t end) noexcept {
    return nex::Span{.file = file, .begin = begin, .end = end};
}

// The spans of one alias of the form `type T = u8`, which add_alias builds.
struct AliasSpans {
    nex::LocalSpan alias;
    nex::LocalSpan name;
    nex::LocalSpan type;
    nex::Span segment;
};

// The alias of "type T = u8": offsets 0 to 11, with T at 5 and u8 at 9.
[[nodiscard]] AliasSpans standard_alias(nex::FileId file) noexcept {
    return AliasSpans{.alias = range_in(0, 11),
                      .name = range_in(5, 6),
                      .type = range_in(9, 11),
                      .segment = span_in(file, 9, 11)};
}

// Adds the NamedType u8 with the span, its path being one segment of the same span.
[[nodiscard]] nex::TypeId add_u8(nex::SyntaxTree& tree, nex::LocalSpan span, nex::Span segment) {
    const std::vector<nex::Span> segments{segment};
    return tree.add(nex::TypeNode{
        .span = span,
        .data =
            nex::NamedType{.path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                           .type_args = {}}});
}

// Adds a TypeAlias of u8 with the spans, and returns its ID. Each call adds its own nodes.
[[nodiscard]] nex::DeclId add_alias(nex::SyntaxTree& tree, const AliasSpans& spans) {
    const nex::TypeId type = add_u8(tree, spans.type, spans.segment);
    return tree.add(
        nex::DeclNode{.span = spans.alias,
                      .data = nex::TypeAlias{.pub = false, .name = spans.name, .type = type}});
}

// The tokens of a fixture, and the messages of validate_syntax for a tree of it.
[[nodiscard]] std::vector<std::string> messages_of(const nex_test::Fixture& fixture,
                                                   const nex::SyntaxTree& tree) {
    const std::string_view text = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    return nex_test::validate_syntax(tree, text, tokens, fixture.id);
}

// The messages of validate_diagnostics for a list of diagnostics of a fixture.
[[nodiscard]] std::vector<std::string>
diagnostic_messages_of(const nex_test::Fixture& fixture,
                       std::span<const nex::Diagnostic> diagnostics) {
    const std::string_view text = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    return nex_test::validate_diagnostics(text, tokens, diagnostics);
}

// True when one message contains the part.
[[nodiscard]] bool reported(std::span<const std::string> messages, std::string_view part) {
    return std::ranges::any_of(messages,
                               [part](std::string_view message) { return message.contains(part); });
}

// Every message, one per line, for a failure.
[[nodiscard]] std::string listing(std::span<const std::string> messages) {
    std::string out;
    for (const std::string& message : messages) {
        out += message;
        out += '\n';
    }
    return out;
}

// The tree of a file that holds one alias, built by hand, of the text "type T = u8".
[[nodiscard]] nex::SyntaxTree alias_tree(const nex_test::Fixture& fixture,
                                         const AliasSpans& spans) {
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_alias(tree, spans));
    return tree;
}

// `type T = ` followed by depth nested arrays of u8, each `[` closed by `; 1]`.
[[nodiscard]] std::string nested_array_type(std::size_t depth) {
    std::string text = "type T = " + std::string(depth, '[') + "u8";
    for (std::size_t level = 0; level < depth; ++level) {
        text += "; 1]";
    }
    return text;
}

// The number of lines of a text: one per line break.
[[nodiscard]] std::size_t lines_of(std::string_view text) {
    return static_cast<std::size_t>(std::ranges::count(text, '\n'));
}

// The digest of the tree that a text parses to, and its parse.
[[nodiscard]] std::uint64_t digest_of(std::string text) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::move(text));
    return nex_test::digest(parsed.result.tree);
}

// ----- The dump -----

// The dump of a small file, line by line. Every number is an offset in "type T = Option<a.b, [u8;
// 4]>" (the file ends with a line break that makes no token). The arena indices are in parse
// order: children are created before their parents, so a.b is type #0 and the array is type #2.
constexpr std::string_view kGolden =
    R"(tree file=0:1 items=1 decls=1 stmts=0 exprs=1 types=4 patterns=0
decl #0 TypeAlias 0..29 pub=false name=T@5..6
  type #3 NamedType 9..29 path=[Option@9..15] args=2
    type #0 NamedType 16..19 path=[a@16..17,b@18..19] args=0
    type #2 ArrayType 21..28
      type #1 NamedType 22..24 path=[u8@22..24] args=0
      expr #0 Literal 26..27 kind=integer spelling="4"
)";

TEST(SyntaxSupport, DumpOfASmallFileIsItsGoldenText) {
    const nex_test::Parsed parsed = nex_test::parse_checked("type T = Option<a.b, [u8; 4]>\n");
    EXPECT_EQ(
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value()),
        kGolden);
}

TEST(SyntaxSupport, DumpOfAnErrorFileShowsTheImportAndTheErrorDeclaration) {
    const nex_test::Parsed parsed = nex_test::parse_checked("import a\nfn f()");
    EXPECT_EQ(
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value()),
        "tree file=0:1 items=2 decls=2 stmts=0 exprs=0 types=0 patterns=0\n"
        "decl #0 ImportDecl 0..8 pub=false path=[a@7..8] tail=plain\n"
        "decl #1 ErrorDecl 9..15\n");
}

// The indentation is quadratic in the depth, so the dump is tested on ordinary shapes only: a
// nesting of a few dozen levels and a thousand siblings. Each node is one line.
TEST(SyntaxSupport, DumpOfOrdinaryShapesHasOneLinePerNode) {
    const nex_test::Parsed nested = nex_test::parse_checked(nested_array_type(30));
    const nex::SyntaxTree& tree = nested.result.tree;
    const std::string text =
        nex_test::dump(tree, nested.fixture.map.text(nested.fixture.id).value());
    EXPECT_EQ(lines_of(text),
              std::size_t{1} + tree.decl_count() + tree.type_count() + tree.expr_count());

    std::string wide;
    for (int line = 0; line < 1000; ++line) {
        wide += "import a\n";
    }
    const nex_test::Parsed siblings = nex_test::parse_checked(wide);
    const std::string listed = nex_test::dump(
        siblings.result.tree, siblings.fixture.map.text(siblings.fixture.id).value());
    EXPECT_EQ(lines_of(listed), std::size_t{1001});
}

TEST(SyntaxSupport, DumpOfDiagnosticsShowsCodeSeverityAndSpan) {
    const nex_test::Parsed parsed = nex_test::parse_checked("let $");
    const std::string text = nex_test::dump_diagnostics(
        parsed.result.diagnostics, parsed.fixture.map.text(parsed.fixture.id).value());
    EXPECT_TRUE(text.starts_with("NX0102 error 0..3")) << text;
    EXPECT_TRUE(text.contains("NX0101 error 4..5")) << text;
}

// ----- The validator: every parse is valid -----

TEST(SyntaxSupport, EveryParseOfTheProgramsBelowIsValid) {
    const std::vector<std::string> programs{
        "",
        "import a.b",
        "pub import version.{version}\npub import decoder",
        "type T = Option<u8>= 1",
        "type T = $",
        R"(type T = "\q")",
        "type T = u8 // x\xFF\n",
        "pub let x\n",
        "import a as\nimport b\n",
        "type T = [u8; ]",
        "type A = 1\nfn g()",
    };
    for (const std::string& program : programs) {
        const nex_test::Parsed parsed = nex_test::parse_checked(program);
        EXPECT_TRUE(messages_of(parsed.fixture, parsed.result.tree).empty()) << "for " << program;
    }
}

TEST(SyntaxSupport, AHandBuiltTreeOfAValidAliasIsValid) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::vector<std::string> messages =
        messages_of(fixture, alias_tree(fixture, standard_alias(fixture.id)));
    EXPECT_TRUE(messages.empty()) << listing(messages);
}

// ----- The validator: the planted faults -----

TEST(SyntaxSupport, PlantedBadSpanPastTheEndOfTheFileIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(0, 20);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "TypeAlias #0 at offset 20: its end is past the end of the file"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedOverlapBetweenSiblingsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_alias(tree, standard_alias(fixture.id)));
    tree.add_item(add_alias(tree, AliasSpans{.alias = range_in(5, 11),
                                             .name = range_in(5, 6),
                                             .type = range_in(9, 11),
                                             .segment = span_in(fixture.id, 9, 11)}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages,
                         "TypeAlias #1 at offset 5: starts before the previous sibling ends at 11"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedChildOutsideItsParentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(0, 8);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "NamedType #0 at offset 9: lies outside its parent TypeAlias #0"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedNonBoundarySpanIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(0, 10);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 10: its end is inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedUnreachableNodeIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree = alias_tree(fixture, standard_alias(fixture.id));
    static_cast<void>(add_u8(tree, range_in(9, 11), span_in(fixture.id, 9, 11)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #1 at offset 9: is not reachable from items()"))
        << listing(messages);
    EXPECT_TRUE(reported(messages, "type count mismatch: 2 in the tree, 1 reached from items()"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedNodeReachableTwiceIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId shared = add_u8(tree, range_in(9, 11), span_in(fixture.id, 9, 11));
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 11),
        .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = shared}}));
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(5, 11),
        .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = shared}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: is reachable twice"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedOrphanListIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree = alias_tree(fixture, standard_alias(fixture.id));
    const std::vector<nex::Span> orphan{span_in(fixture.id, 5, 6)};
    static_cast<void>(tree.add_list<nex::SegmentKind>(orphan));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "path segment at offset 5: is named by no node"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedDeclarationCountMismatchIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree = alias_tree(fixture, standard_alias(fixture.id));
    static_cast<void>(tree.add(nex::DeclNode{.span = range_in(0, 11), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "declaration count mismatch: 2 in the tree, 1 reached from items()"))
        << listing(messages);
    EXPECT_TRUE(reported(messages, "ErrorDecl #1 at offset 0: is not reachable from items()"))
        << listing(messages);
}

// ----- The validator: the rules of the split >= and of the error nodes -----

TEST(SyntaxSupport, AnEndInsideAnEqualEqualOrLessEqualOrFatArrowIsReported) {
    for (const std::string_view text :
         {"type T = u8 == 1", "type T = u8 <= 1", "type T = u8 => 1"}) {
        const nex_test::Fixture fixture = nex_test::make_fixture(std::string{text});
        AliasSpans spans = standard_alias(fixture.id);
        spans.alias = range_in(0, 13);
        const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
        EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 13: its end is inside a token"))
            << "for " << text << "\n"
            << listing(messages);
    }
}

TEST(SyntaxSupport, AnEndOneByteIntoAGreaterEqualThatNoTypeArgumentListClosesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 >= 1");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(0, 13);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "TypeAlias #0 at offset 13: its end is one byte into a >=, and no type"))
        << listing(messages);
}

TEST(SyntaxSupport, ABeginOneByteIntoAGreaterEqualIsReportedForANodeThatIsNotAnError) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 >= 1");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(0, 14);
    spans.type = range_in(13, 14);
    spans.segment = span_in(fixture.id, 13, 14);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(
        messages,
        "NamedType #0 at offset 13: its begin is one byte into a >=, and only an error node"))
        << listing(messages);
}

// The split = begins no error node unless a type with type arguments ends at the same offset. Here
// no type ends there: the > of `>=` closes nothing.
TEST(SyntaxSupport, AnErrorNodeBeginningOneByteIntoAGreaterEqualIsReportedWithoutATypeEndingThere) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 >= 1");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(13, 16), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages,
                         "ErrorDecl #0 at offset 13: its begin is one byte into a >=, and no type "
                         "with type arguments ends there"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorNodeBeginningInsideAnEqualEqualIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 == 1");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(13, 16), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ErrorDecl #0 at offset 13: its begin is inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorNodeCoveringNoBytesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(11, 11), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ErrorDecl #0 at offset 11: covers no bytes"))
        << listing(messages);
}

// The parser makes both: the alias ends one byte into the split >=, the error begins at the =
// that the split leaves, and the type argument list is the thing that closes there.
TEST(SyntaxSupport, TheSplitGreaterEqualIsValidAsTheEndOfTheTypeAndTheBeginOfTheError) {
    const nex_test::Parsed parsed = nex_test::parse_checked("type T = Option<u8>= 1");
    const std::vector<std::string> messages = messages_of(parsed.fixture, parsed.result.tree);
    EXPECT_TRUE(messages.empty()) << listing(messages);
    ASSERT_EQ(parsed.result.tree.items().size(), 2U);
    EXPECT_EQ(parsed.result.tree.decl(parsed.result.tree.items()[1]).span.begin, 19U);
}

// ----- The validator: lists, IDs and the walk -----

TEST(SyntaxSupport, AListBeyondItsPoolIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = tree.add(
        nex::TypeNode{.span = range_in(9, 11),
                      .data = nex::NamedType{
                          .path = nex::Path{.segments = nex::SegmentListId{.first = 0, .count = 5}},
                          .type_args = {}}});
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: names a list beyond the storage"))
        << listing(messages);
}

TEST(SyntaxSupport, AChildIdNamingNoNodeIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(0, 11),
                                         .data = nex::TypeAlias{.pub = false,
                                                                .name = range_in(5, 6),
                                                                .type = nex::TypeId{.index = 7}}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 0: names no type node #7"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemNamingNoDeclarationIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(nex::DeclId{.index = 3});
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "item 0 names no declaration node")) << listing(messages);
}

// A node holds no file: its spans are built with the tree's. The one way a span can name another
// file is a tree made for another file than the source it is checked against, in the index or in
// the revision.
TEST(SyntaxSupport, ATreeMadeForAnotherFileThanTheSourceIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::array<nex::FileId, 2> others{
        nex::FileId{.index = 9, .revision = fixture.id.revision},
        nex::FileId{.index = fixture.id.index, .revision = fixture.id.revision + 1}};
    for (const nex::FileId other : others) {
        nex::SyntaxTree tree{other};
        tree.add_item(add_alias(tree, standard_alias(other)));
        const std::vector<std::string> messages = messages_of(fixture, tree);
        EXPECT_TRUE(reported(messages, "is another file than the source's")) << listing(messages);
    }
    EXPECT_TRUE(messages_of(fixture, alias_tree(fixture, standard_alias(fixture.id))).empty());
}

// ----- The validator: diagnostics -----

[[nodiscard]] nex::Diagnostic diagnostic_at(nex::Span span, std::string message) {
    return nex::Diagnostic{.code = nex::codes::kMalformedToken,
                           .severity = nex::Severity::error,
                           .message = std::move(message),
                           .primary = span,
                           .related = {},
                           .help = std::nullopt};
}

TEST(SyntaxSupport, DiagnosticsOfTheParsesAreValid) {
    for (const std::string_view program :
         {"type T = $", R"(type T = "\q")", "type T = Option<u8>= 1", "type T = u8 // x\xFF\n"}) {
        const nex_test::Parsed parsed = nex_test::parse_checked(std::string{program});
        const std::vector<std::string> messages =
            diagnostic_messages_of(parsed.fixture, parsed.result.diagnostics);
        EXPECT_TRUE(messages.empty()) << "for " << program << "\n" << listing(messages);
    }
}

TEST(SyntaxSupport, APlantedDiagnosticInsideAnIdentifierIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::vector<nex::Diagnostic> planted{
        diagnostic_at(span_in(fixture.id, 10, 11), "planted")};
    const std::vector<std::string> messages = diagnostic_messages_of(fixture, planted);
    EXPECT_TRUE(reported(messages, "NX0101 at offset 10: begins inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, APlantedDiagnosticInsideAnEqualEqualIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 == 1");
    const std::vector<nex::Diagnostic> planted{
        diagnostic_at(span_in(fixture.id, 13, 14), "planted")};
    const std::vector<std::string> messages = diagnostic_messages_of(fixture, planted);
    EXPECT_TRUE(reported(messages, "NX0101 at offset 13: begins inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, APlantedDiagnosticPastTheEndIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::vector<nex::Diagnostic> planted{
        diagnostic_at(span_in(fixture.id, 9, 99), "planted")};
    const std::vector<std::string> messages = diagnostic_messages_of(fixture, planted);
    EXPECT_TRUE(reported(messages, "NX0101 at offset 99: ends past the end of the text"))
        << listing(messages);
}

TEST(SyntaxSupport, AnInvalidUtf8DiagnosticIsOneNonAsciiByteWhereverItLies) {
    // The lexer reports an ill-formed byte inside a comment, which is no token.
    const std::string text = "type T = u8 // x\xFF\n";
    const nex_test::Fixture fixture = nex_test::make_fixture(text);
    const std::size_t at = text.find('\xFF');
    const auto utf8 = [&fixture](std::uint32_t begin, std::uint32_t end) {
        return diagnostic_at(span_in(fixture.id, begin, end), "invalid UTF-8 byte sequence");
    };
    const auto wide = static_cast<std::uint32_t>(at);
    EXPECT_TRUE(diagnostic_messages_of(fixture, std::vector{utf8(wide, wide + 1)}).empty());
    const std::vector<std::string> messages =
        diagnostic_messages_of(fixture, std::vector{utf8(wide, wide + 2)});
    EXPECT_TRUE(reported(messages, "the invalid UTF-8 diagnostic must cover one non-ASCII byte"))
        << listing(messages);
}

TEST(SyntaxSupport, AReversedUtf8DiagnosticPastTheTextIsReportedNotRead) {
    const std::string text = "type T = u8 // x\xFF\n";
    const nex_test::Fixture fixture = nex_test::make_fixture(text);
    const std::vector<nex::Diagnostic> reversed{
        diagnostic_at(span_in(fixture.id, 50, 9), "invalid UTF-8 byte sequence")};
    const std::vector<std::string> messages = diagnostic_messages_of(fixture, reversed);
    EXPECT_TRUE(reported(messages, "NX0101 at offset 50: begins after it ends"))
        << listing(messages);
}

// ----- Digest and stress shapes -----

TEST(SyntaxSupport, TheDigestOfAParseIsStableAndSeesAField) {
    EXPECT_EQ(digest_of("type T = u8"), digest_of("type T = u8"));
    EXPECT_NE(digest_of("type T = u8"), digest_of("type T = u16"));
    EXPECT_NE(digest_of("type T = u8"), digest_of("pub type T = u8"));
}

TEST(SyntaxSupport, TheDiagnosticsDigestSeesTheMessage) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::vector<nex::Diagnostic> one{diagnostic_at(span_in(fixture.id, 0, 4), "one")};
    const std::vector<nex::Diagnostic> other{diagnostic_at(span_in(fixture.id, 0, 4), "other")};
    EXPECT_EQ(nex_test::diagnostics_digest(one), nex_test::diagnostics_digest(one));
    EXPECT_NE(nex_test::diagnostics_digest(one), nex_test::diagnostics_digest(other));
}

// 255 arrays of u8 is 256 levels of nesting with the base type, the most that parses (257 is
// NX0104). The validator and the digest walk it with an explicit stack.
TEST(SyntaxSupport, A255LevelNestingValidatesAndDigestsWithoutRecursion) {
    const std::string text = nested_array_type(255);
    const nex_test::Fixture fixture = nex_test::make_fixture(text);
    const nex::ParseResult result = nex::parse(fixture.map, fixture.id).value();
    ASSERT_TRUE(result.diagnostics.empty());
    ASSERT_EQ(result.tree.type_count(), 256U);
    const std::vector<std::string> messages = messages_of(fixture, result.tree);
    EXPECT_TRUE(messages.empty()) << listing(messages);
    EXPECT_EQ(nex_test::digest(result.tree), nex_test::digest(result.tree));
}

// A file of 10,000 items: the validator and the digest complete on it. No time is asserted.
TEST(SyntaxSupport, AWideFileOf10000ItemsValidatesAndDigests) {
    std::string text;
    for (int line = 0; line < 10000; ++line) {
        text += "import a\n";
    }
    const nex_test::Fixture fixture = nex_test::make_fixture(text);
    const nex::ParseResult result = nex::parse(fixture.map, fixture.id).value();
    ASSERT_EQ(result.tree.items().size(), 10000U);
    const std::vector<std::string> messages = messages_of(fixture, result.tree);
    EXPECT_TRUE(messages.empty()) << listing(messages).substr(0, 2000);
    static_cast<void>(nex_test::digest(result.tree));
}

// ----- nex_syntax_dump -----

// A file that a test writes under the gtest temporary directory, named after the test, and removes
// when the test ends, however it ends.
class ScratchFile {
public:
    ScratchFile()
        : path_{std::filesystem::path{testing::TempDir()} /
                (std::string{testing::UnitTest::GetInstance()->current_test_info()->name()} +
                 ".nex")} {}

    ~ScratchFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    ScratchFile(const ScratchFile&) = delete;
    ScratchFile& operator=(const ScratchFile&) = delete;
    ScratchFile(ScratchFile&&) = delete;
    ScratchFile& operator=(ScratchFile&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

TEST(SyntaxSupport, DumpFileWritesTheDumpOfTheFileAndReturnsZero) {
    const ScratchFile file;
    {
        std::ofstream out{file.path(), std::ios::binary};
        out << "type T = u8";
    }
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(nex_test::dump_file(file.path(), out, err), 0);
    const nex_test::Parsed parsed = nex_test::parse_checked("type T = u8");
    EXPECT_EQ(out.str(), nex_test::dump(parsed.result.tree,
                                        parsed.fixture.map.text(parsed.fixture.id).value()));
    EXPECT_TRUE(err.str().empty());
}

TEST(SyntaxSupport, DumpFileReturnsOneAndNamesAMissingFile) {
    std::random_device random;
    const std::uint64_t token = (std::uint64_t{random()} << 32U) | random();
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() /
        std::format("nex_syntax_support_no_such_file_{:016x}.nex", token);
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(nex_test::dump_file(file, out, err), 1);
    EXPECT_TRUE(out.str().empty());
    EXPECT_TRUE(err.str().contains(file.filename().string())) << err.str();
}

// ----- Review: the edges of node spans (M1) -----

// An import of one segment: `import <name>`, the item at span and its name at name.
[[nodiscard]] nex::DeclId add_import(nex::SyntaxTree& tree, nex::LocalSpan span, nex::Span name) {
    const std::vector<nex::Span> segments{name};
    return tree.add(
        nex::DeclNode{.span = span,
                      .data = nex::ImportDecl{
                          .pub = false,
                          .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                          .tail = nex::ImportPlain{}}});
}

// The begin and end of a node are token edges: a node does not end on a line break or after the
// spaces or the comment that precede it.
TEST(SyntaxSupport, AnItemEndingAtALineBreakIsReported) {
    // "import a  \nimport b": the first item takes its trailing spaces and ends at the break.
    const nex_test::Fixture fixture = nex_test::make_fixture("import a  \nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(0, 10), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, range_in(11, 19), span_in(fixture.id, 18, 19)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 10: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemEndingWithTheLineBreakIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a\nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(0, 9), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, range_in(9, 17), span_in(fixture.id, 16, 17)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 9: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemEndingAtACommentsStartIsReported) {
    // The comment is inside the span: the item runs up to the line break after it.
    const nex_test::Fixture fixture = nex_test::make_fixture("import a // c\nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(0, 13), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, range_in(14, 22), span_in(fixture.id, 21, 22)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 13: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemBeginningAtACommentsEndIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a // c\nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(0, 8), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, range_in(13, 22), span_in(fixture.id, 21, 22)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "ImportDecl #1 at offset 13: its begin is not the begin of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemEndingAtTheNextTokensBeginIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a import b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(0, 9), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, range_in(9, 17), span_in(fixture.id, 16, 17)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 9: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemBeginningInsideACommentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("/* c */import a");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(3, 15), span_in(fixture.id, 14, 15)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "ImportDecl #0 at offset 3: its begin is not the begin of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnAliasNameSpanningMoreThanOneTokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.name = range_in(5, 11);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "name at offset 5: is not exactly one identifier token"))
        << listing(messages);
}

// ----- Review: the gaps of the first review -----

TEST(SyntaxSupport, ABeginAfterItsEndIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(9, 5);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 9: its begin is after its end"))
        << listing(messages);
}

TEST(SyntaxSupport, ABeginPastTheEndOfTheTextIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(20, 25);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "TypeAlias #0 at offset 20: its begin is past the end of the file"))
        << listing(messages);
}

TEST(SyntaxSupport, ANodeBeginningInsideATokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = range_in(2, 11);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 2: its begin is inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AListElementNamedByTwoNodesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = Option<u8, u8>");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> shared{span_in(fixture.id, 16, 18)};
    const nex::SegmentListId shared_list = tree.add_list<nex::SegmentKind>(shared);
    const nex::TypeId first = tree.add(nex::TypeNode{
        .span = range_in(16, 18),
        .data = nex::NamedType{.path = nex::Path{.segments = shared_list}, .type_args = {}}});
    const nex::TypeId second = tree.add(nex::TypeNode{
        .span = range_in(20, 22),
        .data = nex::NamedType{.path = nex::Path{.segments = shared_list}, .type_args = {}}});
    const std::vector<nex::TypeId> args{first, second};
    const std::vector<nex::Span> option_segment{span_in(fixture.id, 9, 15)};
    const nex::TypeId option = tree.add(nex::TypeNode{
        .span = range_in(9, 23),
        .data = nex::NamedType{
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(option_segment)},
            .type_args = tree.add_list<nex::TypeArgKind>(args)}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 23),
        .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = option}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "shares a list element with another node")) << listing(messages);
}

TEST(SyntaxSupport, AListBeyondItsStorageForTypeArgumentsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = tree.add(nex::TypeNode{
        .span = range_in(9, 11),
        .data = nex::NamedType{
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(
                                  std::vector<nex::Span>{span_in(fixture.id, 9, 11)})},
            .type_args = nex::TypeListId{.first = 5, .count = 1}}});
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: names a list beyond the storage"))
        << listing(messages);
}

TEST(SyntaxSupport, AListBeyondItsStorageForImportItemsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import m.{x}");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 7, 8)};
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 12),
        .data = nex::ImportDecl{
            .pub = false,
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
            .tail = nex::ImportList{.items = nex::ImportItemListId{.first = 5, .count = 1}}}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 0: names a list beyond the storage"))
        << listing(messages);
}

TEST(SyntaxSupport, AnOrphanTypeArgumentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = add_u8(tree, range_in(9, 11), span_in(fixture.id, 9, 11));
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    const std::vector<nex::TypeId> orphan{type};
    static_cast<void>(tree.add_list<nex::TypeArgKind>(orphan));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "type argument at offset 9: is named by no node"))
        << listing(messages);
}

TEST(SyntaxSupport, AnOrphanImportItemIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import m.{x}");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, range_in(0, 12), span_in(fixture.id, 7, 8)));
    const std::vector<nex::ImportItem> orphan{
        nex::ImportItem{.name = span_in(fixture.id, 10, 11), .alias = std::nullopt}};
    static_cast<void>(tree.add_list<nex::ImportItemKind>(orphan));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "import item at offset 10: is named by no node"))
        << listing(messages);
}

TEST(SyntaxSupport, AChildBeginningBeforeItsParentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = add_u8(tree, range_in(0, 11), span_in(fixture.id, 9, 11));
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(5, 11),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages,
                         "NamedType #0 at offset 0: lies outside its parent TypeAlias #0, "
                         "which spans 5..11"))
        << listing(messages);
}

TEST(SyntaxSupport, ASiblingOutOfOrderInsideANodeIsReported) {
    // Option<u8, u8> with the second argument's span before the first's.
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = Option<u8, u8>");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId late = add_u8(tree, range_in(20, 22), span_in(fixture.id, 20, 22));
    const nex::TypeId early = add_u8(tree, range_in(16, 18), span_in(fixture.id, 16, 18));
    const std::vector<nex::TypeId> args{late, early};
    const std::vector<nex::Span> option_segment{span_in(fixture.id, 9, 15)};
    const nex::TypeId option = tree.add(nex::TypeNode{
        .span = range_in(9, 23),
        .data = nex::NamedType{
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(option_segment)},
            .type_args = tree.add_list<nex::TypeArgKind>(args)}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 23),
        .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = option}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #1 at offset 16: starts before the previous sibling "
                                   "ends at 22"))
        << listing(messages);
}

TEST(SyntaxSupport, APathWithNoSegmentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = tree.add(
        nex::TypeNode{.span = range_in(9, 11),
                      .data = nex::NamedType{.path = nex::Path{.segments = nex::SegmentListId{}},
                                             .type_args = {}}});
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: has no path segment"))
        << listing(messages);
}

TEST(SyntaxSupport, AnImportListWithNoItemIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import m.{}");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 7, 8)};
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::ImportDecl{
                          .pub = false,
                          .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                          .tail = nex::ImportList{.items = nex::ImportItemListId{}}}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 0: has no import item"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorDeclThatIsNotTheLastItemIsValid) {
    // The parser goes on after an error, so an error declaration may be anywhere among the items.
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(0, 11), .data = nex::ErrorDecl{}}));
    tree.add_item(add_import(tree, range_in(12, 20), span_in(fixture.id, 19, 20)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_FALSE(reported(messages, "is not the last item")) << listing(messages);
    EXPECT_TRUE(messages.empty()) << listing(messages);
}

// ----- The validator: error nodes and recovery -----

// The messages of validate_recovery for a tree, diagnostics and stats of a fixture.
[[nodiscard]] std::vector<std::string>
recovery_messages_of(const nex_test::Fixture& fixture, const nex::SyntaxTree& tree,
                     std::span<const nex::Diagnostic> diagnostics, const nex::ParseStats& stats) {
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    return nex_test::validate_recovery(tree, tokens, diagnostics, stats);
}

[[nodiscard]] nex::Diagnostic syntax_diagnostic_at(nex::Span span) {
    return nex::Diagnostic{.code = nex::kUnexpectedToken,
                           .severity = nex::Severity::error,
                           .message = "planted",
                           .primary = span,
                           .related = {},
                           .help = std::nullopt};
}

// A tree of `type T = u8\nimport a` whose first item is an error declaration over the alias.
[[nodiscard]] nex::SyntaxTree error_then_import(const nex_test::Fixture& fixture) {
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(0, 11), .data = nex::ErrorDecl{}}));
    tree.add_item(add_import(tree, range_in(12, 20), span_in(fixture.id, 19, 20)));
    return tree;
}

TEST(SyntaxSupport, ARecoveryThatAddsUpIsValid) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    // The diagnostic is at the line break that ended the region, or inside the node.
    for (const std::uint32_t offset : {0U, 5U, 11U, 12U}) {
        const std::vector<nex::Diagnostic> planted{
            syntax_diagnostic_at(span_in(fixture.id, offset, offset + 1))};
        const std::vector<std::string> messages = recovery_messages_of(
            fixture, tree, planted, nex::ParseStats{.tokens_skipped = 4, .error_regions = 1});
        EXPECT_TRUE(messages.empty()) << offset << listing(messages);
    }
}

TEST(SyntaxSupport, ASkippedCountThatIsNotTheTokensOfTheErrorNodesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, {}, nex::ParseStats{.tokens_skipped = 3, .error_regions = 1});
    EXPECT_TRUE(
        reported(messages, "the error nodes cover 4 tokens, and the parse says it skipped 3"))
        << listing(messages);
}

TEST(SyntaxSupport, ASyntaxDiagnosticOutsideEveryErrorNodeIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<nex::Diagnostic> planted{syntax_diagnostic_at(span_in(fixture.id, 19, 20))};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted, nex::ParseStats{.tokens_skipped = 4, .error_regions = 1});
    EXPECT_TRUE(reported(messages, "the syntax diagnostic at offset 19 is in no error node"))
        << listing(messages);
}

TEST(SyntaxSupport, MoreSyntaxDiagnosticsThanRegionsAreReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<nex::Diagnostic> planted{syntax_diagnostic_at(span_in(fixture.id, 0, 4)),
                                               syntax_diagnostic_at(span_in(fixture.id, 5, 6))};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted, nex::ParseStats{.tokens_skipped = 4, .error_regions = 1});
    EXPECT_TRUE(reported(messages, "2 syntax diagnostics, and the parse entered 1 regions"))
        << listing(messages);
}

TEST(SyntaxSupport, MoreErrorNodesThanRegionsAreReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, {}, nex::ParseStats{.tokens_skipped = 4, .error_regions = 0});
    EXPECT_TRUE(reported(messages, "1 error nodes, and the parse entered 0 regions"))
        << listing(messages);
}

TEST(SyntaxSupport, OverlappingErrorNodesAreReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(0, 11), .data = nex::ErrorDecl{}}));
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(5, 11), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, {}, nex::ParseStats{.tokens_skipped = 7, .error_regions = 2});
    EXPECT_TRUE(reported(messages, "error node at offset 5 overlaps the one before it"))
        << listing(messages);
}

TEST(SyntaxSupport, ASyntaxDiagnosticAtAMalformedTokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = $");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(0, 10), .data = nex::ErrorDecl{}}));
    const std::vector<nex::Diagnostic> planted{syntax_diagnostic_at(span_in(fixture.id, 9, 10))};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted, nex::ParseStats{.tokens_skipped = 4, .error_regions = 1});
    EXPECT_TRUE(reported(messages, "the syntax diagnostic at offset 9 is at a malformed token"))
        << listing(messages);
}

// ----- The inverse: an error node has a reason to be there -----

TEST(SyntaxSupport, AnErrorNodeAndNoDiagnosticAtAllIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, {}, nex::ParseStats{.tokens_skipped = 4, .error_regions = 1});
    EXPECT_TRUE(reported(messages, "the tree has an error node and the parse has no diagnostic"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorExprAndNoDiagnosticAtAllIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const a = $");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId expression =
        tree.add(nex::ExprNode{.span = range_in(10, 11), .data = nex::ErrorExpr{}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 11),
        .data = nex::ConstDecl{
            .pub = false, .name = range_in(6, 7), .type = std::nullopt, .init = expression}}));
    const std::vector<std::string> messages =
        recovery_messages_of(fixture, tree, {}, nex::ParseStats{});
    EXPECT_TRUE(reported(messages, "the tree has an error node and the parse has no diagnostic"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorNodeWithNoDiagnosticAndNoMalformedTokenIsReported) {
    // The only diagnostic is a lexical one elsewhere, so the error node has no reason to be there.
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<nex::Diagnostic> planted{
        diagnostic_at(span_in(fixture.id, 19, 20), "planted")};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted, nex::ParseStats{.tokens_skipped = 4, .error_regions = 1});
    EXPECT_TRUE(reported(messages, "1 error nodes have no diagnostic and no malformed token, and "
                                   "the parse counts 0 silent regions"))
        << listing(messages);
}

// Two error nodes, the first with a diagnostic and the second the rest of the same mistake.
[[nodiscard]] nex::SyntaxTree two_error_nodes(const nex_test::Fixture& fixture) {
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(0, 10), .data = nex::ErrorDecl{}}));
    tree.add_item(tree.add(nex::DeclNode{.span = range_in(11, 21), .data = nex::ErrorDecl{}}));
    return tree;
}

TEST(SyntaxSupport, ASilentRegionThatTheParseCountsIsValid) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a.*\nimport b.*");
    const nex::SyntaxTree tree = two_error_nodes(fixture);
    const std::vector<nex::Diagnostic> planted{syntax_diagnostic_at(span_in(fixture.id, 9, 10))};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted,
        nex::ParseStats{.tokens_skipped = 8, .error_regions = 2, .silent_regions = 1});
    EXPECT_TRUE(messages.empty()) << listing(messages);
    // Not counted, the second node is unexplained.
    const std::vector<std::string> uncounted = recovery_messages_of(
        fixture, tree, planted, nex::ParseStats{.tokens_skipped = 8, .error_regions = 2});
    EXPECT_TRUE(reported(uncounted, "1 error nodes have no diagnostic and no malformed token, and "
                                    "the parse counts 0 silent regions"))
        << listing(uncounted);
}

TEST(SyntaxSupport, MoreSilentRegionsThanRegionsThatExplainThemAreReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a.*\nimport b.*");
    const nex::SyntaxTree tree = two_error_nodes(fixture);
    const std::vector<nex::Diagnostic> planted{syntax_diagnostic_at(span_in(fixture.id, 9, 10))};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted,
        nex::ParseStats{.tokens_skipped = 8, .error_regions = 2, .silent_regions = 2});
    EXPECT_TRUE(reported(
        messages, "2 silent regions, and 1 error nodes with a diagnostic or a malformed token"))
        << listing(messages);
}

TEST(SyntaxSupport, DiagnosticsOutOfOrderAreReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    const nex::SyntaxTree tree = error_then_import(fixture);
    const std::vector<nex::Diagnostic> planted{syntax_diagnostic_at(span_in(fixture.id, 5, 6)),
                                               syntax_diagnostic_at(span_in(fixture.id, 0, 4))};
    const std::vector<std::string> messages = recovery_messages_of(
        fixture, tree, planted, nex::ParseStats{.tokens_skipped = 4, .error_regions = 2});
    EXPECT_TRUE(reported(messages, "the diagnostic at offset 0 is not in ascending order"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorExprThatIsNotOneMalformedTokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const a = b");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId expression =
        tree.add(nex::ExprNode{.span = range_in(10, 11), .data = nex::ErrorExpr{}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, 11),
        .data = nex::ConstDecl{
            .pub = false, .name = range_in(6, 7), .type = std::nullopt, .init = expression}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ErrorExpr #0 at offset 10: is not exactly one malformed token"))
        << listing(messages);
}

TEST(SyntaxSupport, ADiagnosticEndingInsideATokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::vector<nex::Diagnostic> planted{
        diagnostic_at(span_in(fixture.id, 9, 10), "planted")};
    const std::vector<std::string> messages = diagnostic_messages_of(fixture, planted);
    EXPECT_TRUE(reported(messages, "NX0101 at offset 10: ends inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, ARelatedLocationOfADiagnosticIsChecked) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const std::vector<nex::Diagnostic> planted{
        nex::Diagnostic{.code = nex::codes::kMalformedToken,
                        .severity = nex::Severity::error,
                        .message = "planted",
                        .primary = span_in(fixture.id, 0, 4),
                        .related = std::vector<nex::RelatedLocation>{nex::RelatedLocation{
                            .span = span_in(fixture.id, 10, 11), .message = "related"}},
                        .help = std::nullopt}};
    const std::vector<std::string> messages = diagnostic_messages_of(fixture, planted);
    EXPECT_TRUE(reported(messages, "NX0101 at offset 10: begins inside a token"))
        << listing(messages);
}

// The token list is checked before any offset: a bad list gives only its own messages.
TEST(SyntaxSupport, ATokenListThatIsNotInOrderOrLacksEofIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const nex::SyntaxTree tree{fixture.id};
    const std::string_view text = fixture.map.text(fixture.id).value();
    const auto token = [](nex::TokenKind kind, std::uint32_t begin, std::uint32_t end) {
        return nex::Token{.kind = kind, .begin = begin, .end = end};
    };
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::ident, 3, 6),
                                                               token(nex::TokenKind::eof, 11, 11)},
                                                   fixture.id),
                         "token #1 starts before the previous token ends at 4"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::ident, 5, 5),
                                                               token(nex::TokenKind::eof, 11, 11)},
                                                   fixture.id),
                         "token #1 is empty"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::ident, 5, 6)},
                                                   fixture.id),
                         "the last token is not eof"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::eof, 5, 5)},
                                                   fixture.id),
                         "the eof token is not at the end of the text (11 bytes)"));
    EXPECT_TRUE(
        reported(nex_test::validate_syntax(tree, text, std::span<const nex::Token>{}, fixture.id),
                 "the token list is empty"));
}

// ----- Review: check_parse, its comparisons and its size limit (M3, M5) -----

[[nodiscard]] std::string repeated_imports(std::size_t count) {
    std::string text;
    for (std::size_t line = 0; line < count; ++line) {
        text += "import a\n";
    }
    return text;
}

// The result of parsing "type T = u8": the alias is pub when pub is true, with the diagnostics.
[[nodiscard]] nex::ParseResult alias_result(nex::FileId file, bool pub,
                                            std::vector<nex::Diagnostic> diagnostics) {
    nex::SyntaxTree tree{file};
    const nex::TypeId type = add_u8(tree, range_in(9, 11), span_in(file, 9, 11));
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 11),
                      .data = nex::TypeAlias{.pub = pub, .name = range_in(5, 6), .type = type}}));
    return nex::ParseResult{.tree = std::move(tree),
                            .diagnostics = std::move(diagnostics),
                            .lex_stats = {},
                            .parse_stats = {}};
}

// The result of a parse whose alias ends at offset 20, past the end of "type T = u8".
[[nodiscard]] nex::ParseResult planted_result(nex::FileId file) {
    nex::SyntaxTree tree{file};
    const nex::TypeId type = add_u8(tree, range_in(9, 11), span_in(file, 9, 11));
    tree.add_item(tree.add(
        nex::DeclNode{.span = range_in(0, 20),
                      .data = nex::TypeAlias{.pub = false, .name = range_in(5, 6), .type = type}}));
    return nex::ParseResult{
        .tree = std::move(tree), .diagnostics = {}, .lex_stats = {}, .parse_stats = {}};
}

TEST(CheckParse, ASecondParseWithAnotherTreeFails) {
    int calls = 0;
    const auto stub =
        [&calls](const nex::SourceMap&,
                 nex::FileId file) -> std::expected<nex::ParseResult, nex::SourceError> {
        const bool pub = calls++ > 0;
        return alias_result(file, pub, {});
    };
    EXPECT_NONFATAL_FAILURE(static_cast<void>(nex_test::check_parse("type T = u8", stub)),
                            "two parses of the same text give different trees");
    // The second parse's tree is valid: the pub flag alone breaks no rule of the validator.
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const nex::ParseResult second = alias_result(fixture.id, true, {});
    const std::vector<std::string> messages = messages_of(fixture, second.tree);
    EXPECT_TRUE(messages.empty()) << listing(messages);
}

TEST(CheckParse, ASecondParseWithAnotherDiagnosticFails) {
    int calls = 0;
    const auto stub =
        [&calls](const nex::SourceMap&,
                 nex::FileId file) -> std::expected<nex::ParseResult, nex::SourceError> {
        std::vector<nex::Diagnostic> diagnostics;
        if (calls++ > 0) {
            diagnostics.push_back(diagnostic_at(span_in(file, 0, 4), "second"));
        }
        return alias_result(file, false, std::move(diagnostics));
    };
    EXPECT_NONFATAL_FAILURE(static_cast<void>(nex_test::check_parse("type T = u8", stub)),
                            "two parses of the same text give different diagnostics");
    // The second parse's tree is valid: a diagnostic is not part of the tree, so it is the first's.
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    const nex::ParseResult second =
        alias_result(fixture.id, false, {diagnostic_at(span_in(fixture.id, 0, 4), "second")});
    const std::vector<std::string> messages = messages_of(fixture, second.tree);
    EXPECT_TRUE(messages.empty()) << listing(messages);
}

TEST(CheckParse, AnInvalidTreeFails) {
    const auto stub = [](const nex::SourceMap&,
                         nex::FileId file) -> std::expected<nex::ParseResult, nex::SourceError> {
        return planted_result(file);
    };
    EXPECT_NONFATAL_FAILURE(static_cast<void>(nex_test::check_parse("type T = u8", stub)),
                            "TypeAlias #0 at offset 20: its end is past the end of the file");
}

TEST(CheckParse, AnInvalidDiagnosticSpanFails) {
    const auto stub = [](const nex::SourceMap&,
                         nex::FileId file) -> std::expected<nex::ParseResult, nex::SourceError> {
        return alias_result(file, false, {diagnostic_at(span_in(file, 9, 99), "planted")});
    };
    EXPECT_NONFATAL_FAILURE(static_cast<void>(nex_test::check_parse("type T = u8", stub)),
                            "NX0101 at offset 99: ends past the end of the text");
}

TEST(CheckParse, AValidParseIsNotReported) {
    const auto stub = [](const nex::SourceMap&,
                         nex::FileId file) -> std::expected<nex::ParseResult, nex::SourceError> {
        return alias_result(file, false, {});
    };
    static_cast<void>(nex_test::check_parse("type T = u8", stub));
}

// A file of 20,000 items is over the dump's limit, so its two parses are compared by digest.
TEST(CheckParse, AWideFileOfTwentyThousandItemsIsParsedAndChecked) {
    const nex_test::Parsed parsed = nex_test::parse_checked(repeated_imports(20000));
    EXPECT_EQ(parsed.result.tree.items().size(), 20000U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
}

TEST(CheckParse, AWideTreeThatDiffersIsCaughtByItsDigest) {
    const std::string text = repeated_imports(20000);
    const std::string changed = "pub " + text;
    int calls = 0;
    const auto stub =
        [&calls, &changed](const nex::SourceMap& map,
                           nex::FileId file) -> std::expected<nex::ParseResult, nex::SourceError> {
        if (calls++ == 0) {
            return nex::parse(map, file);
        }
        nex::SourceMap other;
        const nex::FileId other_file = other.add("test.nex", changed).value();
        return nex::parse(other, other_file);
    };
    EXPECT_NONFATAL_FAILURE(static_cast<void>(nex_test::check_parse(text, stub)),
                            "two parses of the same text give different trees");
}

// The negative control of expect_valid_tree: a tree with a node past the end of the text.
TEST(CheckParse, ATreeThatATestParsedItselfAndThatIsInvalidIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\n");
    nex::ParseResult result = nex::parse(fixture.map, fixture.id).value();
    nex_test::expect_valid_tree(fixture.map, fixture.id, result);
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(
        tree.add(nex::DeclNode{.span = nex_test::range_in(0, 4000), .data = nex::ErrorDecl{}}));
    result.tree = std::move(tree);
    EXPECT_NONFATAL_FAILURE(nex_test::expect_valid_tree(fixture.map, fixture.id, result), "4000");
}

// ----- Expressions (step 5): hand-built trees of every node -----

// One expression node of a hand-built tree, with its offsets.
[[nodiscard]] nex::ExprId add_expr(nex::SyntaxTree& tree, std::uint32_t begin, std::uint32_t end,
                                   const nex::ExprData& data) {
    return tree.add(nex::ExprNode{.span = range_in(begin, end), .data = data});
}

// A name expression, a path of one segment that spans the identifier.
[[nodiscard]] nex::ExprId add_name(nex::SyntaxTree& tree, nex::FileId file, std::uint32_t begin,
                                   std::uint32_t end) {
    const std::vector<nex::Span> segments{span_in(file, begin, end)};
    return add_expr(
        tree, begin, end,
        nex::PathExpr{.path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)}});
}

// A constant `const c = <init>` over the whole text, as the only item.
void add_const(nex::SyntaxTree& tree, std::uint32_t end, nex::ExprId init) {
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, end),
        .data = nex::ConstDecl{
            .pub = false, .name = range_in(6, 7), .type = std::nullopt, .init = init}}));
}

// Every kind of expression in one text. The offsets of the builder below are its offsets.
constexpr std::string_view kEverything =
    "const c = [..a, S { x: !(self + .k) }] catch |e| g(1)[^2..].m?";

// The tree of kEverything, built by hand: a catch of an array literal with a spread and a struct
// literal (a prefix operator on a parenthesised sum of self and a context case) with a capture and
// a handler that is a call, an index with a from-end lower bound, a member and a propagation.
[[nodiscard]] nex::SyntaxTree everything_tree(nex::FileId file) {
    nex::SyntaxTree tree{file};
    const nex::ExprId a = add_name(tree, file, 13, 14);
    const nex::ExprId self_expr = add_expr(tree, 25, 29, nex::SelfExpr{});
    const nex::ExprId k = add_expr(tree, 32, 34, nex::ContextCase{.name = range_in(33, 34)});
    const nex::ExprId sum =
        add_expr(tree, 25, 34, nex::Binary{.op = nex::BinaryOp::add, .lhs = self_expr, .rhs = k});
    const nex::ExprId group = add_expr(tree, 24, 35, nex::Paren{.inner = sum});
    const nex::ExprId negated =
        add_expr(tree, 23, 35, nex::Unary{.op = nex::UnaryOp::logical_not, .operand = group});
    const std::vector<nex::Span> s_segments{span_in(file, 16, 17)};
    const std::vector<nex::FieldInit> fields{
        nex::FieldInit{.name = span_in(file, 20, 21), .value = negated}};
    const nex::ExprId literal =
        add_expr(tree, 16, 37,
                 nex::StructLiteral{
                     .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(s_segments)},
                     .fields = tree.add_list<nex::FieldInitKind>(fields)});
    const std::vector<nex::ArrayElement> elements{
        nex::ArrayElement{.value = a, .spread = true},
        nex::ArrayElement{.value = literal, .spread = false}};
    const nex::ExprId array =
        add_expr(tree, 10, 38,
                 nex::ArrayLiteral{.elements = tree.add_list<nex::ArrayElementKind>(elements)});
    const nex::ExprId g = add_name(tree, file, 49, 50);
    const nex::ExprId one = add_expr(tree, 51, 52, nex::Literal{});
    const std::vector<nex::CallArg> arguments{nex::CallArg{one}};
    const nex::ExprId call = add_expr(
        tree, 49, 53, nex::Call{.callee = g, .args = tree.add_list<nex::CallArgKind>(arguments)});
    const nex::ExprId two = add_expr(tree, 55, 56, nex::Literal{});
    const nex::ExprId index =
        add_expr(tree, 49, 59,
                 nex::Index{.base = call,
                            .subscript = nex::Subscript{.lower = two,
                                                        .upper = std::nullopt,
                                                        .lower_from_end = true,
                                                        .upper_from_end = false,
                                                        .is_range = true}});
    const nex::ExprId member =
        add_expr(tree, 49, 61, nex::Member{.base = index, .name = range_in(60, 61)});
    const nex::ExprId propagated = add_expr(tree, 49, 62, nex::Propagate{.operand = member});
    const nex::ExprId caught =
        add_expr(tree, 10, 62,
                 nex::CatchExpr{.lhs = array, .capture = range_in(46, 47), .handler = propagated});
    add_const(tree, 62, caught);
    return tree;
}

TEST(SyntaxSupportExpressions, AHandBuiltTreeOfEveryExpressionKindIsValid) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kEverything});
    const std::vector<std::string> messages = messages_of(fixture, everything_tree(fixture.id));
    EXPECT_TRUE(messages.empty()) << listing(messages);
}

// Every kind and every field of the nodes above is in the dump. The expression indices are in
// creation order, the children before their parents.
constexpr std::string_view kEverythingDump =
    R"(tree file=0:1 items=1 decls=1 stmts=0 exprs=16 types=0 patterns=0
decl #0 ConstDecl 0..62 pub=false name=c@6..7
  expr #15 CatchExpr 10..62 capture=e@46..47
    expr #7 ArrayLiteral 10..38 elements=[spread,value]
      expr #0 PathExpr 13..14 path=[a@13..14]
      expr #6 StructLiteral 16..37 path=[S@16..17] fields=[x@20..21]
        expr #5 Unary 23..35 op=!
          expr #4 Paren 24..35
            expr #3 Binary 25..34 op=+
              expr #1 SelfExpr 25..29
              expr #2 ContextCase 32..34 name=k@33..34
    expr #14 Propagate 49..62
      expr #13 Member 49..61 name=m@60..61
        expr #12 Index 49..59 subscript=^L..
          expr #10 Call 49..53 args=1
            expr #8 PathExpr 49..50 path=[g@49..50]
            expr #9 Literal 51..52 kind=integer spelling="1"
          expr #11 Literal 55..56 kind=integer spelling="2"
)";

TEST(SyntaxSupportExpressions, TheDumpOfEveryExpressionKindIsItsGoldenText) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kEverything});
    EXPECT_EQ(nex_test::dump(everything_tree(fixture.id), fixture.map.text(fixture.id).value()),
              kEverythingDump);
}

// The marks are listed only where an argument has one, so a call without a marker reads as before.
TEST(SyntaxSupportExpressions, TheDumpListsTheEditMarksOfACall) {
    const nex_test::Parsed parsed = nex_test::parse_checked("const c = f(x, edit y)");
    const std::string text =
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value());
    EXPECT_NE(text.find("Call 10..22 args=2 marks=[value,edit]\n"), std::string::npos) << text;
}

TEST(SyntaxSupportExpressions, TheDumpListsTheTakeMarksOfACall) {
    const nex_test::Parsed parsed = nex_test::parse_checked("const c = f(take x, edit y)");
    const std::string text =
        nex_test::dump(parsed.result.tree, parsed.fixture.map.text(parsed.fixture.id).value());
    EXPECT_NE(text.find("args=2 marks=[take,edit]\n"), std::string::npos) << text;
}

TEST(SyntaxSupportExpressions, TheDigestTellsAnEditMarkerApart) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = f(a)");
    const auto digest_with = [&fixture](bool edit) {
        nex::SyntaxTree tree{fixture.id};
        const nex::ExprId f = add_name(tree, fixture.id, 10, 11);
        const std::vector<nex::CallArg> arguments{
            nex::CallArg{add_name(tree, fixture.id, 12, 13),
                         edit ? nex::ArgMarker::edit : nex::ArgMarker::none}};
        add_const(
            tree, 14,
            add_expr(tree, 10, 14,
                     nex::Call{.callee = f, .args = tree.add_list<nex::CallArgKind>(arguments)}));
        return nex_test::digest(tree);
    };
    EXPECT_NE(digest_with(false), digest_with(true));
}

// The parser makes the nodes in the order that it reads them, so the indices differ from the
// hand-built tree, which numbers a node after its children. The shape and the fields do not, and
// the digest (which follows the tree from its items, with the spans) is the same.
TEST(SyntaxSupportExpressions, ParsingTheTextOfEveryKindGivesTheHandBuiltTree) {
    const nex_test::Parsed parsed = nex_test::parse_checked(std::string{kEverything});
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kEverything});
    const nex::SyntaxTree built = everything_tree(fixture.id);
    EXPECT_EQ(nex_test::digest(parsed.result.tree), nex_test::digest(built));
    const nex_test::DumpOptions shape{
        .offsets = false, .header = false, .omit = std::string_view{}};
    const std::string_view text = fixture.map.text(fixture.id).value();
    EXPECT_EQ(nex_test::dump(parsed.result.tree, text, shape), nex_test::dump(built, text, shape));
}

// ----- Expressions: the planted faults of the validator -----

// "const c = a + b": const 0..5, c 6..7, a 10..11, + 12..13, b 14..15.
constexpr std::string_view kSum = "const c = a + b";

TEST(SyntaxSupportExpressions, ABinaryWhoseOperandLiesOutsideItIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kSum});
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId a = add_name(tree, fixture.id, 10, 11);
    const nex::ExprId b = add_name(tree, fixture.id, 14, 15);
    const nex::ExprId sum =
        add_expr(tree, 10, 13, nex::Binary{.op = nex::BinaryOp::add, .lhs = a, .rhs = b});
    add_const(tree, 15, sum);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "PathExpr #1 at offset 14: lies outside its parent Binary #2"))
        << listing(messages);
}

TEST(SyntaxSupportExpressions, ABinaryWhoseOperandsAreOutOfOrderIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kSum});
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId a = add_name(tree, fixture.id, 10, 11);
    const nex::ExprId b = add_name(tree, fixture.id, 14, 15);
    const nex::ExprId sum =
        add_expr(tree, 10, 15, nex::Binary{.op = nex::BinaryOp::add, .lhs = b, .rhs = a});
    add_const(tree, 15, sum);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "starts before the previous sibling ends at 15"))
        << listing(messages);
}

TEST(SyntaxSupportExpressions, AParenWhoseInnerExpressionLiesOutsideItIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = (a) b");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId b = add_name(tree, fixture.id, 14, 15);
    const nex::ExprId group = add_expr(tree, 10, 13, nex::Paren{.inner = b});
    add_const(tree, 13, group);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "PathExpr #0 at offset 14: lies outside its parent Paren #1"))
        << listing(messages);
}

TEST(SyntaxSupportExpressions, ANameThatIsNotOneIdentifierIsReportedForEveryKindOfName) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = f(a).m");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId f = add_name(tree, fixture.id, 10, 11);
    const std::vector<nex::CallArg> arguments{nex::CallArg{add_name(tree, fixture.id, 12, 13)}};
    const nex::ExprId call = add_expr(
        tree, 10, 14, nex::Call{.callee = f, .args = tree.add_list<nex::CallArgKind>(arguments)});
    // The member's name covers "(a)": three tokens.
    const nex::ExprId member =
        add_expr(tree, 10, 16, nex::Member{.base = call, .name = range_in(11, 14)});
    add_const(tree, 16, member);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "member name at offset 11: is not exactly one identifier token"))
        << listing(messages);
}

TEST(SyntaxSupportExpressions, ACallListBeyondItsPoolIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = f()");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId f = add_name(tree, fixture.id, 10, 11);
    const nex::ExprId call = add_expr(
        tree, 10, 13, nex::Call{.callee = f, .args = nex::CallArgListId{.first = 3, .count = 1}});
    add_const(tree, 13, call);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "Call #1 at offset 10: names a list beyond the storage of its kind"))
        << listing(messages);
}

TEST(SyntaxSupportExpressions, AListOfEachNewKindThatNoNodeNamesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = f(a)");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId f = add_name(tree, fixture.id, 10, 11);
    const nex::ExprId a = add_name(tree, fixture.id, 12, 13);
    const std::vector<nex::CallArg> arguments{nex::CallArg{a}};
    const nex::ExprId call = add_expr(
        tree, 10, 14, nex::Call{.callee = f, .args = tree.add_list<nex::CallArgKind>(arguments)});
    add_const(tree, 14, call);
    const std::vector<nex::CallArg> orphan_arguments{nex::CallArg{a}};
    static_cast<void>(tree.add_list<nex::CallArgKind>(orphan_arguments));
    const std::vector<nex::ArrayElement> orphan_elements{
        nex::ArrayElement{.value = a, .spread = false}};
    static_cast<void>(tree.add_list<nex::ArrayElementKind>(orphan_elements));
    const std::vector<nex::FieldInit> orphan_fields{
        nex::FieldInit{.name = span_in(fixture.id, 6, 7), .value = a}};
    static_cast<void>(tree.add_list<nex::FieldInitKind>(orphan_fields));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "call argument at offset 12: is named by no node"))
        << listing(messages);
    EXPECT_TRUE(reported(messages, "array element at offset 12: is named by no node"))
        << listing(messages);
    EXPECT_TRUE(reported(messages, "field initializer at offset 6: is named by no node"))
        << listing(messages);
}

TEST(SyntaxSupportExpressions, AListThatTwoNodesShareIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = [a] [a]");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId a = add_name(tree, fixture.id, 11, 12);
    const std::vector<nex::ArrayElement> elements{nex::ArrayElement{.value = a, .spread = false}};
    const nex::ArrayElementListId shared = tree.add_list<nex::ArrayElementKind>(elements);
    const nex::ExprId first = add_expr(tree, 10, 13, nex::ArrayLiteral{.elements = shared});
    const nex::ExprId second = add_expr(tree, 14, 17, nex::ArrayLiteral{.elements = shared});
    const nex::ExprId call =
        add_expr(tree, 10, 17,
                 nex::Call{.callee = first,
                           .args = tree.add_list<nex::CallArgKind>(
                               std::vector<nex::CallArg>{nex::CallArg{second}})});
    add_const(tree, 17, call);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "shares a list element with another node")) << listing(messages);
}

TEST(SyntaxSupportExpressions, ASubscriptThatTheParserDoesNotMakeIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = a[b]");

    struct Planted {
        nex::Subscript subscript;
        std::string_view message;
    };

    const std::vector<Planted> planted{
        Planted{.subscript = nex::Subscript{.lower = std::nullopt,
                                            .upper = std::nullopt,
                                            .lower_from_end = true,
                                            .upper_from_end = false,
                                            .is_range = true},
                .message = "has a from-end flag for a bound that is not there"},
        Planted{.subscript = nex::Subscript{.lower = std::nullopt,
                                            .upper = std::nullopt,
                                            .lower_from_end = false,
                                            .upper_from_end = true,
                                            .is_range = true},
                .message = "has a from-end flag for a bound that is not there"},
        Planted{.subscript = nex::Subscript{.lower = std::nullopt,
                                            .upper = std::nullopt,
                                            .lower_from_end = false,
                                            .upper_from_end = false,
                                            .is_range = false},
                .message = "is neither a range nor a bound"},
    };
    for (const Planted& fault : planted) {
        nex::SyntaxTree tree{fixture.id};
        const nex::ExprId a = add_name(tree, fixture.id, 10, 11);
        const nex::ExprId index =
            add_expr(tree, 10, 14, nex::Index{.base = a, .subscript = fault.subscript});
        add_const(tree, 14, index);
        const std::vector<std::string> messages = messages_of(fixture, tree);
        EXPECT_TRUE(reported(messages, fault.message)) << listing(messages);
    }
}

// ----- Control flow (step 7): hand-built trees of every new node -----

// Every new construct in one text: an if with an else if and an else, a for with a name and a for
// with a wildcard, and a match whose arms are a contextual case with a payload, a path case with
// empty parentheses and a block body, and a wildcard with a catch that has a block handler.
constexpr std::string_view kControl = "fn f() {\n"
                                      "    if ca { } else if cb { } else { }\n"
                                      "    for _ in 0..n1 { }\n"
                                      "    for i in 0..n2 { }\n"
                                      "    match scr {\n"
                                      "        .p(q) => 7,\n"
                                      "        L.r() => { }\n"
                                      "        _ => cc catch |e| { }\n"
                                      "    }\n"
                                      "}\n";

// The offset of the occurrence (from 0) of a needle in a text.
[[nodiscard]] std::uint32_t offset_of_needle(std::string_view text, std::string_view needle,
                                             std::size_t occurrence) {
    std::size_t at = text.find(needle);
    for (std::size_t seen = 0; seen < occurrence; ++seen) {
        at = text.find(needle, at + 1);
    }
    return static_cast<std::uint32_t>(at);
}

// The nodes of kControl, built by hand in the order that the parser reads them, with every span
// found in the text. A span runs from a needle to the end of another needle, or the first alone.
class ControlTree {
public:
    explicit ControlTree(nex::FileId file) : file_{file}, tree_{file} {}

    // The span of the occurrence of begin, up to the end of the first end after it (or of begin).
    [[nodiscard]] static nex::LocalSpan at(std::string_view begin, std::size_t occurrence = 0,
                                           std::string_view end = {}) {
        const std::uint32_t first = offset_of_needle(kControl, begin, occurrence);
        const std::string_view last = end.empty() ? begin : end;
        const std::size_t stop = kControl.find(last, first) + last.size();
        return range_in(first, static_cast<std::uint32_t>(stop));
    }

    // The span of `length` bytes that start `shift` bytes into the occurrence of a needle.
    [[nodiscard]] static nex::LocalSpan part(std::string_view needle, std::uint32_t shift,
                                             std::uint32_t length, std::size_t occurrence = 0) {
        const std::uint32_t first = offset_of_needle(kControl, needle, occurrence) + shift;
        return range_in(first, first + length);
    }

    [[nodiscard]] nex::ExprId name(std::string_view needle) {
        const nex::LocalSpan span = at(needle);
        return add_name(tree_, file_, span.begin, span.end);
    }

    [[nodiscard]] nex::StmtId block(nex::LocalSpan span, std::span<const nex::StmtId> inner) {
        return tree_.add(nex::StmtNode{
            .span = span,
            .data = nex::BlockStmt{.statements = tree_.add_list<nex::StmtListKind>(inner)}});
    }

    [[nodiscard]] nex::StmtId empty_block(std::size_t occurrence) {
        return block(at("{ }", occurrence), {});
    }

    // The if with an else if and an else: `if ca { } else if cb { } else { }`.
    [[nodiscard]] nex::StmtId if_chain() {
        const nex::ExprId first_condition = name("ca");
        const nex::StmtId first_block = empty_block(0);
        const nex::ExprId second_condition = name("cb");
        const nex::StmtId second_block = empty_block(1);
        const nex::StmtId last_block = empty_block(2);
        const nex::StmtId inner =
            tree_.add(nex::StmtNode{.span = at("if cb", 0, "else { }"),
                                    .data = nex::If{.condition = second_condition,
                                                    .then_block = second_block,
                                                    .else_branch = last_block}});
        return tree_.add(nex::StmtNode{.span = at("if ca", 0, "else { }"),
                                       .data = nex::If{.condition = first_condition,
                                                       .then_block = first_block,
                                                       .else_branch = inner}});
    }

    // `for _ in 0..n1 { }` or `for i in 0..n2 { }`.
    [[nodiscard]] nex::StmtId for_loop(bool wildcard) {
        const std::string_view head = wildcard ? "for _ in" : "for i in";
        const nex::LocalSpan binding = part(head, 4, 1);
        const nex::ExprId from = tree_.add(
            nex::ExprNode{.span = part("0", 0, 1, wildcard ? 0U : 1U), .data = nex::Literal{}});
        const nex::ExprId to = name(wildcard ? "n1" : "n2");
        const nex::StmtId body = empty_block(wildcard ? 3U : 4U);
        return tree_.add(nex::StmtNode{
            .span = at(head, 0, "{ }"),
            .data = nex::For{
                .binding = binding, .wildcard = wildcard, .from = from, .to = to, .body = body}});
    }

    // `.p(q) => 7`, `L.r() => { }`, `_ => cc catch |e| { }`: the match, as an expression.
    [[nodiscard]] nex::ExprId the_match() {
        const nex::ExprId scrutinee = name("scr");
        std::vector<nex::Arm> arms;
        arms.push_back(first_arm());
        arms.push_back(second_arm());
        arms.push_back(third_arm());
        return tree_.add(
            nex::ExprNode{.span = at("match scr", 0, "{ }\n    }"),
                          .data = nex::Match{.scrutinee = scrutinee,
                                             .arms = tree_.add_list<nex::ArmKind>(arms)}});
    }

    // The function with the four statements, as the only item.
    void add_function(nex::StmtId first, nex::StmtId second, nex::StmtId third,
                      nex::ExprId matched) {
        const nex::StmtId statement = tree_.add(nex::StmtNode{
            .span = at("match scr", 0, "{ }\n    }"), .data = nex::ExprStmt{.expr = matched}});
        const nex::StmtId body =
            block(at("{\n", 0, "    }\n}"), std::array{first, second, third, statement});
        const nex::FnId fn =
            tree_.add(nex::FnDecl{.pub = false,
                                  .signature = nex::FnSignature{.name = part("f()", 0, 1),
                                                                .generics = {},
                                                                .params = {},
                                                                .result = std::nullopt,
                                                                .from = std::nullopt,
                                                                .throws = std::nullopt},
                                  .body = body});
        tree_.add_item(tree_.add(nex::DeclNode{.span = at("fn f()", 0, "    }\n}"), .data = fn}));
    }

    [[nodiscard]] nex::SyntaxTree take() && { return std::move(tree_); }

private:
    [[nodiscard]] nex::PatternId pattern(nex::LocalSpan span, const nex::PatternData& data) {
        return tree_.add(nex::PatternNode{.span = span, .data = data});
    }

    [[nodiscard]] nex::Arm first_arm() {
        const nex::LocalSpan q = part(".p(q)", 3, 1);
        const nex::PatternId binding = pattern(q, nex::BindingPattern{.name = q});
        const std::vector<nex::PatternId> payload{binding};
        const nex::PatternId case_pattern = pattern(
            at(".p(q)"),
            nex::CasePattern{.path = nex_test::path_of(tree_, std::array{part(".p(q)", 1, 1)}),
                             .payload = tree_.add_list<nex::PatternListKind>(payload),
                             .leading_dot = true,
                             .has_payload = true});
        const nex::ExprId seven = tree_.add(nex::ExprNode{.span = at("7"), .data = nex::Literal{}});
        return nex::Arm{.pattern = case_pattern, .body = seven};
    }

    [[nodiscard]] nex::Arm second_arm() {
        const nex::PatternId case_pattern = pattern(
            at("L.r()"),
            nex::CasePattern{.path = nex_test::path_of(
                                 tree_, std::array{part("L.r()", 0, 1), part("L.r()", 2, 1)}),
                             .payload = {},
                             .leading_dot = false,
                             .has_payload = true});
        const nex::StmtId inner = empty_block(5);
        const nex::ExprId body = tree_.add(
            nex::ExprNode{.span = tree_.stmt(inner).span, .data = nex::BlockExpr{.block = inner}});
        return nex::Arm{.pattern = case_pattern, .body = body};
    }

    [[nodiscard]] nex::Arm third_arm() {
        const nex::PatternId wildcard = pattern(part("_ =>", 0, 1), nex::WildcardPattern{});
        const nex::ExprId subject = name("cc");
        const nex::StmtId inner = empty_block(6);
        const nex::ExprId handler = tree_.add(
            nex::ExprNode{.span = tree_.stmt(inner).span, .data = nex::BlockExpr{.block = inner}});
        const nex::ExprId caught = tree_.add(nex::ExprNode{
            .span = at("cc catch |e| { }"),
            .data =
                nex::CatchExpr{.lhs = subject, .capture = part("|e|", 1, 1), .handler = handler}});
        return nex::Arm{.pattern = wildcard, .body = caught};
    }

    nex::FileId file_;
    nex::SyntaxTree tree_;
};

// The tree of kControl, built by hand.
[[nodiscard]] nex::SyntaxTree control_tree(nex::FileId file) {
    ControlTree builder{file};
    const nex::StmtId chain = builder.if_chain();
    const nex::StmtId wildcard_for = builder.for_loop(true);
    const nex::StmtId named_for = builder.for_loop(false);
    const nex::ExprId matched = builder.the_match();
    builder.add_function(chain, wildcard_for, named_for, matched);
    return std::move(builder).take();
}

TEST(SyntaxSupportControlFlow, AHandBuiltTreeOfEveryControlFlowKindIsValid) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kControl});
    const std::vector<std::string> messages = messages_of(fixture, control_tree(fixture.id));
    EXPECT_TRUE(messages.empty()) << listing(messages);
}

// Every kind and every field of the nodes above is in the dump, in creation order. The offsets are
// those of kControl, a text that the tests above and the parser tests share.
constexpr std::string_view kControlDump =
    R"(tree file=0:1 items=1 decls=1 stmts=13 exprs=13 types=0 patterns=4
decl #0 FnDecl 0..187 pub=false name=f@3..4 generics=[] params=[] body=block
  stmt #12 BlockStmt 7..187 statements=4
    stmt #4 If 13..46
      expr #0 PathExpr 16..18 path=[ca@16..18]
      stmt #0 BlockStmt 19..22 statements=0
      stmt #3 If 28..46
        expr #1 PathExpr 31..33 path=[cb@31..33]
        stmt #1 BlockStmt 34..37 statements=0
        stmt #2 BlockStmt 43..46 statements=0
    stmt #6 For 51..69 binding=_
      expr #2 Literal 60..61 kind=integer spelling="0"
      expr #3 PathExpr 63..65 path=[n1@63..65]
      stmt #5 BlockStmt 66..69 statements=0
    stmt #8 For 74..92 binding=i@78..79
      expr #4 Literal 83..84 kind=integer spelling="0"
      expr #5 PathExpr 86..88 path=[n2@86..88]
      stmt #7 BlockStmt 89..92 statements=0
    stmt #11 ExprStmt 97..185
      expr #12 Match 97..185 arms=3
        expr #6 PathExpr 103..106 path=[scr@103..106]
        pattern #1 CasePattern 117..122 path=.[p@118..119] payload=1
          pattern #0 BindingPattern 120..121 name=q@120..121
        expr #7 Literal 126..127 kind=integer spelling="7"
        pattern #2 CasePattern 137..142 path=[L@137..138,r@139..140] payload=0
        expr #8 BlockExpr 146..149
          stmt #9 BlockStmt 146..149 statements=0
        pattern #3 WildcardPattern 158..159
        expr #11 CatchExpr 163..179 capture=e@173..174
          expr #9 PathExpr 163..165 path=[cc@163..165]
          expr #10 BlockExpr 176..179
            stmt #10 BlockStmt 176..179 statements=0
)";

TEST(SyntaxSupportControlFlow, TheDumpOfEveryControlFlowKindIsItsGoldenText) {
    const nex_test::Fixture fixture = nex_test::make_fixture(std::string{kControl});
    EXPECT_EQ(nex_test::dump(control_tree(fixture.id), fixture.map.text(fixture.id).value()),
              kControlDump);
}

// ----- Control flow: the planted faults of the validator -----

// A planted tree over a text: the item is a test declaration `test "t" { ... }` over the whole
// text, and the tree has the nodes that the builder adds. The messages are the validator's.
struct PlantedBody {
    nex::SyntaxTree tree;
    std::vector<std::string> messages;
};

// The test declaration of a text that begins `test "t" {` and ends `}`, whose block holds the
// statements, validated.
[[nodiscard]] PlantedBody plant_in_test(const nex_test::Fixture& fixture, nex::SyntaxTree tree,
                                        std::span<const nex::StmtId> statements) {
    const auto end = static_cast<std::uint32_t>(fixture.map.text(fixture.id).value().size());
    const nex::StmtId body = tree.add(nex::StmtNode{
        .span = range_in(9, end),
        .data = nex::BlockStmt{.statements = tree.add_list<nex::StmtListKind>(statements)}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = range_in(0, end), .data = nex::TestDecl{.name = range_in(5, 8), .body = body}}));
    std::vector<std::string> messages = messages_of(fixture, tree);
    return PlantedBody{.tree = std::move(tree), .messages = std::move(messages)};
}

// `test "t" { if c d }`: the then part of the if is the expression statement d.
TEST(SyntaxSupportControlFlow, AnIfWhoseThenIsNoBlockIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("test \"t\" { if c d }");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId condition = add_name(tree, fixture.id, 14, 15);
    const nex::ExprId value = add_name(tree, fixture.id, 16, 17);
    const nex::StmtId then_part =
        tree.add(nex::StmtNode{.span = range_in(16, 17), .data = nex::ExprStmt{.expr = value}});
    const nex::StmtId if_stmt = tree.add(nex::StmtNode{
        .span = range_in(11, 17),
        .data =
            nex::If{.condition = condition, .then_block = then_part, .else_branch = std::nullopt}});
    const PlantedBody planted = plant_in_test(fixture, std::move(tree), std::array{if_stmt});
    EXPECT_TRUE(
        reported(planted.messages, "If #1 at offset 11: names a statement that is not a block"))
        << listing(planted.messages);
}

// `test "t" { if c { } d }`: the else is the expression statement d, which is neither a block nor
// an if.
TEST(SyntaxSupportControlFlow, AnIfWhoseElseIsNeitherABlockNorAnIfIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("test \"t\" { if c { } d }");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId condition = add_name(tree, fixture.id, 14, 15);
    const nex::StmtId then_block =
        tree.add(nex::StmtNode{.span = range_in(16, 19), .data = nex::BlockStmt{.statements = {}}});
    const nex::ExprId value = add_name(tree, fixture.id, 20, 21);
    const nex::StmtId else_part =
        tree.add(nex::StmtNode{.span = range_in(20, 21), .data = nex::ExprStmt{.expr = value}});
    const nex::StmtId if_stmt = tree.add(nex::StmtNode{
        .span = range_in(11, 21),
        .data =
            nex::If{.condition = condition, .then_block = then_block, .else_branch = else_part}});
    const PlantedBody planted = plant_in_test(fixture, std::move(tree), std::array{if_stmt});
    EXPECT_TRUE(reported(planted.messages, "its else is neither a block nor an if"))
        << listing(planted.messages);
}

// `test "t" { for i in a..b c }`: the body of the for is the expression statement c.
TEST(SyntaxSupportControlFlow, AForWhoseBodyIsNoBlockIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("test \"t\" { for i in a..b c }");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId from = add_name(tree, fixture.id, 20, 21);
    const nex::ExprId to = add_name(tree, fixture.id, 23, 24);
    const nex::ExprId value = add_name(tree, fixture.id, 25, 26);
    const nex::StmtId body =
        tree.add(nex::StmtNode{.span = range_in(25, 26), .data = nex::ExprStmt{.expr = value}});
    const nex::StmtId for_stmt = tree.add(nex::StmtNode{
        .span = range_in(11, 26),
        .data = nex::For{
            .binding = range_in(15, 16), .wildcard = false, .from = from, .to = to, .body = body}});
    const PlantedBody planted = plant_in_test(fixture, std::move(tree), std::array{for_stmt});
    EXPECT_TRUE(
        reported(planted.messages, "For #1 at offset 11: names a statement that is not a block"))
        << listing(planted.messages);
}

// `test "t" { for _ in a..b { } }`: a binding that is the token _ and is not marked as a wildcard
// is not an identifier. Marked as a wildcard, it is valid.
TEST(SyntaxSupportControlFlow, ABindingThatIsNotAnIdentifierIsReportedUnlessItIsAWildcard) {
    const nex_test::Fixture fixture = nex_test::make_fixture("test \"t\" { for _ in a..b { } }");
    for (const bool wildcard : {false, true}) {
        nex::SyntaxTree tree{fixture.id};
        const nex::ExprId from = add_name(tree, fixture.id, 20, 21);
        const nex::ExprId to = add_name(tree, fixture.id, 23, 24);
        const nex::StmtId body = tree.add(
            nex::StmtNode{.span = range_in(25, 28), .data = nex::BlockStmt{.statements = {}}});
        const nex::StmtId for_stmt =
            tree.add(nex::StmtNode{.span = range_in(11, 28),
                                   .data = nex::For{.binding = range_in(15, 16),
                                                    .wildcard = wildcard,
                                                    .from = from,
                                                    .to = to,
                                                    .body = body}});
        const PlantedBody planted = plant_in_test(fixture, std::move(tree), std::array{for_stmt});
        EXPECT_EQ(reported(planted.messages,
                           "for binding at offset 15: is not exactly one identifier token"),
                  !wildcard)
            << listing(planted.messages);
        EXPECT_EQ(planted.messages.empty(), wildcard) << listing(planted.messages);
    }
}

// `const c = a`: a BlockExpr that names an expression statement and not a block.
TEST(SyntaxSupportControlFlow, ABlockExpressionThatNamesNoBlockIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = a");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId value = add_name(tree, fixture.id, 10, 11);
    const nex::StmtId statement =
        tree.add(nex::StmtNode{.span = range_in(10, 11), .data = nex::ExprStmt{.expr = value}});
    const nex::ExprId block_expr = add_expr(tree, 10, 11, nex::BlockExpr{.block = statement});
    add_const(tree, 11, block_expr);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "BlockExpr #1 at offset 10: names a statement that is not a block"))
        << listing(messages);
}

// `const c = { }`: a good block, as an expression that is the initializer of a constant. A
// BlockExpr is the handler of a catch or the body of an arm, and this is neither.
TEST(SyntaxSupportControlFlow, ABlockExpressionOutsideACatchHandlerAndAnArmBodyIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = { }");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::StmtId> none;
    const nex::StmtId block = tree.add(nex::StmtNode{
        .span = range_in(10, 13),
        .data = nex::BlockStmt{.statements = tree.add_list<nex::StmtListKind>(none)}});
    const nex::ExprId block_expr = add_expr(tree, 10, 13, nex::BlockExpr{.block = block});
    add_const(tree, 13, block_expr);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(
        messages,
        "BlockExpr #0 at offset 10: is neither the handler of a catch nor the body of an arm"))
        << listing(messages);
    EXPECT_EQ(messages.size(), 1U) << listing(messages);
}

// A match over `x` with the one arm that the planted pattern is the pattern of. The text is
// `const c = match x { <pattern> => 1 }`.
[[nodiscard]] std::vector<std::string> messages_of_arm(const nex_test::Fixture& fixture,
                                                       nex::SyntaxTree& tree,
                                                       nex::PatternId pattern, std::uint32_t body,
                                                       std::uint32_t end) {
    const nex::ExprId scrutinee = add_name(tree, fixture.id, 16, 17);
    const nex::ExprId one = add_expr(tree, body, body + 1, nex::Literal{});
    const std::vector<nex::Arm> arms{nex::Arm{.pattern = pattern, .body = one}};
    const nex::ExprId match =
        add_expr(tree, 10, end,
                 nex::Match{.scrutinee = scrutinee, .arms = tree.add_list<nex::ArmKind>(arms)});
    add_const(tree, end, match);
    return messages_of(fixture, tree);
}

// A path of the given spans, as the segments of a case pattern.
[[nodiscard]] nex::Path path_in(nex::SyntaxTree& tree, std::span<const nex::Span> segments) {
    return nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)};
}

// `const c = match x { .a.b => 1 }`: a leading dot has one segment.
TEST(SyntaxSupportControlFlow, ALeadingDotWithTwoSegmentsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = match x { .a.b => 1 }");
    nex::SyntaxTree tree{fixture.id};
    const nex::PatternId pattern = tree.add(nex::PatternNode{
        .span = range_in(20, 24),
        .data = nex::CasePattern{.path = path_in(tree, std::array{span_in(fixture.id, 21, 22),
                                                                  span_in(fixture.id, 23, 24)}),
                                 .payload = {},
                                 .leading_dot = true,
                                 .has_payload = false}});
    const std::vector<std::string> messages = messages_of_arm(fixture, tree, pattern, 28, 31);
    EXPECT_TRUE(reported(
        messages, "CasePattern #0 at offset 20: has a leading dot and not exactly one segment"))
        << listing(messages);
}

// `const c = match x { .a(_) => 1 }`: payload patterns need the parentheses.
TEST(SyntaxSupportControlFlow, APayloadWithNoParenthesesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = match x { .a(_) => 1 }");
    nex::SyntaxTree tree{fixture.id};
    const nex::PatternId wildcard =
        tree.add(nex::PatternNode{.span = range_in(23, 24), .data = nex::WildcardPattern{}});
    const std::vector<nex::PatternId> payload{wildcard};
    const nex::PatternId pattern = tree.add(nex::PatternNode{
        .span = range_in(20, 25),
        .data = nex::CasePattern{.path = path_in(tree, std::array{span_in(fixture.id, 21, 22)}),
                                 .payload = tree.add_list<nex::PatternListKind>(payload),
                                 .leading_dot = true,
                                 .has_payload = false}});
    const std::vector<std::string> messages = messages_of_arm(fixture, tree, pattern, 29, 32);
    EXPECT_TRUE(reported(messages, "has payload patterns and no parentheses")) << listing(messages);
}

// `const c = match x { .a(x y) => 1 }`: a binding name that is not one identifier token.
TEST(SyntaxSupportControlFlow, ABindingPatternThatIsNotOneIdentifierIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = match x { .a(x y) => 1 }");
    nex::SyntaxTree tree{fixture.id};
    const nex::PatternId binding = tree.add(nex::PatternNode{
        .span = range_in(23, 26), .data = nex::BindingPattern{.name = range_in(23, 26)}});
    const std::vector<nex::PatternId> payload{binding};
    const nex::PatternId pattern = tree.add(nex::PatternNode{
        .span = range_in(20, 27),
        .data = nex::CasePattern{.path = path_in(tree, std::array{span_in(fixture.id, 21, 22)}),
                                 .payload = tree.add_list<nex::PatternListKind>(payload),
                                 .leading_dot = true,
                                 .has_payload = true}});
    const std::vector<std::string> messages = messages_of_arm(fixture, tree, pattern, 31, 34);
    EXPECT_TRUE(
        reported(messages, "pattern name at offset 23: is not exactly one identifier token"))
        << listing(messages);
}

// A list of arms that no match names, and a list of payload patterns that no case names.
TEST(SyntaxSupportControlFlow, AListOfEachNewKindThatNoNodeNamesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = a");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId value = add_name(tree, fixture.id, 10, 11);
    add_const(tree, 11, value);
    const nex::PatternId wildcard =
        tree.add(nex::PatternNode{.span = range_in(10, 11), .data = nex::WildcardPattern{}});
    const std::vector<nex::Arm> orphan_arms{nex::Arm{.pattern = wildcard, .body = value}};
    static_cast<void>(tree.add_list<nex::ArmKind>(orphan_arms));
    const std::vector<nex::PatternId> orphan_payload{wildcard};
    static_cast<void>(tree.add_list<nex::PatternListKind>(orphan_payload));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "match arm at offset 10: is named by no node"))
        << listing(messages);
    EXPECT_TRUE(reported(messages, "payload pattern at offset 10: is named by no node"))
        << listing(messages);
}

// `const c = match x { }`: a list of arms beyond its pool.
TEST(SyntaxSupportControlFlow, AnArmListBeyondItsPoolIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("const c = match x { }");
    nex::SyntaxTree tree{fixture.id};
    const nex::ExprId scrutinee = add_name(tree, fixture.id, 16, 17);
    const nex::ExprId match = add_expr(
        tree, 10, 21,
        nex::Match{.scrutinee = scrutinee, .arms = nex::ArmListId{.first = 3, .count = 1}});
    add_const(tree, 21, match);
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "Match #1 at offset 10: names a list beyond the storage of its kind"))
        << listing(messages);
}

TEST(SyntaxTree, ACallArgumentRefusesAnIdItsMarkerBitsWouldCut) {
    constexpr nex::ExprId kLast{.index = (std::uint32_t{1} << 30U) - 1U};
    constexpr nex::ExprId kPast{.index = std::uint32_t{1} << 30U};

    static_assert(nex::CallArg::holds(kLast));
    static_assert(!nex::CallArg::holds(kPast));
    EXPECT_EQ(nex::CallArg(kLast, nex::ArgMarker::take).value().index, kLast.index);
}

}  // namespace
