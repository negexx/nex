// The test support of the syntax tree (slice 3, step 4b): the dump, the validators, the digest and
// the command nex_syntax_dump. Each validator rule is shown twice: a planted fault (a tree built
// by hand with the public add functions) that the rule must report, and a control that it must
// accept. The stress shapes (a 255-level nesting, a file of 10,000 items) run through the iterative
// validator and digest only, never the indented dump.
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"
#include "syntax_dump.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

// ----- Helpers -----

[[nodiscard]] nex::Span span_in(nex::FileId file, std::uint32_t begin, std::uint32_t end) noexcept {
    return nex::Span{.file = file, .begin = begin, .end = end};
}

// The spans of one alias of the form `type T = u8`, which add_alias builds.
struct AliasSpans {
    nex::Span alias;
    nex::Span name;
    nex::Span type;
    nex::Span segment;
};

// The alias of "type T = u8": offsets 0 to 11, with T at 5 and u8 at 9.
[[nodiscard]] AliasSpans standard_alias(nex::FileId file) noexcept {
    return AliasSpans{.alias = span_in(file, 0, 11),
                      .name = span_in(file, 5, 6),
                      .type = span_in(file, 9, 11),
                      .segment = span_in(file, 9, 11)};
}

// Adds the NamedType u8 with the span, its path being one segment of the same span.
[[nodiscard]] nex::TypeId add_u8(nex::SyntaxTree& tree, nex::Span span, nex::Span segment) {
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
    return nex_test::validate_syntax(tree, text, tokens);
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
[[nodiscard]] bool reported(const std::vector<std::string>& messages, std::string_view part) {
    return std::ranges::any_of(
        messages, [part](const std::string& message) { return message.contains(part); });
}

// Every message, one per line, for a failure.
[[nodiscard]] std::string listing(const std::vector<std::string>& messages) {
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
    const nex_test::Parsed parsed = nex_test::parse_checked("type T = $");
    const std::string text = nex_test::dump_diagnostics(
        parsed.result.diagnostics, parsed.fixture.map.text(parsed.fixture.id).value());
    EXPECT_TRUE(text.starts_with("NX0101 error 9..10")) << text;
    EXPECT_TRUE(text.contains("NX0102 error 9..10")) << text;
}

// ----- The validator: every parse is valid -----

TEST(SyntaxSupport, EveryParseOfTheProgramsBelowIsValid) {
    const std::vector<std::string> programs{
        "",
        "import a.b",
        "pub import version.{version}\npub import decoder",
        "type T = Option<u8>= 1",
        "type T = $",
        "type T = \"\\q\"",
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
    spans.alias = span_in(fixture.id, 0, 20);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "TypeAlias #0 at offset 20: its end is past the end of the file"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedOverlapBetweenSiblingsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_alias(tree, standard_alias(fixture.id)));
    tree.add_item(add_alias(tree, AliasSpans{.alias = span_in(fixture.id, 5, 11),
                                             .name = span_in(fixture.id, 5, 6),
                                             .type = span_in(fixture.id, 9, 11),
                                             .segment = span_in(fixture.id, 9, 11)}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages,
                         "TypeAlias #1 at offset 5: starts before the previous sibling ends at 11"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedChildOutsideItsParentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 0, 8);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "NamedType #0 at offset 9: lies outside its parent TypeAlias #0"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedNonBoundarySpanIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 0, 10);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 10: its end is inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedUnreachableNodeIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree = alias_tree(fixture, standard_alias(fixture.id));
    static_cast<void>(add_u8(tree, span_in(fixture.id, 9, 11), span_in(fixture.id, 9, 11)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #1 at offset 9: is not reachable from items()"))
        << listing(messages);
    EXPECT_TRUE(reported(messages, "type count mismatch: 2 in the tree, 1 reached from items()"))
        << listing(messages);
}

TEST(SyntaxSupport, PlantedNodeReachableTwiceIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId shared = add_u8(tree, span_in(fixture.id, 9, 11), span_in(fixture.id, 9, 11));
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = shared}}));
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 5, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = shared}}));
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
    static_cast<void>(
        tree.add(nex::DeclNode{.span = span_in(fixture.id, 0, 11), .data = nex::ErrorDecl{}}));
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
        spans.alias = span_in(fixture.id, 0, 13);
        const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
        EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 13: its end is inside a token"))
            << "for " << text << "\n"
            << listing(messages);
    }
}

