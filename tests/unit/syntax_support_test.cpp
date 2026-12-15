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

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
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

TEST(SyntaxSupport, AnErrorNodeMayBeginOneByteIntoAGreaterEqual) {
    const nex_test::Fixture fixture = nex_test::make_fixture("type T = u8 >= 1");
    nex::SyntaxTree tree{fixture.id};
    tree.add_item(
        tree.add(nex::DeclNode{.span = span_in(fixture.id, 13, 16), .data = nex::ErrorDecl{}}));
    const std::vector<std::string> messages = messages_of(fixture, tree);
    EXPECT_TRUE(messages.empty()) << listing(messages);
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

TEST(SyntaxSupport, DumpFileWritesTheDumpOfTheFileAndReturnsZero) {
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / "nex_syntax_support_test.nex";
    {
        std::ofstream out{file, std::ios::binary};
        out << "type T = u8";
    }
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(nex_test::dump_file(file, out, err), 0);
    const nex_test::Parsed parsed = nex_test::parse_checked("type T = u8");
    EXPECT_EQ(out.str(), nex_test::dump(parsed.result.tree,
                                        parsed.fixture.map.text(parsed.fixture.id).value()));
    EXPECT_TRUE(err.str().empty());
    std::filesystem::remove(file);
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

}  // namespace