TEST(SyntaxSupport, AnEndOneByteIntoAGreaterEqualThatNoTypeArgumentListClosesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 >= 1");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 0, 13);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "TypeAlias #0 at offset 13: its end is one byte into a >=, and no type"))
        << listing(messages);
}

TEST(SyntaxSupport, ABeginOneByteIntoAGreaterEqualIsReportedForANodeThatIsNotAnError) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 >= 1");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 0, 14);
    spans.type = span_in(fixture.id, 13, 14);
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
    tree.add_item(
        tree.add(nex::DeclNode{.span = span_in(fixture.id, 13, 16), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages,
                         "ErrorDecl #0 at offset 13: its begin is one byte into a >=, and no type "
                         "with type arguments ends there"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorNodeBeginningInsideAnEqualEqualIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 == 1");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(
        tree.add(nex::DeclNode{.span = span_in(fixture.id, 13, 16), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ErrorDecl #0 at offset 13: its begin is inside a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorNodeCoveringNoBytesIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(
        tree.add(nex::DeclNode{.span = span_in(fixture.id, 11, 11), .data = nex::ErrorDecl{}}));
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
        nex::TypeNode{.span = span_in(fixture.id, 9, 11),
                      .data = nex::NamedType{
                          .path = nex::Path{.segments = nex::SegmentListId{.first = 0, .count = 5}},
                          .type_args = {}}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: names a list beyond the storage"))
        << listing(messages);
}

TEST(SyntaxSupport, AChildIdNamingNoNodeIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(tree.add(nex::DeclNode{.span = span_in(fixture.id, 0, 11),
                                         .data = nex::TypeAlias{.pub = false,
                                                                .name = span_in(fixture.id, 5, 6),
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

TEST(SyntaxSupport, AFileOfAnotherRevisionIsReportedForASpan) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias.file = nex::FileId{.index = 9, .revision = 1};
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 0: its file is another file"))
        << listing(messages);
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
         {"type T = $", "type T = \"\\q\"", "type T = Option<u8>= 1", "type T = u8 // x\xFF\n"}) {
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
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / "nex_syntax_support_no_such_file.nex";
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(nex_test::dump_file(file, out, err), 1);
    EXPECT_TRUE(out.str().empty());
    EXPECT_TRUE(err.str().contains("nex_syntax_support_no_such_file.nex")) << err.str();
}

// ----- Review: the edges of node spans (M1) -----

// An import of one segment: `import <name>`, the item at span and its name at name.
[[nodiscard]] nex::DeclId add_import(nex::SyntaxTree& tree, nex::Span span, nex::Span name) {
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
    tree.add_item(add_import(tree, span_in(fixture.id, 0, 10), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, span_in(fixture.id, 11, 19), span_in(fixture.id, 18, 19)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 10: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemEndingWithTheLineBreakIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a\nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, span_in(fixture.id, 0, 9), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, span_in(fixture.id, 9, 17), span_in(fixture.id, 16, 17)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 9: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemEndingAtACommentsStartIsReported) {
    // The comment is inside the span: the item runs up to the line break after it.
    const nex_test::Fixture fixture = nex_test::make_fixture("import a // c\nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, span_in(fixture.id, 0, 13), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, span_in(fixture.id, 14, 22), span_in(fixture.id, 21, 22)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 13: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemBeginningAtACommentsEndIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a // c\nimport b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, span_in(fixture.id, 0, 8), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, span_in(fixture.id, 13, 22), span_in(fixture.id, 21, 22)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "ImportDecl #1 at offset 13: its begin is not the begin of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemEndingAtTheNextTokensBeginIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import a import b");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, span_in(fixture.id, 0, 9), span_in(fixture.id, 7, 8)));
    tree.add_item(add_import(tree, span_in(fixture.id, 9, 17), span_in(fixture.id, 16, 17)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 9: its end is not the end of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnItemBeginningInsideACommentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("/* c */import a");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, span_in(fixture.id, 3, 15), span_in(fixture.id, 14, 15)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(
        reported(messages, "ImportDecl #0 at offset 3: its begin is not the begin of a token"))
        << listing(messages);
}

TEST(SyntaxSupport, AnAliasNameSpanningMoreThanOneTokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.name = span_in(fixture.id, 5, 11);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "name at offset 5: is not exactly one identifier token"))
        << listing(messages);
}

// ----- Review: the gaps of the first review -----

TEST(SyntaxSupport, ABeginAfterItsEndIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 9, 5);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(reported(messages, "TypeAlias #0 at offset 9: its begin is after its end"))
        << listing(messages);
}

TEST(SyntaxSupport, ABeginPastTheEndOfTheTextIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 20, 25);
    const std::vector<std::string> messages = messages_of(fixture, alias_tree(fixture, spans));
    EXPECT_TRUE(
        reported(messages, "TypeAlias #0 at offset 20: its begin is past the end of the file"))
        << listing(messages);
}

TEST(SyntaxSupport, ANodeBeginningInsideATokenIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    AliasSpans spans = standard_alias(fixture.id);
    spans.alias = span_in(fixture.id, 2, 11);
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
        .span = span_in(fixture.id, 16, 18),
        .data = nex::NamedType{.path = nex::Path{.segments = shared_list}, .type_args = {}}});
    const nex::TypeId second = tree.add(nex::TypeNode{
        .span = span_in(fixture.id, 20, 22),
        .data = nex::NamedType{.path = nex::Path{.segments = shared_list}, .type_args = {}}});
    const std::vector<nex::TypeId> args{first, second};
    const std::vector<nex::Span> option_segment{span_in(fixture.id, 9, 15)};
    const nex::TypeId option = tree.add(nex::TypeNode{
        .span = span_in(fixture.id, 9, 23),
        .data = nex::NamedType{
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(option_segment)},
            .type_args = tree.add_list<nex::TypeArgKind>(args)}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 23),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = option}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "shares a list element with another node")) << listing(messages);
}

TEST(SyntaxSupport, AListBeyondItsStorageForTypeArgumentsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = tree.add(nex::TypeNode{
        .span = span_in(fixture.id, 9, 11),
        .data = nex::NamedType{
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(
                                  std::vector<nex::Span>{span_in(fixture.id, 9, 11)})},
            .type_args = nex::TypeListId{.first = 5, .count = 1}}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: names a list beyond the storage"))
        << listing(messages);
}

TEST(SyntaxSupport, AListBeyondItsStorageForImportItemsIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import m.{x}");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 7, 8)};
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 12),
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
    const nex::TypeId type = add_u8(tree, span_in(fixture.id, 9, 11), span_in(fixture.id, 9, 11));
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = type}}));
    const std::vector<nex::TypeId> orphan{type};
    static_cast<void>(tree.add_list<nex::TypeArgKind>(orphan));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "type argument at offset 9: is named by no node"))
        << listing(messages);
}

TEST(SyntaxSupport, AnOrphanImportItemIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import m.{x}");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(add_import(tree, span_in(fixture.id, 0, 12), span_in(fixture.id, 7, 8)));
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
    const nex::TypeId type = add_u8(tree, span_in(fixture.id, 0, 11), span_in(fixture.id, 9, 11));
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 5, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = type}}));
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
    const nex::TypeId late = add_u8(tree, span_in(fixture.id, 20, 22), span_in(fixture.id, 20, 22));
    const nex::TypeId early =
        add_u8(tree, span_in(fixture.id, 16, 18), span_in(fixture.id, 16, 18));
    const std::vector<nex::TypeId> args{late, early};
    const std::vector<nex::Span> option_segment{span_in(fixture.id, 9, 15)};
    const nex::TypeId option = tree.add(nex::TypeNode{
        .span = span_in(fixture.id, 9, 23),
        .data = nex::NamedType{
            .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(option_segment)},
            .type_args = tree.add_list<nex::TypeArgKind>(args)}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 23),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = option}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #1 at offset 16: starts before the previous sibling "
                                   "ends at 22"))
        << listing(messages);
}

TEST(SyntaxSupport, APathWithNoSegmentIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8");
    nex::SyntaxTree tree{fixture.id};
    const nex::TypeId type = tree.add(
        nex::TypeNode{.span = span_in(fixture.id, 9, 11),
                      .data = nex::NamedType{.path = nex::Path{.segments = nex::SegmentListId{}},
                                             .type_args = {}}});
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(fixture.id, 0, 11),
        .data = nex::TypeAlias{.pub = false, .name = span_in(fixture.id, 5, 6), .type = type}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "NamedType #0 at offset 9: has no path segment"))
        << listing(messages);
}

TEST(SyntaxSupport, AnImportListWithNoItemIsReported) {
    const nex_test::Fixture fixture = nex_test::make_fixture("import m.{}");
    nex::SyntaxTree tree{fixture.id};
    const std::vector<nex::Span> segments{span_in(fixture.id, 7, 8)};
    tree.add_item(tree.add(
        nex::DeclNode{.span = span_in(fixture.id, 0, 11),
                      .data = nex::ImportDecl{
                          .pub = false,
                          .path = nex::Path{.segments = tree.add_list<nex::SegmentKind>(segments)},
                          .tail = nex::ImportList{.items = nex::ImportItemListId{}}}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ImportDecl #0 at offset 0: has no import item"))
        << listing(messages);
}

TEST(SyntaxSupport, AnErrorDeclThatIsNotTheLastItemIsReported) {
    // The parser stops at the first error, so the error declaration is the last item.
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8\nimport a");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(
        tree.add(nex::DeclNode{.span = span_in(fixture.id, 0, 11), .data = nex::ErrorDecl{}}));
    tree.add_item(add_import(tree, span_in(fixture.id, 12, 20), span_in(fixture.id, 19, 20)));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(reported(messages, "ErrorDecl #0 at offset 0: is not the last item"))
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
                                                               token(nex::TokenKind::eof, 11, 11)}),
                         "token #1 starts before the previous token ends at 4"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::ident, 5, 5),
                                                               token(nex::TokenKind::eof, 11, 11)}),
                         "token #1 is empty"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::ident, 5, 6)}),
                         "the last token is not eof"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text,
                                                   std::vector{token(nex::TokenKind::kw_type, 0, 4),
                                                               token(nex::TokenKind::eof, 5, 5)}),
                         "the eof token is not at the end of the text (11 bytes)"));
    EXPECT_TRUE(reported(nex_test::validate_syntax(tree, text, std::span<const nex::Token>{}),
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
    const nex::TypeId type = add_u8(tree, span_in(file, 9, 11), span_in(file, 9, 11));
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(file, 0, 11),
        .data = nex::TypeAlias{.pub = pub, .name = span_in(file, 5, 6), .type = type}}));
    return nex::ParseResult{.tree = std::move(tree),
                            .diagnostics = std::move(diagnostics),
                            .lex_stats = {},
                            .parse_stats = {}};
}

// The result of a parse whose alias ends at offset 20, past the end of "type T = u8".
[[nodiscard]] nex::ParseResult planted_result(nex::FileId file) {
    nex::SyntaxTree tree{file};
    const nex::TypeId type = add_u8(tree, span_in(file, 9, 11), span_in(file, 9, 11));
    tree.add_item(tree.add(nex::DeclNode{
        .span = span_in(file, 0, 20),
        .data = nex::TypeAlias{.pub = false, .name = span_in(file, 5, 6), .type = type}}));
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

}  // namespace
