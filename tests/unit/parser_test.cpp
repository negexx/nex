// The syntax tree and the parser core (slice 3, step 4a): items (imports and type aliases), types
// (named types with type arguments, array types with a length), the stub expressions of an array
// length, the first-error rule, the depth guard, the tree's ID rules and the operation counts.
// Every parse asserts through the tree accessors and the diagnostics. Rejected inputs are checked
// in LF and CR LF form, with and without a byte order mark, with code, offset and line.
#include "frontend/lexer.hpp"
#include "frontend/list_view.hpp"
#include "frontend/parser.hpp"
#include "frontend/parser_depth.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "frontend/token.hpp"
#include "frontend/tree_storage.hpp"
#include "parse_fixture.hpp"
#include "source_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"
#include "syntax_check.hpp"

#include <gtest/gtest.h>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {

using nex::DeclId;
using nex::ExprId;
using nex::PatternId;
using nex::StmtId;
using nex::TypeId;

// The IDs of the five categories are distinct types: one cannot stand for another, and an index
// does not convert to an ID by accident.
static_assert(!std::is_convertible_v<DeclId, ExprId>);
static_assert(!std::is_convertible_v<TypeId, ExprId>);
static_assert(!std::is_convertible_v<StmtId, PatternId>);
static_assert(!std::is_convertible_v<std::uint32_t, DeclId>);
static_assert(DeclId{1} < DeclId{2});
static_assert(DeclId{2} == DeclId{2});

// Every parse of this file goes through parse_checked (parse_fixture.hpp): the parse is repeated,
// and the tree and the diagnostics are validated.
using nex_test::parse_checked;
using nex_test::Parsed;

[[nodiscard]] const nex::SyntaxTree& tree_of(const Parsed& parsed) { return parsed.result.tree; }

[[nodiscard]] std::string spelling(const Parsed& parsed, nex::Span span) {
    const std::string_view text = parsed.fixture.map.text(parsed.fixture.id).value();
    return std::string{text.substr(span.begin, span.end - span.begin)};
}

[[nodiscard]] std::string spelling(const Parsed& parsed, nex::LocalSpan span) {
    return spelling(parsed, tree_of(parsed).span(span));
}

[[nodiscard]] std::string path_text(const Parsed& parsed, const nex::Path& path) {
    std::string joined;
    for (const nex::Span segment : tree_of(parsed).list(path.segments)) {
        joined += joined.empty() ? "" : ".";
        joined += spelling(parsed, segment);
    }
    return joined;
}

[[nodiscard]] std::uint64_t line_of(const Parsed& parsed, std::uint32_t offset) {
    return parsed.fixture.map.locate(parsed.fixture.id, offset).value().line;
}

[[nodiscard]] nex::Span span_of(const nex::Diagnostic& diagnostic) {
    return std::get<nex::Span>(diagnostic.primary);
}

[[nodiscard]] const nex::DeclNode& item_at(const Parsed& parsed, std::size_t index) {
    return tree_of(parsed).decl(tree_of(parsed).items()[index]);
}

template <typename Alternative>
[[nodiscard]] const Alternative& item_as(const Parsed& parsed, std::size_t index) {
    return std::get<Alternative>(item_at(parsed, index).data);
}

[[nodiscard]] bool is_error_decl(const nex::DeclNode& node) {
    return std::holds_alternative<nex::ErrorDecl>(node.data);
}

// A type as text with one canonical spacing, from its structure and not from the source spacing.
// Iterative on purpose: a test walker needs no recursion suppression. The work stack holds what is
// still to be written, the next piece last.
[[nodiscard]] std::string describe_type(const Parsed& parsed, TypeId root) {
    using Work = std::variant<TypeId, std::string>;
    std::vector<Work> stack;
    stack.emplace_back(root);
    std::string out;
    while (!stack.empty()) {
        const Work work = std::move(stack.back());
        stack.pop_back();
        if (const auto* text = std::get_if<std::string>(&work)) {
            out += *text;
            continue;
        }
        const nex::TypeNode& node = tree_of(parsed).type(std::get<TypeId>(work));
        if (const auto* named = std::get_if<nex::NamedType>(&node.data)) {
            out += path_text(parsed, named->path);
            const std::span<const TypeId> arguments = tree_of(parsed).list(named->type_args);
            if (!arguments.empty()) {
                out += '<';
                stack.emplace_back(std::string{">"});
                for (std::size_t index = arguments.size(); index > 0; --index) {
                    stack.emplace_back(arguments[index - 1]);
                    if (index > 1) {
                        stack.emplace_back(std::string{", "});
                    }
                }
            }
        } else if (const auto* array = std::get_if<nex::ArrayType>(&node.data)) {
            const nex::ExprNode& length = tree_of(parsed).expr(array->length);
            out += '[';
            stack.emplace_back(std::string{"]"});
            stack.emplace_back("; " + spelling(parsed, length.span));
            stack.emplace_back(array->element);
        } else {
            out += "<error>";
        }
    }
    return out;
}

// The text of a file whose only item is `type T = <type_text>`, parsed, with that item's type.
struct OneAlias {
    Parsed parsed;
    TypeId type;
};

[[nodiscard]] OneAlias parse_alias(std::string_view type_text) {
    Parsed parsed = parse_checked(std::format("type T = {}", type_text));
    EXPECT_TRUE(parsed.result.diagnostics.empty()) << type_text;
    EXPECT_EQ(tree_of(parsed).items().size(), 1U) << type_text;
    const auto& alias = item_as<nex::TypeAlias>(parsed, 0);
    const TypeId type = alias.type;
    return OneAlias{.parsed = std::move(parsed), .type = type};
}

// The line break and byte order mark variants of one source. The sources of the tables are written
// with LF and no BOM, and an offset in them is turned into the offset in each variant.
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

constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";

[[nodiscard]] std::string with_variant(std::string_view lf, Variant variant) {
    std::string text;
    if (variant.bom) {
        text += kByteOrderMark;
    }
    for (const char character : lf) {
        if (character == '\n' && variant.crlf) {
            text += '\r';
        }
        text += character;
    }
    return text;
}

// The offset that lf_offset of the LF source has in the variant. An LF turned into CR LF moves
// everything after its CR one byte on, and a line break token starts at the CR.
[[nodiscard]] std::uint32_t offset_in(std::string_view lf, std::size_t lf_offset, Variant variant) {
    std::size_t shifted = lf_offset + (variant.bom ? kByteOrderMark.size() : 0U);
    if (variant.crlf) {
        shifted += static_cast<std::size_t>(std::ranges::count(lf.substr(0, lf_offset), '\n'));
    }
    return static_cast<std::uint32_t>(shifted);
}

// The offset of needle in source, plus extra. An empty needle is the end of the source.
[[nodiscard]] std::size_t where(std::string_view source, std::string_view needle,
                                std::size_t extra = 0) {
    if (needle.empty()) {
        return source.size();
    }
    const std::size_t found = source.find(needle);
    EXPECT_NE(found, std::string_view::npos) << needle;
    return found + extra;
}

struct Rejected {
    std::string_view name;
    std::string source;
    // Offset of the first token that cannot continue the parse, in the LF form of the source.
    std::size_t offset;
    std::uint64_t line;
    // Items that are fine before the error declaration.
    std::size_t good_items;
    // The items after the first error declaration: the parse goes on after it (step 10b). They are
    // fine, or error declarations of their own that the diagnostics below count.
    std::size_t trailing_items = 0;
    // The syntax diagnostics, the first of which is at the offset of the row.
    std::size_t diagnostics = 1;
    // The offset in the LF form just past the first diagnostic, when the row pins its end too. A
    // line break token that ends there is one byte longer in the CR LF form.
    std::optional<std::size_t> end = std::nullopt;
};

// The end of the diagnostic, when the row pins it.
void expect_end_of_row(const nex::Diagnostic& diagnostic, const Rejected& row, Variant variant) {
    if (row.end.has_value()) {
        EXPECT_EQ(span_of(diagnostic).end, offset_in(row.source, *row.end, variant));
    }
}

// The diagnostics of a rejected source: the first is NX0102 at the offset of the row, on the line
// of the row.
void expect_rejection_diagnostic(const Parsed& parsed, const Rejected& row, Variant variant) {
    ASSERT_EQ(parsed.result.diagnostics.size(), row.diagnostics);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kUnexpectedToken);
    EXPECT_EQ(diagnostic.severity, nex::Severity::error);
    EXPECT_EQ(span_of(diagnostic).file, parsed.fixture.id);
    EXPECT_EQ(span_of(diagnostic).begin, offset_in(row.source, row.offset, variant));
    expect_end_of_row(diagnostic, row, variant);
}

// The tree of a rejected source: the good items, one error declaration, and the items after it.
void expect_rejection_tree(const Parsed& parsed, const Rejected& row) {
    ASSERT_EQ(tree_of(parsed).items().size(), row.good_items + 1 + row.trailing_items);
    EXPECT_TRUE(is_error_decl(item_at(parsed, row.good_items)));
    EXPECT_GT(parsed.result.parse_stats.tokens_skipped, 0U);
}

void expect_rejected(const Rejected& row) {
    for (const Variant variant : kVariants) {
        SCOPED_TRACE(std::format("{} crlf={} bom={}", row.name, variant.crlf, variant.bom));
        const Parsed parsed = parse_checked(with_variant(row.source, variant));
        expect_rejection_diagnostic(parsed, row, variant);
        EXPECT_EQ(line_of(parsed, span_of(parsed.result.diagnostics.front()).begin), row.line);
        expect_rejection_tree(parsed, row);
    }
}

// ----- Empty files -----

TEST(Parser, EmptyFileHasNoItemsAndNoDiagnostics) {
    const Parsed parsed = parse_checked("");
    EXPECT_TRUE(tree_of(parsed).items().empty());
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(tree_of(parsed).file(), parsed.fixture.id);
}

TEST(Parser, OnlyCommentsAndBlankLinesHaveNoItems) {
    for (const std::string_view text :
         {"// one\n", "/* block\n   spanning lines */\n\n", "/// doc\n//! also\n\n\n   \t\n",
          "\n\n\n", "   ", "\xEF\xBB\xBF", "\xEF\xBB\xBF// only a comment\r\n"}) {
        SCOPED_TRACE(std::string{text});
        const Parsed parsed = parse_checked(std::string{text});
        EXPECT_TRUE(tree_of(parsed).items().empty());
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
    }
}

// ----- Imports -----

TEST(Parser, ImportOfAPath) {
    const Parsed parsed = parse_checked("import a.b");
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const nex::DeclNode& node = item_at(parsed, 0);
    EXPECT_EQ(tree_of(parsed).span(node.span).file, parsed.fixture.id);
    EXPECT_EQ(node.span.begin, 0U);
    EXPECT_EQ(node.span.end, 10U);
    const auto& import = std::get<nex::ImportDecl>(node.data);
    EXPECT_FALSE(import.pub);
    EXPECT_EQ(path_text(parsed, import.path), "a.b");
    const auto segments = tree_of(parsed).list(import.path.segments);
    ASSERT_EQ(segments.size(), 2U);
    EXPECT_EQ(segments[1].begin, 9U);
    EXPECT_TRUE(std::holds_alternative<nex::ImportPlain>(import.tail));
}

TEST(Parser, ImportWithAnAlias) {
    const Parsed parsed = parse_checked("import records as rec\n");
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const auto& import = item_as<nex::ImportDecl>(parsed, 0);
    EXPECT_EQ(path_text(parsed, import.path), "records");
    const auto* alias = std::get_if<nex::ImportAlias>(&import.tail);
    ASSERT_NE(alias, nullptr);
    EXPECT_EQ(spelling(parsed, alias->name), "rec");
    // The item ends with its last token and not with the line break.
    EXPECT_EQ(spelling(parsed, item_at(parsed, 0).span), "import records as rec");
}

TEST(Parser, ImportWithAListOfNames) {
    const Parsed parsed = parse_checked("import std.fs.{File, IoError}");
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const auto& import = item_as<nex::ImportDecl>(parsed, 0);
    EXPECT_EQ(path_text(parsed, import.path), "std.fs");
    const auto* list = std::get_if<nex::ImportList>(&import.tail);
    ASSERT_NE(list, nullptr);
    const auto items = tree_of(parsed).list(list->items);
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(spelling(parsed, items[0].name), "File");
    EXPECT_FALSE(items[0].alias.has_value());
    EXPECT_EQ(spelling(parsed, items[1].name), "IoError");
    EXPECT_EQ(spelling(parsed, item_at(parsed, 0).span), "import std.fs.{File, IoError}");
}

TEST(Parser, ImportListWithAliasesAndATrailingComma) {
    const Parsed parsed =
        parse_checked("import m.{x, y as z,}\nimport records.{version as current}");
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const auto& first = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 0).tail);
    const auto first_items = tree_of(parsed).list(first.items);
    ASSERT_EQ(first_items.size(), 2U);
    EXPECT_EQ(spelling(parsed, first_items[0].name), "x");
    EXPECT_FALSE(first_items[0].alias.has_value());
    EXPECT_EQ(spelling(parsed, first_items[1].name), "y");
    const std::optional<nex::Span> alias_of_y = first_items[1].alias;
    ASSERT_TRUE(alias_of_y.has_value());
    EXPECT_EQ(spelling(parsed, *alias_of_y), "z");
    EXPECT_EQ(spelling(parsed, item_at(parsed, 0).span), "import m.{x, y as z,}");
    const auto& second = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 1).tail);
    const auto second_items = tree_of(parsed).list(second.items);
    ASSERT_EQ(second_items.size(), 1U);
    EXPECT_EQ(spelling(parsed, second_items[0].name), "version");
    const std::optional<nex::Span> alias_of_version = second_items[0].alias;
    ASSERT_TRUE(alias_of_version.has_value());
    EXPECT_EQ(spelling(parsed, *alias_of_version), "current");
}

TEST(Parser, ImportListMayBreakAfterBracesAndCommas) {
    const Parsed parsed = parse_checked("import m.{\n    x,\n    y as z,\n}\n");
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const auto& list = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 0).tail);
    EXPECT_EQ(tree_of(parsed).list(list.items).size(), 2U);
}

TEST(Parser, PubImportIsPubAndItsSpanStartsAtPub) {
    const Parsed parsed = parse_checked("pub import version.{version}\npub import decoder");
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_TRUE(item_as<nex::ImportDecl>(parsed, 0).pub);
    EXPECT_EQ(spelling(parsed, item_at(parsed, 0).span), "pub import version.{version}");
    EXPECT_TRUE(item_as<nex::ImportDecl>(parsed, 1).pub);
    EXPECT_EQ(spelling(parsed, item_at(parsed, 1).span), "pub import decoder");
}

TEST(Parser, ItemsAreSeparatedByLineBreaksAndKeepSourceOrder) {
    const Parsed parsed =
        parse_checked("// first\nimport a\n\n/* between */\nimport b\r\nimport c.d // last\n");
    ASSERT_EQ(tree_of(parsed).items().size(), 3U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(path_text(parsed, item_as<nex::ImportDecl>(parsed, 0).path), "a");
    EXPECT_EQ(path_text(parsed, item_as<nex::ImportDecl>(parsed, 1).path), "b");
    EXPECT_EQ(path_text(parsed, item_as<nex::ImportDecl>(parsed, 2).path), "c.d");
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
}

TEST(Parser, TheImportPathStopsBeforeADotAndABrace) {
    const Parsed parsed = parse_checked("import a.b.{c}");
    const auto& import = item_as<nex::ImportDecl>(parsed, 0);
    EXPECT_EQ(path_text(parsed, import.path), "a.b");
    EXPECT_TRUE(std::holds_alternative<nex::ImportList>(import.tail));
}

TEST(Parser, EveryRejectedImportFormHasItsCodeOffsetAndLine) {
    const std::vector<Rejected> rows{
        {.name = "wildcard",
         .source = "import records.*\n",
         .offset = where("import records.*\n", "*"),
         .line = 1,
         .good_items = 0},
        {.name = "empty list",
         .source = "import records.{}\n",
         .offset = where("import records.{}\n", "}"),
         .line = 1,
         .good_items = 0},
        {.name = "alias and list",
         .source = "import records as rec.{version}\n",
         .offset = where("import records as rec.{version}\n", ".{"),
         .line = 1,
         .good_items = 1},
        {.name = "missing comma",
         .source = "import records.{a b}\n",
         .offset = where("import records.{a b}\n", "b}"),
         .line = 1,
         .good_items = 0},
        {.name = "statement at the top level",
         .source = "let x = 1\n",
         .offset = 0,
         .line = 1,
         .good_items = 0},
        {.name = "error on a later line",
         .source = "import a\nimport b.*\n",
         .offset = where("import a\nimport b.*\n", "*"),
         .line = 2,
         .good_items = 1},
        {.name = "line break between names of a list",
         .source = "import a.{\n    x\n    y\n}\n",
         .offset = where("import a.{\n    x\n    y\n}\n", "x\n", 1),
         .line = 2,
         .good_items = 0},
        {.name = "end of file after import",
         .source = "import",
         .offset = where("import", ""),
         .line = 1,
         .good_items = 0},
        {.name = "end of file on the last line",
         .source = "import a\nimport b as",
         .offset = where("import a\nimport b as", ""),
         .line = 2,
         .good_items = 1},
        {.name = "end of file after pub",
         .source = "import a\n\npub",
         .offset = where("import a\n\npub", ""),
         .line = 3,
         .good_items = 1},
        {.name = "end of file after a dot",
         .source = "import a.",
         .offset = where("import a.", ""),
         .line = 1,
         .good_items = 0},
        {.name = "two imports on one line",
         .source = "import a import b\n",
         .offset = where("import a import b\n", "import b"),
         .line = 1,
         .good_items = 1},
        {.name = "alias without a name",
         .source = "import a as\nimport b\n",
         .offset = where("import a as\nimport b\n", "as\n", 2),
         .line = 1,
         .good_items = 0,
         .trailing_items = 1},
        {.name = "keyword as a name",
         .source = "import type\n",
         .offset = where("import type\n", "type"),
         .line = 1,
         .good_items = 0},
        {.name = "pub before a statement",
         .source = "pub let x\n",
         .offset = where("pub let x\n", "let"),
         .line = 1,
         .good_items = 0},
        {.name = "list with only a comma",
         .source = "import a.{,}\n",
         .offset = where("import a.{,}\n", ","),
         .line = 1,
         .good_items = 0},
        {.name = "list with an empty slot",
         .source = "import a.{x,,}\n",
         .offset = where("import a.{x,,}\n", ",,", 1),
         .line = 1,
         .good_items = 0},
        {.name = "keyword as a later segment of an import path",
         .source = "import a.type\n",
         .offset = where("import a.type\n", "type"),
         .line = 1,
         .good_items = 0},
        {.name = "keyword as a list name",
         .source = "import a.{type}\n",
         .offset = where("import a.{type}\n", "type"),
         .line = 1,
         .good_items = 0},
        {.name = "keyword as a list alias",
         .source = "import a.{x as type}\n",
         .offset = where("import a.{x as type}\n", "type"),
         .line = 1,
         .good_items = 0},
        {.name = "keyword as a later segment of a type path",
         .source = "type T = a.fn\n",
         .offset = where("type T = a.fn\n", "fn"),
         .line = 1,
         .good_items = 0},
        {.name = "greater-equal after arguments at the end of the file",
         .source = "type T = Option<u8>=",
         .offset = where("type T = Option<u8>=", ">=", 1),
         .line = 1,
         .good_items = 1},
        {.name = "two type arguments with no comma",
         .source = "type T = T<A B>\n",
         .offset = where("type T = T<A B>\n", "B"),
         .line = 1,
         .good_items = 0},
        {.name = "error after comments and blank lines",
         .source = "// c\n\nimport a.*\n",
         .offset = where("// c\n\nimport a.*\n", "*"),
         .line = 3,
         .good_items = 0},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

TEST(Parser, ALineBreakThatCannotContinueIsTheOffendingTokenOnTheLineItEnds) {
    // as ends no continuation, so the break after it is an nl, and no production accepts it there.
    for (const Variant variant : kVariants) {
        const Parsed parsed = parse_checked(with_variant("import a as\nimport b\n", variant));
        ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
        const nex::Span span = span_of(parsed.result.diagnostics.front());
        // The nl spans its first line break: an LF, or a CR LF.
        EXPECT_EQ(spelling(parsed, span), variant.crlf ? "\r\n" : "\n");
        EXPECT_EQ(line_of(parsed, span.begin), 1U);
    }
}

TEST(Parser, AnEndOfFileErrorIsOnTheLineOfTheEnd) {
    const Parsed parsed = parse_checked("import a\nimport b as");
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Span span = span_of(parsed.result.diagnostics.front());
    const auto size = static_cast<std::uint32_t>(std::string_view{"import a\nimport b as"}.size());
    EXPECT_EQ(span.begin, size);
    EXPECT_EQ(span.end, size);
    EXPECT_EQ(line_of(parsed, span.begin), 2U);
}

TEST(Parser, ARejectedItemAfterPubIsSkippedFromThePub) {
    // The failed item starts at pub, so the error declaration does too, and its three tokens
    // (pub, let, x) are skipped, though the diagnostic is at the let.
    const Parsed parsed = parse_checked("pub let x\n");
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(span_of(parsed.result.diagnostics.front()).begin, 4U);
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    const nex::DeclNode& error = item_at(parsed, 0);
    EXPECT_TRUE(is_error_decl(error));
    EXPECT_EQ(error.span.begin, 0U);
    EXPECT_EQ(error.span.end, 9U);
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 3U);
}

TEST(Parser, TheMessageSaysWhatWasWantedAndWhatWasFound) {
    struct Row {
        std::string_view source;
        std::string_view message;
    };

    // The last diagnostic of each source is the syntax one. A malformed run is never quoted: its
    // bytes may not be valid UTF-8.
    constexpr std::array kRows{
        Row{.source = "let x", .message = "expected an item, found `let`"},
        Row{.source = "import", .message = "expected a name, found the end of the file"},
        Row{.source = "import a as\nimport b", .message = "expected a name, found a line break"},
        Row{.source = "type T = 5", .message = "expected a type, found a literal"},
        Row{.source = "type T = \"s\"", .message = "expected a type, found a literal"},
        Row{.source = "import a b",
            .message = "expected a line break or the end of the file, found a name"},
        Row{.source = "import a.{x y}", .message = "expected `,` or `}`, found a name"},
        Row{.source = "type T = V<a b>", .message = "expected `,` or `>`, found a name"},
        Row{.source = "type T = [u8, 1]", .message = "expected `;`, found `,`"},
    };
    for (const Row& row : kRows) {
        SCOPED_TRACE(std::string{row.source});
        const Parsed parsed = parse_checked(std::string{row.source});
        ASSERT_FALSE(parsed.result.diagnostics.empty());
        EXPECT_EQ(parsed.result.diagnostics.back().message, row.message);
    }
}

TEST(Parser, ALexicalErrorTokenWhereATypeIsWantedIsOneTypeAndTheLexicalDiagnosticAlone) {
    // The $ is a malformed token, which stands for one type: the alias is complete, with an
    // ErrorType, and the syntax makes no diagnostic of its own.
    const Parsed parsed = parse_checked("type T = $");
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics[0].code, nex::codes::kMalformedToken);
    EXPECT_EQ(span_of(parsed.result.diagnostics[0]).begin, 9U);
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    const auto& alias = item_as<nex::TypeAlias>(parsed, 0);
    EXPECT_TRUE(std::holds_alternative<nex::ErrorType>(tree_of(parsed).type(alias.type).data));
    EXPECT_EQ(spelling(parsed, tree_of(parsed).type(alias.type).span), "$");
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
}

// ----- Type aliases and types -----

TEST(Parser, TypeAliasOfANamedType) {
    const OneAlias alias = parse_alias("View<u8>");
    EXPECT_EQ(describe_type(alias.parsed, alias.type), "View<u8>");
    const auto& declaration = item_as<nex::TypeAlias>(alias.parsed, 0);
    EXPECT_FALSE(declaration.pub);
    EXPECT_EQ(spelling(alias.parsed, declaration.name), "T");
    EXPECT_EQ(spelling(alias.parsed, item_at(alias.parsed, 0).span), "type T = View<u8>");
}

TEST(Parser, PubTypeAlias) {
    const Parsed parsed = parse_checked("pub type Bytes = View<u8>\n");
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    const auto& alias = item_as<nex::TypeAlias>(parsed, 0);
    EXPECT_TRUE(alias.pub);
    EXPECT_EQ(spelling(parsed, alias.name), "Bytes");
    EXPECT_EQ(spelling(parsed, item_at(parsed, 0).span), "pub type Bytes = View<u8>");
}

TEST(Parser, EveryTypeFormOfTheReference) {
    struct Form {
        std::string_view source;
        std::string_view described;
    };

    constexpr std::array kForms{
        Form{.source = "View<u8>", .described = "View<u8>"},
        Form{.source = "ViewMut<f32>", .described = "ViewMut<f32>"},
        Form{.source = "[u8; 16]", .described = "[u8; 16]"},
        Form{.source = "[T; n]", .described = "[T; n]"},
        Form{.source = "Option<View<u8>>", .described = "Option<View<u8>>"},
        Form{.source = "Result<void, IoError>", .described = "Result<void, IoError>"},
        Form{.source = "fs.File", .described = "fs.File"},
        Form{.source = "u8", .described = "u8"},
        Form{.source = "[[u8; 2]; 3]", .described = "[[u8; 2]; 3]"},
        Form{.source = "[View<u8>; N]", .described = "[View<u8>; N]"},
        Form{.source = "Result<[u8; 4], a.b.E>", .described = "Result<[u8; 4], a.b.E>"},
        Form{.source = "A<B<C<D>>, E>", .described = "A<B<C<D>>, E>"},
        Form{.source = "Option  <  u8  >", .described = "Option<u8>"},
        Form{.source = "[ u8 ;\n 4\n ]", .described = "[u8; 4]"},
        Form{.source = "[T; 4.5]", .described = "[T; 4.5]"},
        Form{.source = "[T; \"x\"]", .described = "[T; \"x\"]"},
        Form{.source = "[T; true]", .described = "[T; true]"},
        Form{.source = "Result<\n    void,\n    IoError>", .described = "Result<void, IoError>"},
        Form{.source = "[Option<u8\n>; 4]", .described = "[Option<u8>; 4]"},
    };
    for (const Form& form : kForms) {
        SCOPED_TRACE(std::string{form.source});
        const OneAlias alias = parse_alias(form.source);
        EXPECT_EQ(describe_type(alias.parsed, alias.type), form.described);
    }
}

TEST(Parser, ATypeMayContinueOnTheNextLineAfterTheEquals) {
    const Parsed parsed = parse_checked("type T =\n    u8\ntype U = [u8; 4]\n");
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(tree_of(parsed).items().size(), 2U);
}

TEST(Parser, NamedTypeNodesCarryPathAndArgumentsAndTheirSpans) {
    const OneAlias alias = parse_alias("Option<fs.File>");
    const nex::TypeNode& node = tree_of(alias.parsed).type(alias.type);
    EXPECT_EQ(spelling(alias.parsed, node.span), "Option<fs.File>");
    const auto& named = std::get<nex::NamedType>(node.data);
    EXPECT_EQ(path_text(alias.parsed, named.path), "Option");
    const auto arguments = tree_of(alias.parsed).list(named.type_args);
    ASSERT_EQ(arguments.size(), 1U);
    const nex::TypeNode& argument = tree_of(alias.parsed).type(arguments[0]);
    EXPECT_EQ(spelling(alias.parsed, argument.span), "fs.File");
    // A type with no arguments has an empty list.
    const OneAlias plain = parse_alias("u8");
    const auto& plain_named = std::get<nex::NamedType>(tree_of(plain.parsed).type(plain.type).data);
    EXPECT_TRUE(tree_of(plain.parsed).list(plain_named.type_args).empty());
}

TEST(Parser, ArrayTypeNodesCarryElementAndLength) {
    const OneAlias alias = parse_alias("[u8; 16]");
    const nex::TypeNode& node = tree_of(alias.parsed).type(alias.type);
    EXPECT_EQ(spelling(alias.parsed, node.span), "[u8; 16]");
    const auto& array = std::get<nex::ArrayType>(node.data);
    EXPECT_EQ(spelling(alias.parsed, tree_of(alias.parsed).type(array.element).span), "u8");
    const nex::ExprNode& length = tree_of(alias.parsed).expr(array.length);
    EXPECT_EQ(spelling(alias.parsed, length.span), "16");
    const auto* literal = std::get_if<nex::Literal>(&length.data);
    ASSERT_NE(literal, nullptr);
    EXPECT_EQ(literal->kind, nex::LiteralKind::integer);
}

TEST(Parser, ArrayLengthStubReadsLiteralsAndPaths) {
    struct Case {
        std::string_view length;
        nex::LiteralKind kind;
    };

    for (const Case& row : {Case{.length = "4", .kind = nex::LiteralKind::integer},
                            Case{.length = "0x1F", .kind = nex::LiteralKind::integer},
                            Case{.length = "2.5", .kind = nex::LiteralKind::floating},
                            Case{.length = "\"s\"", .kind = nex::LiteralKind::string},
                            Case{.length = "true", .kind = nex::LiteralKind::boolean_true},
                            Case{.length = "false", .kind = nex::LiteralKind::boolean_false}}) {
        SCOPED_TRACE(std::string{row.length});
        const OneAlias alias = parse_alias(std::format("[u8; {}]", row.length));
        const auto& array = std::get<nex::ArrayType>(tree_of(alias.parsed).type(alias.type).data);
        const auto* literal =
            std::get_if<nex::Literal>(&tree_of(alias.parsed).expr(array.length).data);
        ASSERT_NE(literal, nullptr);
        EXPECT_EQ(literal->kind, row.kind);
    }
    const OneAlias named = parse_alias("[u8; config.size]");
    const auto& array = std::get<nex::ArrayType>(tree_of(named.parsed).type(named.type).data);
    const auto* path = std::get_if<nex::PathExpr>(&tree_of(named.parsed).expr(array.length).data);
    ASSERT_NE(path, nullptr);
    EXPECT_EQ(path_text(named.parsed, path->path), "config.size");
}

TEST(Parser, ChildrenAreCreatedBeforeTheirParents) {
    // Post-order creation: a child's ID is lower than its parent's, so a pass that goes through
    // the IDs in order sees children first.
    const OneAlias alias = parse_alias("Option<[u8; 4]>");
    const auto& named = std::get<nex::NamedType>(tree_of(alias.parsed).type(alias.type).data);
    const auto arguments = tree_of(alias.parsed).list(named.type_args);
    ASSERT_EQ(arguments.size(), 1U);
    EXPECT_LT(arguments[0], alias.type);
    const auto& array = std::get<nex::ArrayType>(tree_of(alias.parsed).type(arguments[0]).data);
    EXPECT_LT(array.element, arguments[0]);
    EXPECT_LT(alias.type.index, tree_of(alias.parsed).type_count());
    EXPECT_EQ(tree_of(alias.parsed).items().size(), 1U);
    EXPECT_EQ(tree_of(alias.parsed).decl_count(), 1U);
    EXPECT_EQ(tree_of(alias.parsed).type_count(), 3U);
    EXPECT_EQ(tree_of(alias.parsed).expr_count(), 1U);
}

TEST(Parser, EveryRejectedTypeFormHasItsCodeOffsetAndLine) {
    const std::vector<Rejected> rows{
        {.name = "empty argument list",
         .source = "type T = View<>\n",
         .offset = where("type T = View<>\n", "<>", 1),
         .line = 1,
         .good_items = 0},
        {.name = "array without a length",
         .source = "type T = [u8]\n",
         .offset = where("type T = [u8]\n", "]"),
         .line = 1,
         .good_items = 0},
        {.name = "array with an empty length",
         .source = "type T = [u8; ]\n",
         .offset = where("type T = [u8; ]\n", "]"),
         .line = 1,
         .good_items = 0},
        {.name = "unclosed argument list",
         .source = "type T = View<u8",
         .offset = where("type T = View<u8", ""),
         .line = 1,
         .good_items = 0},
        {.name = "tuple type",
         .source = "type T = (u8, u8)\n",
         .offset = where("type T = (u8, u8)\n", "("),
         .line = 1,
         .good_items = 0},
        {.name = "missing equals",
         .source = "type Bytes View<u8>\n",
         .offset = where("type Bytes View<u8>\n", "View"),
         .line = 1,
         .good_items = 0},
        {.name = "missing name",
         .source = "type = u8\n",
         .offset = where("type = u8\n", "="),
         .line = 1,
         .good_items = 0},
        {.name = "trailing comma in arguments",
         .source = "type T = Option<u8,>\n",
         .offset = where("type T = Option<u8,>\n", ",>", 1),
         .line = 1,
         .good_items = 0},
        {.name = "closing angle on its own line at the top level",
         .source = "type T = Result<void,\n    IoError\n>\n",
         .offset = where("type T = Result<void,\n    IoError\n>\n", "IoError\n", 7),
         .line = 2,
         .good_items = 0,
         .end = where("type T = Result<void,\n    IoError\n>\n", "IoError\n", 8)},
        {.name = "two types",
         .source = "type T = u8 u8\n",
         .offset = where("type T = u8 u8\n", "u8 u8", 3),
         .line = 1,
         .good_items = 1},
        {.name = "extra closing angle",
         .source = "type T = View<u8>>\n",
         .offset = where("type T = View<u8>>\n", ">>", 1),
         .line = 1,
         .good_items = 1},
        {.name = "unclosed array",
         .source = "type A = u8\ntype T = [u8; 4",
         .offset = where("type A = u8\ntype T = [u8; 4", ""),
         .line = 2,
         .good_items = 1},
        {.name = "missing semicolon in an array",
         .source = "type T = [u8, 4]\n",
         .offset = where("type T = [u8, 4]\n", ", 4"),
         .line = 1,
         .good_items = 0},
        {.name = "keyword as a type name",
         .source = "type T = fn\n",
         .offset = where("type T = fn\n", "fn"),
         .line = 1,
         .good_items = 0},
        {.name = "underscore as a type",
         .source = "type T = _\n",
         .offset = where("type T = _\n", "_"),
         .line = 1,
         .good_items = 0},
        {.name = "a dot with no name after it",
         .source = "type T = a.",
         .offset = where("type T = a.", ""),
         .line = 1,
         .good_items = 0},
    };
    for (const Rejected& row : rows) {
        expect_rejected(row);
    }
}

// ----- The rejected lines of the reference -----

// The text of the reference's block, comment and all: the > starts a line outside every bracket.
constexpr std::string_view kBrokenAlias =
    "type Bytes = View<u8             // rejected (NX0102): reported at this line. The break is "
    "an NL here, and > cannot follow an NL\n>\n";

TEST(Parser, TheClosingAngleOfTheReferenceOnItsOwnLineIsReportedAtTheLineThatItEnds) {
    const std::size_t line_break = where(kBrokenAlias, "\n");
    expect_rejected({.name = "the block of the reference",
                     .source = std::string{kBrokenAlias},
                     .offset = line_break,
                     .line = 1,
                     .good_items = 0,
                     .end = line_break + 1});
    expect_rejected({.name = "without its comment",
                     .source = "type Bytes = View<u8\n>\n",
                     .offset = where("type Bytes = View<u8\n>\n", "\n"),
                     .line = 1,
                     .good_items = 0,
                     .end = where("type Bytes = View<u8\n>\n", "\n", 1)});
}

// No diagnostic, and the one item is a function.
void expect_accepted_function(std::string_view source) {
    for (const Variant variant : kVariants) {
        SCOPED_TRACE(std::format("{} crlf={} bom={}", source, variant.crlf, variant.bom));
        const Parsed parsed = parse_checked(with_variant(source, variant));
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        ASSERT_EQ(tree_of(parsed).items().size(), 1U);
        EXPECT_TRUE(std::holds_alternative<nex::FnId>(item_at(parsed, 0).data));
        EXPECT_EQ(parsed.result.parse_stats.error_regions, 0U);
    }
}

// The other side of the same rule: inside ( the break is suppressed, so the > may start a line.
TEST(Parser, AClosingAngleThatStartsALineInsideParenthesesIsAccepted) {
    expect_accepted_function("fn f(x: View<u8\n>) { }\n");
    expect_accepted_function(
        "fn f(x: View<u8\n>) { }                         // accepted: the innermost open "
        "bracket is (, so the break is suppressed\n");
}

// A rejected statement or match arm of a function: the function stays, and the statement that is
// wrong is one recovery region.
struct RejectedInBody {
    std::string_view name;
    std::string source;
    // The first token that cannot continue the parse, in the LF form of the source.
    std::size_t offset;
    std::size_t end;
    std::uint64_t line;
};

// The one diagnostic of the row: its code, its range and its line.
void expect_body_diagnostic(const Parsed& parsed, const RejectedInBody& row, Variant variant) {
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kUnexpectedToken);
    EXPECT_EQ(span_of(diagnostic).begin, offset_in(row.source, row.offset, variant));
    EXPECT_EQ(span_of(diagnostic).end, offset_in(row.source, row.end, variant));
    EXPECT_EQ(line_of(parsed, span_of(diagnostic).begin), row.line);
}

// The function of the row stays, with one recovery region.
void expect_body_tree(const Parsed& parsed) {
    ASSERT_EQ(tree_of(parsed).items().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<nex::FnId>(item_at(parsed, 0).data));
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
}

void expect_rejected_in_body(const RejectedInBody& row) {
    for (const Variant variant : kVariants) {
        SCOPED_TRACE(std::format("{} crlf={} bom={}", row.name, variant.crlf, variant.bom));
        const Parsed parsed = parse_checked(with_variant(row.source, variant));
        expect_body_diagnostic(parsed, row, variant);
        expect_body_tree(parsed);
    }
}

// The row of a source whose first wrong token is `token`, the first one at or after `after`.
[[nodiscard]] RejectedInBody in_body(std::string_view name, std::string source,
                                     std::string_view after, std::string_view token,
                                     std::uint64_t line) {
    const std::size_t from = where(source, after) + after.size();
    const std::size_t offset = source.find(token, from);
    EXPECT_NE(offset, std::string::npos) << name;
    return RejectedInBody{.name = name,
                          .source = std::move(source),
                          .offset = offset,
                          .end = offset + token.size(),
                          .line = line};
}

TEST(Parser, TheMemberAccessLiteralsOfTheReferenceAreRejected) {
    // `1.` is 1 then ., and the break after the . is suppressed: the } cannot be its name.
    expect_rejected_in_body(
        in_body("dot and no name", "fn f() {\n    let x = 1.\n}\n", "1.\n", "}", 3));
    expect_rejected_in_body(
        in_body("dot and no name on one line", "fn f() { let x = 1. }\n", "1.", "}", 1));
    // `.5` is . then 5.
    expect_rejected_in_body(
        in_body("dot before a digit", "fn f() {\n    let y = .5\n}\n", "= .", "5", 2));
}

// In a match body a line that starts with . begins an arm, and this one has no =>. With an arm
// after it, the break that ends the line is the wrong token. As the last arm no break comes before
// the }, so the } is, on its own line.
TEST(Parser, ALineThatStartsWithADotInAMatchBodyIsAnArmWithoutAnArrow) {
    expect_rejected_in_body(in_body("with a following arm",
                                    "fn f() {\n    match x {\n        .a => foo\n            "
                                    ".bar()\n        .b => none\n    }\n}\n",
                                    ".bar()", "\n", 4));
    expect_rejected_in_body(in_body("as the last arm",
                                    "fn f() {\n    match x {\n        .a => foo\n            "
                                    ".bar()\n    }\n}\n",
                                    ".bar()\n", "}", 5));
}

TEST(Parser, ThePatternFormsThatTheReferenceLeavesOutAreRejected) {
    const auto arm = [](std::string_view pattern) {
        return std::format("fn f() {{\n    match r {{\n        {} => 1\n    }}\n}}\n", pattern);
    };
    expect_rejected_in_body(in_body("or-pattern", arm(".ok(data) | .none"), ".ok(data) ", "|", 3));
    expect_rejected_in_body(in_body("tuple", arm("(a, b)"), "match r {\n", "(", 3));
    expect_rejected_in_body(in_body("guard", arm(".ok(x) if x > 0"), ".ok(x) ", "if", 3));
    expect_rejected_in_body(in_body("list", arm("[first, ..rest]"), "match r {\n", "[", 3));
}

// ----- The split of >= -----

TEST(Parser, GreaterEqualAfterTypeArgumentsIsSplit) {
    // Option<u8>= is Option<u8> then =, so the parse fails at the = and not at the >=.
    expect_rejected({.name = "split",
                     .source = "type T = Option<u8>= 1\n",
                     .offset = where("type T = Option<u8>= 1\n", ">=", 1),
                     .line = 1,
                     .good_items = 1});
    expect_rejected({.name = "split on a later line",
                     .source = "type A = u8\ntype T = Option<u8>= 1\n",
                     .offset = where("type A = u8\ntype T = Option<u8>= 1\n", ">=", 1),
                     .line = 2,
                     .good_items = 2});
    expect_rejected({.name = "nested split",
                     .source = "type T = Option<Option<u8>>= 1\n",
                     .offset = where("type T = Option<Option<u8>>= 1\n", ">>=", 2),
                     .line = 1,
                     .good_items = 1});
}

TEST(Parser, TheSplitLeavesTheAliasEndingAfterTheGreaterSign) {
    const std::string source = "type T = Option<u8>= 1";
    const Parsed parsed = parse_checked(source);
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    const std::size_t greater_equal = source.find(">=");
    const nex::DeclNode& alias = item_at(parsed, 0);
    EXPECT_TRUE(std::holds_alternative<nex::TypeAlias>(alias.data));
    EXPECT_EQ(alias.span.end, greater_equal + 1);
    EXPECT_EQ(spelling(parsed, alias.span), "type T = Option<u8>");
    const nex::DeclNode& error = item_at(parsed, 1);
    EXPECT_TRUE(is_error_decl(error));
    // The error declaration starts where the alias ends, at the = that the split left, and runs to
    // the end of the last token.
    EXPECT_EQ(error.span.begin, greater_equal + 1);
    EXPECT_EQ(error.span.end, source.size());
    EXPECT_EQ(spelling(parsed, span_of(parsed.result.diagnostics.front())), "=");
    // The >= and the 1 are skipped: the > is part of the alias, so the token counts as skipped.
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 2U);
}

TEST(Parser, GreaterEqualOutsideTypeArgumentsIsNotSplit) {
    const Parsed parsed = parse_checked("type T = u8>= 1");
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Span span = span_of(parsed.result.diagnostics.front());
    EXPECT_EQ(spelling(parsed, span), ">=");
}

TEST(Parser, AGreaterEqualAfterAnArrayIsNotSplit) {
    const Parsed parsed = parse_checked("type T = [Option<u8>; 2]>= 1");
    // The array closes, then >= cannot continue: it is the offending token, whole.
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(spelling(parsed, span_of(parsed.result.diagnostics.front())), ">=");
}

// ----- An error is recovered from at the next item -----

TEST(Parser, AnErrorMakesTheItemOneErrorDeclarationAndTheNextItemIsParsed) {
    const std::string source = "import a.*\ntype T = u8\n";
    const Parsed parsed = parse_checked(source);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    const nex::DeclNode& error = item_at(parsed, 0);
    EXPECT_TRUE(is_error_decl(error));
    // From the first token of the failed item to the end of its last token.
    EXPECT_EQ(tree_of(parsed).span(error.span).file, parsed.fixture.id);
    EXPECT_EQ(error.span.begin, 0U);
    EXPECT_EQ(error.span.end, source.find('\n'));
    EXPECT_TRUE(std::holds_alternative<nex::TypeAlias>(item_at(parsed, 1).data));
    // import a . *: the line break before the item keyword `type` is the lexer's (ADR 0005, rule R)
    // and ends the region; it is not in the span and not counted.
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 4U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 1U);
}

TEST(Parser, AnErrorAfterGoodItemsKeepsThemAndStartsTheErrorAtTheBadItem) {
    const std::string source = "import a\ntype T = u8\nimport b.*\nimport c\n";
    const Parsed parsed = parse_checked(source);
    ASSERT_EQ(tree_of(parsed).items().size(), 4U);
    EXPECT_TRUE(std::holds_alternative<nex::ImportDecl>(item_at(parsed, 0).data));
    EXPECT_TRUE(std::holds_alternative<nex::TypeAlias>(item_at(parsed, 1).data));
    const nex::DeclNode& error = item_at(parsed, 2);
    EXPECT_TRUE(is_error_decl(error));
    EXPECT_EQ(error.span.begin, source.find("import b"));
    EXPECT_EQ(error.span.end, source.find("\nimport c"));
    EXPECT_TRUE(std::holds_alternative<nex::ImportDecl>(item_at(parsed, 3).data));
}

TEST(Parser, ABadSeparatorStartsTheErrorDeclarationAtTheOffendingToken) {
    const std::string source = "type A = u8 type B = u8\n";
    const Parsed parsed = parse_checked(source);
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    EXPECT_TRUE(std::holds_alternative<nex::TypeAlias>(item_at(parsed, 0).data));
    EXPECT_EQ(item_at(parsed, 0).span.end, source.find(" type B"));
    EXPECT_TRUE(is_error_decl(item_at(parsed, 1)));
    EXPECT_EQ(item_at(parsed, 1).span.begin, source.find("type B"));
    EXPECT_EQ(item_at(parsed, 1).span.end, source.size() - 1);
    // The error region is `type B = u8`: it starts at the offending token and ends at the line
    // break.
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 4U);
}

TEST(Parser, TheNodesOfAFailedItemAreRolledBackOutOfTheArenas) {
    // u8 was parsed before the length failed, and the failed item's nodes are gone: the tree holds
    // the error declaration and nothing else.
    const Parsed parsed = parse_checked("type T = [u8; ]\n");
    const nex::SyntaxTree& tree = tree_of(parsed);
    ASSERT_EQ(tree.items().size(), 1U);
    EXPECT_TRUE(is_error_decl(item_at(parsed, 0)));
    EXPECT_EQ(tree.items()[0], DeclId{.index = 0});
    EXPECT_EQ(tree.decl_count(), 1U);
    EXPECT_EQ(tree.type_count(), 0U);
    EXPECT_EQ(tree.expr_count(), 0U);
    EXPECT_EQ(tree.node_count(), 1U);
    // The work counter keeps what was created: the type u8 and the error declaration.
    EXPECT_EQ(parsed.result.parse_stats.nodes_created, 2U);
}

TEST(Parser, ARollbackKeepsTheEarlierItemsAndTheirNodes) {
    // Two good items (a declaration and a type each), then a failed item that made a type and an
    // expression before it failed, then the error declaration.
    const Parsed parsed = parse_checked("type A = u8\nimport b\ntype T = [Option<u8>; n");
    const nex::SyntaxTree& tree = tree_of(parsed);
    ASSERT_EQ(tree.items().size(), 3U);
    EXPECT_TRUE(is_error_decl(item_at(parsed, 2)));
    EXPECT_EQ(tree.items()[2], DeclId{.index = 2});
    EXPECT_EQ(tree.decl_count(), 3U);
    EXPECT_EQ(tree.type_count(), 1U);
    EXPECT_EQ(tree.expr_count(), 0U);
    EXPECT_EQ(describe_type(parsed, std::get<nex::TypeAlias>(item_at(parsed, 0).data).type), "u8");
    // Created: the three declarations, u8, then u8, Option<u8> and n of the failed item.
    EXPECT_EQ(parsed.result.parse_stats.nodes_created, 3U + 1U + 3U);
}

TEST(Parser, AnItemThatEndsBeforeAFailedSeparatorIsNotRolledBack) {
    // The alias is complete: only the token after it fails, so its nodes stay.
    const Parsed parsed = parse_checked("type T = Option<u8>= 1");
    const nex::SyntaxTree& tree = tree_of(parsed);
    ASSERT_EQ(tree.items().size(), 2U);
    EXPECT_EQ(tree.decl_count(), 2U);
    EXPECT_EQ(tree.type_count(), 2U);
    EXPECT_EQ(parsed.result.parse_stats.nodes_created, 4U);
}

TEST(Parser, ALexicalErrorInsideTheSkippedRegionIsStillReported) {
    // The $ is in the region of the item that starts it: its NX0101 is reported, and the syntax
    // makes no diagnostic at it.
    const Parsed parsed = parse_checked("import a.*\n$b\n");
    ASSERT_EQ(parsed.result.diagnostics.size(), 2U);
    EXPECT_EQ(parsed.result.diagnostics[0].code, nex::kUnexpectedToken);
    EXPECT_EQ(parsed.result.diagnostics[1].code, nex::codes::kMalformedToken);
}

TEST(Parser, LexicalAndSyntaxDiagnosticsAreMergedInOffsetOrder) {
    // The comment holds an ill-formed byte: NX0101 at offset 3, found first by the lexer, then the
    // syntax error at the let.
    const Parsed parsed = parse_checked("// \xFF\nlet x = 1\n");
    ASSERT_EQ(parsed.result.diagnostics.size(), 2U);
    EXPECT_EQ(parsed.result.diagnostics[0].code, nex::codes::kMalformedToken);
    EXPECT_EQ(span_of(parsed.result.diagnostics[0]).begin, 3U);
    EXPECT_EQ(parsed.result.diagnostics[1].code, nex::kUnexpectedToken);
    EXPECT_EQ(span_of(parsed.result.diagnostics[1]).begin, 5U);
}

TEST(Parser, ASyntaxErrorBeforeALexicalErrorComesFirst) {
    // The lexer finds the $ later in its pass, but it is later in the file, and the order is by
    // offset whichever component reported it.
    const Parsed parsed = parse_checked("let x\ntype T = u8 $\n");
    ASSERT_GE(parsed.result.diagnostics.size(), 2U);
    EXPECT_EQ(parsed.result.diagnostics[0].code, nex::kUnexpectedToken);
    EXPECT_EQ(parsed.result.diagnostics[1].code, nex::codes::kMalformedToken);
    EXPECT_LT(span_of(parsed.result.diagnostics[0]).begin,
              span_of(parsed.result.diagnostics[1]).begin);
}

TEST(Parser, ADiagnosticHasNoRelatedLocationsOrHelp) {
    const Parsed parsed = parse_checked("let x\n");
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_TRUE(diagnostic.related.empty());
    EXPECT_FALSE(diagnostic.help.has_value());
    EXPECT_FALSE(diagnostic.message.empty());
    EXPECT_TRUE(diagnostic.message.contains("let")) << diagnostic.message;
}

// ----- The depth guard -----

// The depth of a type is the number of types on its longest path from the whole type down to a
// leaf, the leaf included: each of them is one live call of the guarded function. The generators
// below make a type of the given depth: depth - 1 enclosing constructs around the leaf u8.
[[nodiscard]] std::string nested_arrays(std::size_t depth) {
    std::string text = "type T = ";
    text.append(depth - 1, '[');
    text += "u8";
    for (std::size_t level = 1; level < depth; ++level) {
        text += "; 1]";
    }
    return text;
}

[[nodiscard]] std::string nested_arguments(std::size_t depth) {
    std::string text = "type T = ";
    for (std::size_t level = 1; level < depth; ++level) {
        text += "Option<";
    }
    text += "u8";
    text.append(depth - 1, '>');
    return text;
}

// Arrays and argument lists alternate: array, Option<, array, Option<...
[[nodiscard]] std::string nested_mixed(std::size_t depth) {
    std::string text = "type T = ";
    std::string closers;
    for (std::size_t level = 1; level < depth; ++level) {
        if (level % 2 == 1) {
            text += '[';
            closers.insert(0, "; 1]");
        } else {
            text += "Option<";
            closers.insert(0, ">");
        }
    }
    return text + "u8" + closers;
}

void expect_nesting_diagnostic(const Parsed& parsed, std::size_t offset) {
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    const nex::Diagnostic& diagnostic = parsed.result.diagnostics.front();
    EXPECT_EQ(diagnostic.code, nex::kNestingTooDeep);
    EXPECT_EQ(diagnostic.severity, nex::Severity::error);
    EXPECT_EQ(span_of(diagnostic).begin, offset);
    EXPECT_EQ(line_of(parsed, span_of(diagnostic).begin), 1U);
}

void expect_depth_limit(std::string_view name, std::string_view at_limit,
                        std::string_view over_limit, std::size_t over_offset) {
    SCOPED_TRACE(std::string{name});
    const Parsed fine = parse_checked(std::string{at_limit});
    EXPECT_TRUE(fine.result.diagnostics.empty());
    ASSERT_EQ(tree_of(fine).items().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<nex::TypeAlias>(item_at(fine, 0).data));

    const Parsed deep = parse_checked(std::string{over_limit});
    expect_nesting_diagnostic(deep, over_offset);
    ASSERT_EQ(tree_of(deep).items().size(), 1U);
    EXPECT_TRUE(is_error_decl(item_at(deep, 0)));
}

TEST(ParserDepth, TheLimitIs256) { EXPECT_EQ(nex::kMaxDepth, 256U); }

TEST(ParserDepth, ArraysNestedTo256AreFineAnd257IsOneNestingError) {
    // The 257th type of the path is the leaf, after 256 [ that start at offsets 9 to 264: it is at
    // offset 9 + 256, and the diagnostic points at the token of the type that is too deep.
    expect_depth_limit("arrays", nested_arrays(256), nested_arrays(257), 9 + 256);
}

TEST(ParserDepth, ArgumentListsNestedTo256AreFineAnd257IsOneNestingError) {
    // Each enclosing level is "Option<", seven bytes, so the leaf is at 9 + 256 * 7.
    expect_depth_limit("arguments", nested_arguments(256), nested_arguments(257), 9 + (256 * 7));
}

TEST(ParserDepth, ArraysAndArgumentListsShareOneLimit) {
    // 256 enclosing levels alternate array and argument list, 128 of each, starting with an array.
    expect_depth_limit("mixed", nested_mixed(256), nested_mixed(257), 9 + (128 * 1) + (128 * 7));
}

TEST(ParserDepth, AHundredThousandLevelsGiveOneNestingErrorAndNoCrash) {
    for (const std::string& text : {nested_arrays(100000), nested_arguments(100000)}) {
        const Parsed parsed = parse_checked(text);
        ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
        EXPECT_EQ(parsed.result.diagnostics.front().code, nex::kNestingTooDeep);
        ASSERT_EQ(tree_of(parsed).items().size(), 1U);
        EXPECT_TRUE(is_error_decl(item_at(parsed, 0)));
    }
}

TEST(ParserDepth, TheGuardIsReleasedSoSiblingsAndLaterItemsMayBeAsDeep) {
    // Three items, each of depth 256.
    const std::string text =
        nested_arrays(256) + "\n" + nested_arrays(256) + "\n" + nested_arrays(256);
    const Parsed parsed = parse_checked(text);
    EXPECT_TRUE(parsed.result.diagnostics.empty());
    EXPECT_EQ(tree_of(parsed).items().size(), 3U);

    // Result<...> is one level, and each of its three arguments has depth 255: 256 in all.
    std::string siblings = "type T = Result<";
    for (std::size_t sibling = 0; sibling < 3; ++sibling) {
        siblings += sibling == 0 ? "" : ", ";
        siblings.append(254, '[');
        siblings += "u8";
        for (std::size_t level = 0; level < 254; ++level) {
            siblings += "; 1]";
        }
    }
    siblings += '>';
    const Parsed wide = parse_checked(siblings);
    EXPECT_TRUE(wide.result.diagnostics.empty());
    // One level more in the last argument is too deep.
    const Parsed over = parse_checked(siblings.replace(siblings.rfind("u8"), 2, "[u8; 1]"));
    ASSERT_EQ(over.result.diagnostics.size(), 1U);
    EXPECT_EQ(over.result.diagnostics.front().code, nex::kNestingTooDeep);
}

TEST(ParserDepth, ANestingErrorAfterGoodItemsKeepsThem) {
    const Parsed parsed = parse_checked("import a\n" + nested_arrays(257));
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(parsed.result.diagnostics.front().code, nex::kNestingTooDeep);
    ASSERT_EQ(tree_of(parsed).items().size(), 2U);
    EXPECT_TRUE(std::holds_alternative<nex::ImportDecl>(item_at(parsed, 0).data));
    EXPECT_TRUE(is_error_decl(item_at(parsed, 1)));
}

// ----- The depth counter -----

TEST(DepthGuard, OneCounterIsSharedByEverySite) {
    // parse_expression does not recurse yet and parse_type is the only guarded function, so the
    // parser has no input that mixes two sites. The counter is tested directly instead: a second
    // site is a value that no enumerator uses, built from the enumerators: one past the last entry
    // of kDepthSites, so adding a site cannot make it an enumerator. If each site had its own
    // counter, alternating the two would allow 512 levels.
    constexpr auto kOtherSite =
        std::bit_cast<nex::DepthSite>(static_cast<std::ptrdiff_t>(nex::kDepthSites.size()));
    static_assert(std::ranges::none_of(nex::kDepthSites,
                                       [](nex::DepthSite site) { return site == kOtherSite; }));
    nex::DepthState state;
    std::vector<std::unique_ptr<nex::DepthGuard>> guards;
    for (std::uint32_t level = 1; level <= nex::kMaxDepth; ++level) {
        const nex::DepthSite site = level % 2 == 0 ? nex::DepthSite::type : kOtherSite;
        guards.push_back(std::make_unique<nex::DepthGuard>(state, site));
        EXPECT_FALSE(guards.back()->too_deep()) << level;
    }
    // The 257th live guard is too deep, whichever site it names.
    const nex::DepthGuard over{state, kOtherSite};
    EXPECT_TRUE(over.too_deep());
    const nex::DepthGuard over_again{state, nex::DepthSite::type};
    EXPECT_TRUE(over_again.too_deep());
}

TEST(DepthGuard, AReleasedGuardFreesItsLevel) {
    nex::DepthState state;
    std::vector<std::unique_ptr<nex::DepthGuard>> guards;
    for (std::uint32_t level = 1; level <= nex::kMaxDepth; ++level) {
        guards.push_back(std::make_unique<nex::DepthGuard>(state, nex::DepthSite::type));
    }
    guards.pop_back();
    const nex::DepthGuard again{state, nex::DepthSite::type};
    EXPECT_FALSE(again.too_deep());
    const nex::DepthGuard one_more{state, nex::DepthSite::type};
    EXPECT_TRUE(one_more.too_deep());
}

// ----- IDs, the tree and the source map -----

TEST(SyntaxTree, ContainsIsFalseForAnOutOfRangeIdOfEachCategory) {
    const Parsed parsed = parse_checked("import a.b\ntype T = [Option<u8>; 4]\n");
    const nex::SyntaxTree& tree = tree_of(parsed);
    constexpr std::uint32_t kMax = std::numeric_limits<std::uint32_t>::max();
    ASSERT_GT(tree.decl_count(), 0U);
    ASSERT_GT(tree.type_count(), 0U);
    ASSERT_GT(tree.expr_count(), 0U);

    EXPECT_TRUE(tree.contains(DeclId{.index = tree.decl_count() - 1}));
    EXPECT_FALSE(tree.contains(DeclId{.index = tree.decl_count()}));
    EXPECT_FALSE(tree.contains(DeclId{.index = kMax}));
    EXPECT_TRUE(tree.contains(TypeId{.index = tree.type_count() - 1}));
    EXPECT_FALSE(tree.contains(TypeId{.index = tree.type_count()}));
    EXPECT_FALSE(tree.contains(TypeId{.index = kMax}));
    EXPECT_TRUE(tree.contains(ExprId{.index = tree.expr_count() - 1}));
    EXPECT_FALSE(tree.contains(ExprId{.index = tree.expr_count()}));
    EXPECT_FALSE(tree.contains(ExprId{.index = kMax}));
    // This step creates no statement and no pattern, so every ID of those is out of range.
    EXPECT_EQ(tree.stmt_count(), 0U);
    EXPECT_EQ(tree.pattern_count(), 0U);
    EXPECT_FALSE(tree.contains(StmtId{.index = 0}));
    EXPECT_FALSE(tree.contains(StmtId{.index = kMax}));
    EXPECT_FALSE(tree.contains(PatternId{.index = 0}));
    EXPECT_FALSE(tree.contains(PatternId{.index = kMax}));
}

// The accessors of the tree index a std::vector, so an ID past its end is caught only by the bounds
// check of the library. The test builds turn that check on: _MSVC_STL_HARDENING for the MSVC
// library and _GLIBCXX_ASSERTIONS for libstdc++ (cmake/NexOptions.cmake). In a Debug build of the
// MSVC library a failed check reports through the CRT assertion report, which opens a dialog unless
// its mode sends it elsewhere, so each death statement sends that report to stderr first.
void send_crt_assertions_to_stderr() {
#ifdef _MSC_VER
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
}

// A death statement runs in a child process, and that process must end. The message is not
// matched, because the MSVC library reports its check only in a Debug build and libstdc++ has its
// own text. The last ID of each category is read in this process, in range: a check that fired on
// an in-range ID would end this process, and the test with it.
TEST(SyntaxTreeDeathTest, AnIdPastTheEndOfEachCategoryEndsTheProcess) {
    const Parsed parsed =
        parse_checked("import a.b\ntype T = [Option<u8>; 4]\nfn f(v: Option<u8>) {\n    let x = 1\n"
                      "    match v {\n        .some(y) => y\n        .none => x\n    }\n}\n");
    const nex::SyntaxTree& tree = tree_of(parsed);
    ASSERT_GT(tree.decl_count(), 0U);
    ASSERT_GT(tree.stmt_count(), 0U);
    ASSERT_GT(tree.expr_count(), 0U);
    ASSERT_GT(tree.type_count(), 0U);
    ASSERT_GT(tree.pattern_count(), 0U);

    static_cast<void>(tree.decl(DeclId{.index = tree.decl_count() - 1}));
    static_cast<void>(tree.stmt(StmtId{.index = tree.stmt_count() - 1}));
    static_cast<void>(tree.expr(ExprId{.index = tree.expr_count() - 1}));
    static_cast<void>(tree.type(TypeId{.index = tree.type_count() - 1}));
    static_cast<void>(tree.pattern(PatternId{.index = tree.pattern_count() - 1}));

    EXPECT_DEATH(
        {
            send_crt_assertions_to_stderr();
            static_cast<void>(tree.decl(DeclId{.index = tree.decl_count()}));
        },
        "");
    EXPECT_DEATH(
        {
            send_crt_assertions_to_stderr();
            static_cast<void>(tree.stmt(StmtId{.index = tree.stmt_count()}));
        },
        "");
    EXPECT_DEATH(
        {
            send_crt_assertions_to_stderr();
            static_cast<void>(tree.expr(ExprId{.index = tree.expr_count()}));
        },
        "");
    EXPECT_DEATH(
        {
            send_crt_assertions_to_stderr();
            static_cast<void>(tree.type(TypeId{.index = tree.type_count()}));
        },
        "");
    EXPECT_DEATH(
        {
            send_crt_assertions_to_stderr();
            static_cast<void>(tree.pattern(PatternId{.index = tree.pattern_count()}));
        },
        "");
}

TEST(SyntaxTree, EachCategoryHasItsOwnIndexSpace) {
    // "type T = u8": one declaration (ID 0), one type (ID 0), and no expression at all.
    const Parsed parsed = parse_checked("type T = u8");
    const nex::SyntaxTree& tree = tree_of(parsed);
    EXPECT_TRUE(tree.contains(DeclId{.index = 0}));
    EXPECT_TRUE(tree.contains(TypeId{.index = 0}));
    EXPECT_FALSE(tree.contains(ExprId{.index = 0}));
    EXPECT_FALSE(tree.contains(DeclId{.index = 1}));
}

// The problems that validate_syntax finds in a tree built by hand, over the text of the fixture and
// for the file that the tree is for. Empty means the tree is valid. A hand-built tree gets the same
// check as a parse (parse_checked), so that no tree built here goes unchecked.
[[nodiscard]] std::vector<std::string> hand_built_problems(const nex_test::Fixture& fixture,
                                                           nex::FileId file,
                                                           const nex::SyntaxTree& tree) {
    const std::string_view text = fixture.map.text(fixture.id).value();
    const std::vector<nex::Token> tokens = nex::lex(fixture.map, fixture.id).value().tokens;
    return nex_test::validate_syntax(tree, text, tokens, file);
}

// A hand-built tree that is valid for the fixture's file: the validator finds no problem.
void expect_hand_built_valid(const nex_test::Fixture& fixture, const nex::SyntaxTree& tree) {
    nex_test::expect_no_problems(hand_built_problems(fixture, fixture.id, tree));
}

// A hand-built tree that is invalid on purpose: the validator finds at least one problem. The test
// beside each call says why the tree is invalid.
void expect_hand_built_refused(const nex_test::Fixture& fixture, const nex::SyntaxTree& tree) {
    EXPECT_FALSE(hand_built_problems(fixture, fixture.id, tree).empty())
        << "the validator accepts a tree that is built to be invalid";
}

TEST(SyntaxTree, ATreeCanBeBuiltByHandAndCopied) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const nex::LocalSpan span{.begin = 0, .end = 0};
    const ExprId literal = tree.add(
        nex::ExprNode{.span = span, .data = nex::Literal{.kind = nex::LiteralKind::integer}});
    EXPECT_EQ(literal.index, 0U);
    EXPECT_TRUE(tree.contains(literal));
    const nex::SyntaxTree copy = tree;
    EXPECT_EQ(copy.expr_count(), 1U);
    EXPECT_EQ(copy.file(), parsed.fixture.id);
    const DeclId error = tree.add(nex::DeclNode{.span = span, .data = nex::ErrorDecl{}});
    tree.add_item(error);
    ASSERT_EQ(tree.items().size(), 1U);
    EXPECT_EQ(tree.items()[0], error);
    EXPECT_EQ(copy.items().size(), 0U);
    // Invalid on purpose: the literal is not reached from items(), and the error declaration covers
    // no byte, which an error node must. The copy holds the literal alone, which is not reached.
    expect_hand_built_refused(parsed.fixture, tree);
    expect_hand_built_refused(parsed.fixture, copy);
}

// Adds count nodes of every category to a tree, each category a different count, so that a rollback
// that swaps two arenas, or leaves one out, changes some count.
struct Counts {
    std::uint32_t decls;
    std::uint32_t fns;
    std::uint32_t stmts;
    std::uint32_t exprs;
    std::uint32_t types;
    std::uint32_t patterns;
};

void add_nodes(nex::SyntaxTree& tree, const Counts& counts) {
    const nex::LocalSpan span{.begin = 0, .end = 0};
    for (std::uint32_t i = 0; i < counts.decls; ++i) {
        [[maybe_unused]] const DeclId id =
            tree.add(nex::DeclNode{.span = span, .data = nex::ErrorDecl{}});
    }
    for (std::uint32_t i = 0; i < counts.fns; ++i) {
        [[maybe_unused]] const nex::FnId id = tree.add(nex::FnDecl{});
    }
    for (std::uint32_t i = 0; i < counts.stmts; ++i) {
        [[maybe_unused]] const StmtId id =
            tree.add(nex::StmtNode{.span = span, .data = nex::ErrorStmt{}});
    }
    for (std::uint32_t i = 0; i < counts.exprs; ++i) {
        [[maybe_unused]] const ExprId id =
            tree.add(nex::ExprNode{.span = span, .data = nex::Literal{}});
    }
    for (std::uint32_t i = 0; i < counts.types; ++i) {
        [[maybe_unused]] const TypeId id =
            tree.add(nex::TypeNode{.span = span, .data = nex::ErrorType{}});
    }
    for (std::uint32_t i = 0; i < counts.patterns; ++i) {
        [[maybe_unused]] const PatternId id =
            tree.add(nex::PatternNode{.span = span, .data = nex::ErrorPattern{}});
    }
}

// The size of each arena.
void expect_arena_counts(const nex::SyntaxTree& tree, const Counts& counts) {
    EXPECT_EQ(tree.decl_count(), counts.decls);
    EXPECT_EQ(tree.fn_count(), counts.fns);
    EXPECT_EQ(tree.stmt_count(), counts.stmts);
    EXPECT_EQ(tree.expr_count(), counts.exprs);
    EXPECT_EQ(tree.type_count(), counts.types);
    EXPECT_EQ(tree.pattern_count(), counts.patterns);
}

void expect_counts(const nex::SyntaxTree& tree, const Counts& counts) {
    expect_arena_counts(tree, counts);
    EXPECT_EQ(tree.node_count(), static_cast<std::uint64_t>(counts.decls) + counts.fns +
                                     counts.stmts + counts.exprs + counts.types + counts.patterns);
}

TEST(SyntaxTree, RollbackTruncatesEveryArenaToItsMark) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Counts before{.decls = 1, .fns = 2, .stmts = 3, .exprs = 4, .types = 5, .patterns = 6};
    add_nodes(tree, before);
    expect_counts(tree, before);
    const nex::SyntaxTree::Mark mark = tree.mark();
    add_nodes(tree,
              Counts{.decls = 7, .fns = 8, .stmts = 9, .exprs = 10, .types = 11, .patterns = 12});
    expect_counts(
        tree, Counts{.decls = 8, .fns = 10, .stmts = 12, .exprs = 14, .types = 16, .patterns = 18});

    // The rollback removes the 7, 8, 9, 10, 11 and 12 added after the mark: 57 nodes.
    EXPECT_EQ(tree.rollback(mark), 57U);
    expect_counts(tree, before);
    EXPECT_FALSE(tree.contains(ExprId{.index = 4}));
    EXPECT_TRUE(tree.contains(ExprId{.index = 3}));
    EXPECT_FALSE(tree.contains(nex::FnId{.index = 2}));
    EXPECT_TRUE(tree.contains(nex::FnId{.index = 1}));
    // IDs above the mark are made again.
    const nex::LocalSpan span{.begin = 0, .end = 0};
    EXPECT_EQ(tree.add(nex::StmtNode{.span = span, .data = nex::ErrorStmt{}}), StmtId{.index = 3});
    EXPECT_EQ(tree.add(nex::PatternNode{.span = span, .data = nex::ErrorPattern{}}),
              PatternId{.index = 6});
    EXPECT_EQ(tree.add(nex::FnDecl{}), nex::FnId{.index = 2});
    // A rollback to the present is nothing.
    EXPECT_EQ(tree.rollback(tree.mark()), 0U);
    // Invalid on purpose: the nodes have made-up spans, and no node is reached from items().
    expect_hand_built_refused(parsed.fixture, tree);
}

TEST(SyntaxTree, ARollbackToAMarkAheadOfAnArenaLeavesThatArenaAlone) {
    // A mark that does not come from this tree, or that a rollback has made stale, can name more
    // nodes than an arena holds. The rollback clamps each field to the arena's size: it removes
    // nothing from that arena, and the other arenas still go back to the mark.
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    add_nodes(tree,
              Counts{.decls = 5, .fns = 5, .stmts = 5, .exprs = 5, .types = 5, .patterns = 5});
    const nex::SyntaxTree::Mark stale = tree.mark();
    EXPECT_EQ(tree.rollback(nex::SyntaxTree::Mark{
                  .decls = 2, .fns = 2, .stmts = 2, .exprs = 2, .types = 2, .patterns = 2}),
              18U);
    expect_counts(tree,
                  Counts{.decls = 2, .fns = 2, .stmts = 2, .exprs = 2, .types = 2, .patterns = 2});

    EXPECT_EQ(tree.rollback(stale), 0U);
    expect_counts(tree,
                  Counts{.decls = 2, .fns = 2, .stmts = 2, .exprs = 2, .types = 2, .patterns = 2});

    EXPECT_EQ(tree.rollback(nex::SyntaxTree::Mark{
                  .decls = 9, .fns = 9, .stmts = 1, .exprs = 9, .types = 0, .patterns = 9}),
              3U);
    expect_counts(tree,
                  Counts{.decls = 2, .fns = 2, .stmts = 1, .exprs = 2, .types = 0, .patterns = 2});
    // Invalid on purpose: the nodes have made-up spans, and no node is reached from items().
    expect_hand_built_refused(parsed.fixture, tree);
}

TEST(SyntaxTree, ATreeFromAReplacedRevisionReportsTheOldFileIdAndTheMapCallsItStale) {
    nex::SourceMap map;
    const nex::FileId first = map.add("a.nex", "import a\n").value();
    const nex::ParseResult result = nex::parse(map, first).value();
    EXPECT_EQ(result.tree.file(), first);
    nex_test::expect_valid_tree(map, first, result);

    const nex::FileId second = map.replace(first, "import b\n").value();
    ASSERT_NE(first, second);
    // The tree still names the revision it was parsed from, and the map says that revision is old.
    EXPECT_EQ(result.tree.file(), first);
    const auto stale = map.text(result.tree.file());
    ASSERT_FALSE(stale.has_value());
    EXPECT_EQ(stale.error(), nex::SourceError::stale_id);
    // Every span of the tree names that revision too.
    EXPECT_EQ(result.tree.span(result.tree.decl(result.tree.items()[0]).span).file, first);
    // The new revision parses on its own.
    const nex::ParseResult again = nex::parse(map, second).value();
    EXPECT_EQ(again.tree.file(), second);
    nex_test::expect_valid_tree(map, second, again);
}

// A Span with the FileId and the offsets that a test expects.
void expect_span_is(const nex::Span& span, nex::FileId file, std::uint32_t begin,
                    std::uint32_t end) {
    EXPECT_EQ(span.file, file);
    EXPECT_EQ(span.begin, begin);
    EXPECT_EQ(span.end, end);
}

// A node, a name in a payload and a segment of a path read back as Spans that carry the FileId of
// the tree: its index and its revision, which is not 1 here.
TEST(SyntaxTree, TheSpansOfATreeOfALaterRevisionCarryItsFileIdAndItsRevision) {
    nex::SourceMap map;
    const nex::FileId first = map.add("a.nex", "import a\n").value();
    const nex::FileId second = map.replace(first, "import b.c as d\n").value();
    ASSERT_NE(second.revision, 1U);
    const nex::ParseResult result = nex::parse(map, second).value();
    const nex::SyntaxTree& tree = result.tree;
    ASSERT_EQ(tree.file(), second);
    nex_test::expect_valid_tree(map, second, result);
    const nex::DeclNode& node = tree.decl(tree.items()[0]);
    expect_span_is(tree.span(node.span), second, 0U, 15U);
    const auto& import = std::get<nex::ImportDecl>(node.data);
    const auto& alias = std::get<nex::ImportAlias>(import.tail);
    expect_span_is(tree.span(alias.name), second, 14U, 15U);
    for (const nex::Span segment : tree.list(import.path.segments)) {
        EXPECT_EQ(segment.file, second);
    }
}

// A tree built by hand holds the offsets of a node and of a name, and gives back the Span with the
// begin, the end and the FileId (index and revision) that it was made for.
TEST(SyntaxTree, AHandBuiltTreeReadsBackTheSpansItStoresWithItsOwnFileId) {
    const nex::FileId file{.index = 3, .revision = 5};
    nex::SyntaxTree tree{file};
    const ExprId base = tree.add(
        nex::ExprNode{.span = nex::LocalSpan{.begin = 4, .end = 5}, .data = nex::SelfExpr{}});
    const ExprId member = tree.add(nex::ExprNode{
        .span = nex::LocalSpan{.begin = 4, .end = 9},
        .data = nex::Member{.base = base, .name = nex::LocalSpan{.begin = 6, .end = 9}}});
    const nex::ExprNode& node = tree.expr(member);
    const nex::Span whole = tree.span(node.span);
    EXPECT_EQ(whole.file, file);
    EXPECT_EQ(whole.begin, 4U);
    EXPECT_EQ(whole.end, 9U);
    const nex::Span name = tree.span(std::get<nex::Member>(node.data).name);
    EXPECT_EQ(name.file, file);
    EXPECT_EQ(name.begin, 6U);
    EXPECT_EQ(name.end, 9U);
    // The file is the tree's, so a copy of the tree reads the same spans.
    const nex::SyntaxTree copy = tree;
    EXPECT_EQ(copy.span(copy.expr(member).span).file, file);
    // Invalid on purpose: the spans are made up (no span lies in the empty text), and no node is
    // reached from items(). The tree names a file that no map holds, so the validator is given that
    // file with the smallest source, the empty text, and it refuses both the tree and its copy.
    const nex_test::Fixture no_text = nex_test::make_fixture("");
    EXPECT_FALSE(hand_built_problems(no_text, file, tree).empty())
        << "the validator accepts a tree that is built to be invalid";
    EXPECT_FALSE(hand_built_problems(no_text, file, copy).empty())
        << "the validator accepts a tree that is built to be invalid";
}

TEST(SyntaxTree, ParseOfAStaleOrUnknownIdIsTheSourceError) {
    nex::SourceMap map;
    const nex::FileId first = map.add("a.nex", "import a\n").value();
    const nex::FileId second = map.replace(first, "import b\n").value();
    ASSERT_NE(first, second);
    const auto stale = nex::parse(map, first);
    ASSERT_FALSE(stale.has_value());
    EXPECT_EQ(stale.error(), nex::SourceError::stale_id);
    const auto unknown = nex::parse(map, nex::FileId{});
    ASSERT_FALSE(unknown.has_value());
    EXPECT_EQ(unknown.error(), nex::SourceError::invalid_id);
}

// ----- Lists -----

// Every list of a node is read through SyntaxTree::list: the node holds a handle and no container.

[[nodiscard]] bool same_span(const nex::Span& left, const nex::Span& right) {
    return left.file == right.file && left.begin == right.begin && left.end == right.end;
}

[[nodiscard]] bool same_item(const nex::ImportItem& left, const nex::ImportItem& right) {
    return same_span(left.name, right.name) && left.alias.has_value() == right.alias.has_value() &&
           (!left.alias.has_value() || same_span(*left.alias, *right.alias));
}

// The text of each span of a list, in order.
[[nodiscard]] std::vector<std::string> spelled(const Parsed& parsed, const auto& spans) {
    std::vector<std::string> out;
    for (const nex::Span span : spans) {
        out.push_back(spelling(parsed, span));
    }
    return out;
}

TEST(SyntaxTreeLists, ThePathOfAnImportIsAListOfSegments) {
    const Parsed parsed = parse_checked("import a.b.{x, y as z}\n");
    const auto& import = item_as<nex::ImportDecl>(parsed, 0);
    const auto segments = tree_of(parsed).list(import.path.segments);
    EXPECT_EQ(segments.size(), 2U);
    EXPECT_FALSE(segments.empty());
    EXPECT_EQ(spelled(parsed, segments), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(segments[0].file, parsed.fixture.id);
    EXPECT_EQ(segments[1].begin, 9U);
}

TEST(SyntaxTreeLists, TheItemsOfAnImportListAreAListOfItems) {
    const Parsed parsed = parse_checked("import a.b.{x, y as z}\n");
    const auto& list = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 0).tail);
    const auto items = tree_of(parsed).list(list.items);
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(spelling(parsed, items[0].name), "x");
    EXPECT_FALSE(items[0].alias.has_value());
    EXPECT_EQ(spelling(parsed, items[1].name), "y");
    const std::optional<nex::Span> alias = items[1].alias;
    ASSERT_TRUE(alias.has_value());
    EXPECT_EQ(spelling(parsed, *alias), "z");
    EXPECT_EQ(alias->file, parsed.fixture.id);
}

TEST(SyntaxTreeLists, TheArgumentsOfANamedTypeAreAListOfTypes) {
    const Parsed parsed = parse_checked("type T = Option<fs.File, [u8; 4]>\n");
    const auto& alias = item_as<nex::TypeAlias>(parsed, 0);
    const auto& named = std::get<nex::NamedType>(tree_of(parsed).type(alias.type).data);
    EXPECT_EQ(path_text(parsed, named.path), "Option");
    const std::span<const TypeId> arguments = tree_of(parsed).list(named.type_args);
    ASSERT_EQ(arguments.size(), 2U);
    EXPECT_EQ(describe_type(parsed, arguments[0]), "fs.File");
    EXPECT_EQ(describe_type(parsed, arguments[1]), "[u8; 4]");
}

TEST(SyntaxTreeLists, AListInsideAListHasItsOwnElements) {
    const Parsed parsed = parse_checked("type T = Option<fs.File, u8>\n");
    const auto& alias = item_as<nex::TypeAlias>(parsed, 0);
    const auto& named = std::get<nex::NamedType>(tree_of(parsed).type(alias.type).data);
    const std::span<const TypeId> arguments = tree_of(parsed).list(named.type_args);
    ASSERT_EQ(arguments.size(), 2U);
    const auto& file = std::get<nex::NamedType>(tree_of(parsed).type(arguments[0]).data);
    EXPECT_EQ(tree_of(parsed).list(file.path.segments).size(), 2U);
    EXPECT_TRUE(tree_of(parsed).list(file.type_args).empty());
    const auto& byte = std::get<nex::NamedType>(tree_of(parsed).type(arguments[1]).data);
    EXPECT_EQ(spelled(parsed, tree_of(parsed).list(byte.path.segments)),
              (std::vector<std::string>{"u8"}));
    EXPECT_EQ(tree_of(parsed).list(named.path.segments).size(), 1U);
}

// One list of each kind, from fixed material, planted in a tree by hand.
struct Material {
    std::array<nex::Span, 3> names;
    std::array<nex::ImportItem, 2> items;
    std::array<TypeId, 3> types;
};

[[nodiscard]] Material material_of(const nex::SyntaxTree& tree) {
    const auto span_at = [&](std::uint32_t begin, std::uint32_t end) {
        return nex::Span{.file = tree.file(), .begin = begin, .end = end};
    };
    return Material{.names = {span_at(1, 2), span_at(4, 6), span_at(8, 9)},
                    .items = {nex::ImportItem{.name = span_at(1, 2), .alias = span_at(6, 7)},
                              nex::ImportItem{.name = span_at(9, 12), .alias = std::nullopt}},
                    .types = {TypeId{.index = 9}, TypeId{.index = 2}, TypeId{.index = 5}}};
}

struct Planted {
    nex::SegmentListId segments;
    nex::ImportItemListId items;
    nex::TypeListId types;
};

[[nodiscard]] Planted plant(nex::SyntaxTree& tree, const Material& material) {
    return Planted{.segments = tree.add_list<nex::SegmentKind>(material.names),
                   .items = tree.add_list<nex::ImportItemKind>(material.items),
                   .types = tree.add_list<nex::TypeArgKind>(material.types)};
}

[[nodiscard]] bool contains_all(const nex::SyntaxTree& tree, const Planted& planted) {
    return tree.contains(planted.segments) && tree.contains(planted.items) &&
           tree.contains(planted.types);
}

[[nodiscard]] bool contains_none(const nex::SyntaxTree& tree, const Planted& planted) {
    return !tree.contains(planted.segments) && !tree.contains(planted.items) &&
           !tree.contains(planted.types);
}

// True when every list of the planted set still reads as the material.
[[nodiscard]] bool reads_as(const nex::SyntaxTree& tree, const Planted& planted,
                            const Material& material) {
    return std::ranges::equal(tree.list(planted.segments), material.names, same_span) &&
           std::ranges::equal(tree.list(planted.items), material.items, same_item) &&
           std::ranges::equal(tree.list(planted.types), material.types);
}

TEST(SyntaxTreeLists, AListCanBePlantedByHandAndKeepsItsOrder) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Material material = material_of(tree);
    const Planted planted = plant(tree, material);
    EXPECT_TRUE(contains_all(tree, planted));
    EXPECT_TRUE(reads_as(tree, planted, material));
    // The lists are not nodes.
    EXPECT_EQ(tree.node_count(), 0U);
    // Invalid on purpose: no node names the lists, and their spans and types lie outside the text
    // and the tree, so each element is named by no node.
    expect_hand_built_refused(parsed.fixture, tree);
}

// Two kinds of list that hold the same element type with the same codec are two handle types, each
// with a pool of its own in a tree that has both.
struct FirstTag;
struct SecondTag;
using FirstKind = nex::ListKind<FirstTag, nex::IdCodec<TypeId>>;
using SecondKind = nex::ListKind<SecondTag, nex::IdCodec<TypeId>>;
static_assert(!std::is_same_v<nex::ListId<FirstKind>, nex::ListId<SecondKind>>);
static_assert(!std::is_convertible_v<nex::ListId<FirstKind>, nex::ListId<SecondKind>>);
static_assert(!std::is_same_v<nex::ListPool<FirstKind>, nex::ListPool<SecondKind>>);

// The kinds of the tree are read off its tuple of pools, so a pool that is added to the tuple is
// walked here without a change to this file.
template <typename Pools> struct EveryPool;

template <typename... Kinds> struct EveryPool<std::tuple<nex::ListPool<Kinds>...>> {
    using Handles = std::tuple<nex::ListId<Kinds>...>;

    // Adds a list of one default element to each pool.
    [[nodiscard]] static Handles add_one_to_each(nex::SyntaxTree& tree) {
        return Handles{add_one<Kinds>(tree)...};
    }

    [[nodiscard]] static bool all_contained(const nex::SyntaxTree& tree, const Handles& handles) {
        return (tree.contains(std::get<nex::ListId<Kinds>>(handles)) && ...);
    }

    [[nodiscard]] static bool none_contained(const nex::SyntaxTree& tree, const Handles& handles) {
        return (!tree.contains(std::get<nex::ListId<Kinds>>(handles)) && ...);
    }

    // True when the size of every pool in the mark is one more than before.
    [[nodiscard]] static bool every_pool_grew(const nex::SyntaxTree::Mark& before,
                                              const nex::SyntaxTree::Mark& after) {
        return ((after.lists.at(nex::SyntaxTree::pool_index<Kinds>()) ==
                 before.lists.at(nex::SyntaxTree::pool_index<Kinds>()) + 1) &&
                ...);
    }

private:
    template <typename Kind> [[nodiscard]] static nex::ListId<Kind> add_one(nex::SyntaxTree& tree) {
        const std::array<typename Kind::Codec::Value, 1> one{};
        return tree.add_list<Kind>(one);
    }
};

TEST(SyntaxTreeLists, EveryPoolOfTheTreeRollsBack) {
    using Every = EveryPool<nex::SyntaxTree::Pools>;
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const nex::SyntaxTree::Mark before = tree.mark();
    const Every::Handles handles = Every::add_one_to_each(tree);
    EXPECT_TRUE(Every::all_contained(tree, handles));
    EXPECT_TRUE(Every::every_pool_grew(before, tree.mark()));
    EXPECT_EQ(tree.rollback(before), 0U);
    EXPECT_EQ(tree.mark(), before);
    EXPECT_TRUE(Every::none_contained(tree, handles));
    // The rollback leaves the empty tree, the one that a parse of the empty text gives: valid.
    expect_hand_built_valid(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, AnEmptyListIsAListThatNeedsNoStorage) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const nex::SyntaxTree::Mark empty = tree.mark();
    const nex::TypeListId none = tree.add_list<nex::TypeArgKind>(std::span<const TypeId>{});
    EXPECT_TRUE(tree.contains(none));
    EXPECT_TRUE(tree.list(none).empty());
    EXPECT_EQ(tree.mark(), empty);
    // The empty list is the default handle, and every node that has none holds it.
    EXPECT_EQ(none, nex::TypeListId{});
    // The tree holds no node and no list storage: the empty tree, which is valid.
    expect_hand_built_valid(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, TheOffsetsOfAListSurviveItsLocalForm) {
    // The segments and the import items are stored as offsets alone. The largest offsets, and an
    // alias that is present and empty at offset 0, come back as they went in.
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    constexpr std::uint32_t kLargest = std::numeric_limits<std::uint32_t>::max();
    const auto span_at = [&](std::uint32_t begin, std::uint32_t end) {
        return nex::Span{.file = tree.file(), .begin = begin, .end = end};
    };
    const std::array<nex::Span, 2> names{span_at(0, 0), span_at(kLargest - 1, kLargest)};
    const std::array<nex::ImportItem, 2> items{
        nex::ImportItem{.name = span_at(kLargest - 1, kLargest), .alias = span_at(0, 0)},
        nex::ImportItem{.name = span_at(0, 0), .alias = std::nullopt}};
    const nex::SegmentListId segment_list = tree.add_list<nex::SegmentKind>(names);
    const nex::ImportItemListId item_list = tree.add_list<nex::ImportItemKind>(items);
    EXPECT_TRUE(std::ranges::equal(tree.list(segment_list), names, same_span));
    EXPECT_TRUE(std::ranges::equal(tree.list(item_list), items, same_item));
    // Invalid on purpose: no node names the lists, and their offsets lie past the empty text.
    expect_hand_built_refused(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, TheViewOfSegmentsIsARandomAccessRangeOfSpans) {
    const Parsed parsed = parse_checked("import a.b.c.d\n");
    const nex::Path& path = item_as<nex::ImportDecl>(parsed, 0).path;
    const auto segments = tree_of(parsed).list(path.segments);
    EXPECT_EQ(segments.end() - segments.begin(), 4);
    EXPECT_TRUE(segments.begin() < segments.end());
    const auto third = segments.begin() + 2;
    EXPECT_EQ(spelling(parsed, *third), "c");
    EXPECT_EQ(spelling(parsed, third[1]), "d");
    EXPECT_EQ(spelling(parsed, *(third - 1)), "b");
    EXPECT_EQ(spelling(parsed, segments.front()), "a");
    EXPECT_EQ(spelling(parsed, segments.back()), "d");
    EXPECT_EQ(spelling(parsed, segments[2]), "c");
}

TEST(SyntaxTreeLists, AnIteratorOutlivesTheTemporaryViewThatGaveIt) {
    // list() gives its view by value, and the iterator names the tree's storage, not the view.
    const Parsed parsed = parse_checked("import a.b.{x, y as z}\n");
    const nex::Path& path = item_as<nex::ImportDecl>(parsed, 0).path;
    auto position = tree_of(parsed).list(path.segments).begin();
    EXPECT_EQ(spelling(parsed, *position), "a");
    EXPECT_EQ(spelling(parsed, *++position), "b");
    EXPECT_EQ(++position, tree_of(parsed).list(path.segments).end());
    const auto& list = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 0).tail);
    const auto item = std::ranges::next(tree_of(parsed).list(list.items).begin());
    EXPECT_EQ(spelling(parsed, (*item).name), "y");
}

TEST(SyntaxTreeLists, AViewIsTakenInTheInitStatementOfAFor) {
    const Parsed parsed = parse_checked("import a.b.c\n");
    const nex::Path& path = item_as<nex::ImportDecl>(parsed, 0).path;
    std::vector<std::string> names;
    for (auto at = tree_of(parsed).list(path.segments).begin();
         at != tree_of(parsed).list(path.segments).end(); ++at) {
        names.push_back(spelling(parsed, *at));
    }
    EXPECT_EQ(names, (std::vector<std::string>{"a", "b", "c"}));
}

TEST(SyntaxTreeLists, AnAlgorithmOfATemporaryViewReturnsAUsableIterator) {
    const Parsed parsed = parse_checked("import a.b.c\n");
    const nex::Path& path = item_as<nex::ImportDecl>(parsed, 0).path;
    const nex::Span second = tree_of(parsed).list(path.segments)[1];
    const auto found =
        std::ranges::find(tree_of(parsed).list(path.segments), second.begin, &nex::Span::begin);
    static_assert(
        std::same_as<std::remove_cv_t<decltype(found)>, nex::LocalListIterator<nex::SpanCodec>>);
    EXPECT_EQ(spelling(parsed, *found), "b");
    EXPECT_EQ(found - tree_of(parsed).list(path.segments).begin(), 1);
    const auto missing =
        std::ranges::find(tree_of(parsed).list(path.segments), 9999U, &nex::Span::begin);
    EXPECT_EQ(missing, tree_of(parsed).list(path.segments).end());
}

TEST(SyntaxTreeLists, TheViewOfAnEmptyListIsEmpty) {
    const Parsed parsed = parse_checked("");
    const auto none = tree_of(parsed).list(nex::SegmentListId{});
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.size(), 0U);
    EXPECT_EQ(none.begin(), none.end());
    EXPECT_EQ(std::ranges::distance(none), 0);
    EXPECT_TRUE(tree_of(parsed).list(nex::ImportItemListId{}).empty());
    EXPECT_TRUE(tree_of(parsed).list(nex::TypeListId{}).empty());
    EXPECT_EQ(std::ranges::find(none, 0U, &nex::Span::begin), none.end());
}

TEST(SyntaxTreeLists, ViewsWalkBackwardAndGiveTheirCounts) {
    const Parsed parsed = parse_checked("import a.b.c.{x, y}\n");
    const nex::Path& path = item_as<nex::ImportDecl>(parsed, 0).path;
    const auto segments = tree_of(parsed).list(path.segments);
    std::vector<std::string> backward;
    for (const nex::Span segment : std::views::reverse(segments)) {
        backward.push_back(spelling(parsed, segment));
    }
    EXPECT_EQ(backward, (std::vector<std::string>{"c", "b", "a"}));
    EXPECT_EQ(std::ranges::distance(segments), 3);
    const auto& list = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 0).tail);
    EXPECT_EQ(std::ranges::distance(tree_of(parsed).list(list.items)), 2);
}

TEST(SyntaxTreeLists, ANodePlantedWithHandlesReadsThemBackThroughTheTree) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Planted planted = plant(tree, material_of(tree));
    const nex::LocalSpan span{.begin = 0, .end = 12};
    const TypeId node = tree.add(
        nex::TypeNode{.span = span,
                      .data = nex::NamedType{.path = nex::Path{.segments = planted.segments},
                                             .type_args = planted.types}});
    const auto& named = std::get<nex::NamedType>(tree.type(node).data);
    EXPECT_EQ(tree.list(named.path.segments).size(), 3U);
    EXPECT_EQ(tree.list(named.type_args).size(), 3U);
    // A copy of the tree keeps its own lists.
    const nex::SyntaxTree copy = tree;
    EXPECT_TRUE(reads_as(copy, planted, material_of(copy)));
    // Invalid on purpose: the type is not reached from items(), so no reached node names its
    // lists, and its spans lie past the empty text. The copy is refused for the same reasons.
    expect_hand_built_refused(parsed.fixture, tree);
    expect_hand_built_refused(parsed.fixture, copy);
}

TEST(SyntaxTreeLists, RollbackRemovesTheListsOfTheRolledBackRegion) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Material material = material_of(tree);
    const Planted kept = plant(tree, material);
    const nex::SyntaxTree::Mark mark = tree.mark();
    add_nodes(tree,
              Counts{.decls = 2, .fns = 0, .stmts = 0, .exprs = 0, .types = 0, .patterns = 0});
    const Planted dropped = plant(tree, material);
    ASSERT_TRUE(contains_all(tree, dropped));

    // The count of removed nodes is nodes only: the lists are not in it.
    EXPECT_EQ(tree.rollback(mark), 2U);
    EXPECT_TRUE(contains_none(tree, dropped));
    EXPECT_TRUE(contains_all(tree, kept));
    EXPECT_TRUE(reads_as(tree, kept, material));
    EXPECT_EQ(tree.mark(), mark);
    // Invalid on purpose: the kept lists are named by no node, and their spans lie past the text.
    expect_hand_built_refused(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, TheHandlesAboveTheMarkAreMadeAgainAfterARollback) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Material material = material_of(tree);
    static_cast<void>(plant(tree, material));
    const nex::SyntaxTree::Mark mark = tree.mark();
    const Planted dropped = plant(tree, material);
    static_cast<void>(tree.rollback(mark));
    const Planted again = plant(tree, material);
    EXPECT_EQ(again.segments, dropped.segments);
    EXPECT_EQ(again.items, dropped.items);
    EXPECT_EQ(again.types, dropped.types);
    // A rollback to the present removes nothing, not even a list.
    EXPECT_EQ(tree.rollback(tree.mark()), 0U);
    EXPECT_TRUE(contains_all(tree, again));
    // Invalid on purpose: no node names the lists, so each element is named by no node.
    expect_hand_built_refused(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, ARollbackOfListsAloneRemovesNoNode) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const nex::SyntaxTree::Mark before = tree.mark();
    const Planted lone = plant(tree, material_of(tree));
    ASSERT_TRUE(contains_all(tree, lone));
    EXPECT_EQ(tree.rollback(before), 0U);
    EXPECT_TRUE(contains_none(tree, lone));
    // The rollback took the lists back, so the tree is the empty tree again: valid.
    expect_hand_built_valid(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, ARollbackToAMarkAheadOfAListStorageLeavesThatStorageAlone) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Material material = material_of(tree);
    const Planted first = plant(tree, material);
    const nex::SyntaxTree::Mark stale = tree.mark();
    static_cast<void>(tree.rollback(nex::SyntaxTree::Mark{}));
    ASSERT_TRUE(contains_none(tree, first));

    // The stale mark names more list storage than the tree holds: it removes nothing.
    EXPECT_EQ(tree.rollback(stale), 0U);
    EXPECT_TRUE(contains_none(tree, first));
    EXPECT_EQ(tree.mark(), nex::SyntaxTree::Mark{});
    // Every list storage is back to empty: the empty tree, which is valid.
    expect_hand_built_valid(parsed.fixture, tree);
}

TEST(SyntaxTreeLists, ARollbackGoesBackInOneListStorageWhileAnotherIsClamped) {
    const Parsed parsed = parse_checked("");
    nex::SyntaxTree tree{parsed.fixture.id};
    const Planted planted = plant(tree, material_of(tree));
    nex::SyntaxTree::Mark half = tree.mark();
    half.lists.at(nex::SyntaxTree::pool_index<nex::SegmentKind>()) = 0;
    half.lists.at(nex::SyntaxTree::pool_index<nex::TypeArgKind>()) = 99;
    static_cast<void>(tree.rollback(half));
    EXPECT_FALSE(tree.contains(planted.segments));
    EXPECT_TRUE(tree.contains(planted.types));
    EXPECT_TRUE(tree.contains(planted.items));
    // Invalid on purpose: the types and the items are lists that no node names.
    expect_hand_built_refused(parsed.fixture, tree);
}

TEST(Parser, TheListsOfAFailedItemAreRolledBackWithItsNodes) {
    // A failed item can leave two kinds of list behind. A list that it finished is in the pools of
    // the tree: its path segments, and in the last two type cases a finished type-argument list
    // (the inner Option<a>) before the failure. A list that it was still gathering is on the
    // parser's stack and was never added. Rollback must remove the first kind with the item's
    // nodes, and the second must not be there, so the tree ends as the tree of a file that holds
    // the two good items and an error declaration, whose mark is that of the reference.
    const std::string good = "type A = Option<a.b>\nimport m.{x as y}\n";
    const Parsed reference = parse_checked(good + "let");
    ASSERT_EQ(tree_of(reference).items().size(), 3U);
    for (const std::string_view failing : {
             "type T = Option<c.d, Option<e.f, [u8; ]>>",
             "type T = Option<c.d, e.f.g",
             "type T = Option<Option<a>, 3>",
             "type T = [Option<a>; ]",
             "import p.q.{x, y as z,",
             "import p.q.{x, y as z",
             "pub import p.q.{x, y.z}",
         }) {
        SCOPED_TRACE(std::string{failing});
        const Parsed parsed = parse_checked(good + std::string{failing});
        ASSERT_EQ(tree_of(parsed).items().size(), 3U);
        EXPECT_TRUE(is_error_decl(item_at(parsed, 2)));
        EXPECT_EQ(tree_of(parsed).mark(), tree_of(reference).mark());
    }
}

TEST(Parser, TheListsOfTheGoodItemsBeforeAFailedItemStillRead) {
    const Parsed parsed =
        parse_checked("type A = Option<a.b>\nimport m.{x as y}\nimport p.q.{x, y.z}");
    ASSERT_EQ(tree_of(parsed).items().size(), 3U);
    EXPECT_EQ(describe_type(parsed, item_as<nex::TypeAlias>(parsed, 0).type), "Option<a.b>");
    const auto& list = std::get<nex::ImportList>(item_as<nex::ImportDecl>(parsed, 1).tail);
    EXPECT_EQ(tree_of(parsed).list(list.items).size(), 1U);
}

// ----- Counts -----

TEST(ParseStats, CountNodesAndStepsOfAFileWithNoError) {
    const Parsed parsed = parse_checked("import a.b\ntype T = Option<[u8; 4]>\n");
    const nex::SyntaxTree& tree = tree_of(parsed);
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 0U);
    // 2 declarations, 3 types (u8, the array, Option) and 1 expression (the length).
    EXPECT_EQ(tree.decl_count(), 2U);
    EXPECT_EQ(tree.type_count(), 3U);
    EXPECT_EQ(tree.expr_count(), 1U);
    EXPECT_EQ(parsed.result.parse_stats.nodes_created, 6U);
    EXPECT_GT(parsed.result.lex_stats.bytes_examined, 0U);
}

TEST(ParseStats, CursorStepsOfOneTinyInputAreExact) {
    // import a: run peeks the first token (1), parse_item peeks it (1), advance import (1),
    // parse_path expects a name (peek and advance, 2) and peeks for a dot (1), parse_import peeks
    // for as or a dot (1), run peeks the separator (1): 8 steps for 3 tokens. This is a count of
    // the present implementation, kept exact on purpose: a parser change that moves it updates the
    // number here deliberately, with the reason. The bounds that hold for every input are in the
    // tests around this one.
    const Parsed parsed = parse_checked("import a");
    EXPECT_EQ(parsed.result.parse_stats.cursor_steps, 8U);
}

TEST(ParseStats, CursorStepsAreAtLeastTheNumberOfTokens) {
    for (const std::string_view text :
         {"", "import a", "type T = u8\n", "import a.*\ntype T = u8\n", "type T = Option<u8>= 1"}) {
        SCOPED_TRACE(std::string{text});
        const Parsed parsed = parse_checked(std::string{text});
        const std::size_t tokens =
            nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens.size();
        // An empty file is one eof token and one peek. Every other token is advanced at least once.
        EXPECT_GE(parsed.result.parse_stats.cursor_steps, tokens);
    }
}

// The tokens, the eof not counted, that overlap an error declaration among the items.
[[nodiscard]] std::uint64_t tokens_in_error_decls(const Parsed& parsed,
                                                  std::span<const nex::Token> tokens) {
    std::uint64_t covered = 0;
    for (const DeclId item : tree_of(parsed).items()) {
        const nex::DeclNode& node = tree_of(parsed).decl(item);
        if (!is_error_decl(node)) {
            continue;
        }
        covered += static_cast<std::uint64_t>(
            std::ranges::count_if(tokens, [&node](const nex::Token& token) {
                return token.kind != nex::TokenKind::eof && token.end > node.span.begin &&
                       token.begin < node.span.end;
            }));
    }
    return covered;
}

TEST(ParseStats, TokensSkippedAreTheTokensOfTheErrorNodes) {
    struct Row {
        std::string_view text;
        std::uint64_t skipped;
        std::uint64_t regions;
    };

    // The tokens of each error node, line breaks inside it included and the one that ends it not:
    // `import a . *`; `import b . *`; the `>=` that the split alias left, and the 1 after it; `type
    // B = u8`; `import`; `let x`; the whole `type T = [ u8 ;`.
    constexpr std::array kRows{
        Row{.text = "import a.*\ntype T = u8\n", .skipped = 4, .regions = 1},
        Row{.text = "import a\nimport b.*", .skipped = 4, .regions = 1},
        Row{.text = "type T = Option<u8>= 1\n", .skipped = 2, .regions = 1},
        Row{.text = "type A = u8 type B = u8", .skipped = 4, .regions = 1},
        Row{.text = "import", .skipped = 1, .regions = 1},
        Row{.text = "let x\n", .skipped = 2, .regions = 1},
        Row{.text = "type T = [u8;\n", .skipped = 6, .regions = 1},
        Row{.text = "type T = u8\n", .skipped = 0, .regions = 0},
    };
    for (const Row& row : kRows) {
        SCOPED_TRACE(std::string{row.text});
        const Parsed parsed = parse_checked(std::string{row.text});
        const std::vector<nex::Token> tokens =
            nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens;
        EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, row.skipped);
        EXPECT_EQ(parsed.result.parse_stats.error_regions, row.regions);
        // The tokens that no error node covers, the eof and the skipped ones are all the tokens
        // (the line breaks that end a region are covered by no node and are not skipped).
        EXPECT_EQ(tokens_in_error_decls(parsed, tokens), row.skipped);
        EXPECT_EQ(tokens.back().kind, nex::TokenKind::eof);
    }
}

// ----- Properties over generated sources -----

// The pieces of the lexer test's random sources: characters that start and continue tokens, line
// breaks, and bytes that may be ill-formed or are a byte order mark.
constexpr std::array kLexicalPieces{
    "0",
    "1",
    "_",
    ".",
    "e",
    "E",
    "+",
    "-",
    "x",
    "b",
    "a",
    " ",
    "\t",
    "\n",
    "\r",
    "\"",
    "'",
    "\\",
    "/",
    "*",
    "//",
    "/*",
    "*/",
    "&",
    "0x",
    "0b",
    "1e",
    "1.5",
    "\xC3\xA9",
    "\x80",
    "\xE2\x82",
    "\xF0\x9F\x98\x80",
    "\xEF\xBB\xBF",
};

// Pieces that the grammar of this step uses, so that many sources get deep into it.
constexpr std::array kTokenPieces{
    "import", "pub",   "type", "as", "a", "b",  "T",  "Option", "View", "u8",     ".",  ",",  "{",
    "}",      "[",     "]",    "<",  ">", ">=", "=",  ";",      "(",    ")",      "\n", "\n", "4",
    "true",   "\"s\"", "_",    "fn", "?", ".{", ">>", "=>",     "\r\n", "// c\n", " ",
};

// Valid files that the mutation test cuts and splices.
constexpr std::array kSeedSources{
    "import a.b\ntype T = Option<[u8; 4]>\n",
    "pub import m.{x, y as z,}\npub type Bytes = View<u8>\n",
    "type A = Result<void, IoError>\ntype B = [[u8; 2]; 3]\nimport s as t\n",
    "import records.{version as current}\n// c\ntype T =\n    [View<u8>; n]\r\n",
};

template <std::size_t Count>
[[nodiscard]] std::string random_pieces(std::mt19937_64& rng,
                                        const std::array<const char*, Count>& pieces,
                                        std::size_t most) {
    const std::size_t count = rng() % (most + 1);
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += pieces.at(rng() % pieces.size());
        // Most pieces are separated, so that names do not run together all the time.
        if (rng() % 4 != 0) {
            text += ' ';
        }
    }
    return text;
}

[[nodiscard]] std::string mutated(std::mt19937_64& rng) {
    std::string text = kSeedSources.at(rng() % kSeedSources.size());
    const std::size_t edits = 1 + (rng() % 3);
    for (std::size_t edit = 0; edit < edits; ++edit) {
        const std::size_t at = rng() % (text.size() + 1);
        if (rng() % 2 == 0 && at < text.size()) {
            text.erase(at, 1 + (rng() % 3));
        } else {
            text.insert(at, kTokenPieces.at(rng() % kTokenPieces.size()));
        }
    }
    return text;
}

[[nodiscard]] bool same_diagnostic(const nex::Diagnostic& left, const nex::Diagnostic& right) {
    const nex::Span left_span = span_of(left);
    const nex::Span right_span = span_of(right);
    return left.code == right.code && left.severity == right.severity &&
           left.message == right.message && left_span.file == right_span.file &&
           left_span.begin == right_span.begin && left_span.end == right_span.end &&
           left.related.empty() && right.related.empty() && left.help == right.help;
}

// A line per node of every category: its span and which alternative it holds. Two parses of one
// text give the same string.
[[nodiscard]] std::string fingerprint(const nex::SyntaxTree& tree) {
    std::string out;
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        const nex::DeclNode& node = tree.decl(DeclId{.index = index});
        out += std::format("d{} {}..{} #{}\n", index, node.span.begin, node.span.end,
                           node.data.index());
    }
    for (std::uint32_t index = 0; index < tree.type_count(); ++index) {
        const nex::TypeNode& node = tree.type(TypeId{.index = index});
        out += std::format("t{} {}..{} #{}\n", index, node.span.begin, node.span.end,
                           node.data.index());
    }
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        const nex::ExprNode& node = tree.expr(ExprId{.index = index});
        out += std::format("e{} {}..{} #{}\n", index, node.span.begin, node.span.end,
                           node.data.index());
    }
    for (const DeclId item : tree.items()) {
        out += std::format("item {}\n", item.index);
    }
    return out;
}

void expect_same_diagnostics(const Parsed& left, const Parsed& right) {
    ASSERT_EQ(left.result.diagnostics.size(), right.result.diagnostics.size());
    for (const auto [left_diagnostic, right_diagnostic] :
         std::views::zip(left.result.diagnostics, right.result.diagnostics)) {
        EXPECT_TRUE(same_diagnostic(left_diagnostic, right_diagnostic));
    }
}

void expect_same_stats(const nex::ParseStats& left, const nex::ParseStats& right) {
    EXPECT_EQ(left.cursor_steps, right.cursor_steps);
    EXPECT_EQ(left.nodes_created, right.nodes_created);
    EXPECT_EQ(left.tokens_skipped, right.tokens_skipped);
}

// A span of the tree or of a diagnostic names this file and lies inside it.
void expect_span_inside(const Parsed& parsed, nex::Span span, std::size_t size) {
    EXPECT_EQ(span.file, parsed.fixture.id);
    EXPECT_LE(span.begin, span.end);
    EXPECT_LE(span.end, size);
}

// The diagnostics ascend by offset and are errors with a lexical or a syntax code. Returns how
// many of them are syntax diagnostics.
[[nodiscard]] std::size_t check_diagnostics(const Parsed& parsed, std::size_t size) {
    std::size_t syntax_diagnostics = 0;
    std::uint32_t previous_begin = 0;
    for (const nex::Diagnostic& diagnostic : parsed.result.diagnostics) {
        const nex::Span span = span_of(diagnostic);
        expect_span_inside(parsed, span, size);
        EXPECT_GE(span.begin, previous_begin);
        previous_begin = span.begin;
        EXPECT_EQ(diagnostic.severity, nex::Severity::error);
        const bool lexical = diagnostic.code == nex::codes::kMalformedToken;
        EXPECT_TRUE(lexical || diagnostic.code == nex::kUnexpectedToken ||
                    diagnostic.code == nex::kNestingTooDeep);
        syntax_diagnostics += lexical ? 0U : 1U;
    }
    EXPECT_LE(syntax_diagnostics, parsed.result.parse_stats.error_regions);
    return syntax_diagnostics;
}

void expect_node_spans(const Parsed& parsed, std::size_t size) {
    const nex::SyntaxTree& tree = tree_of(parsed);
    for (std::uint32_t index = 0; index < tree.decl_count(); ++index) {
        expect_span_inside(parsed, tree.span(tree.decl(DeclId{.index = index}).span), size);
    }
    for (std::uint32_t index = 0; index < tree.type_count(); ++index) {
        expect_span_inside(parsed, tree.span(tree.type(TypeId{.index = index}).span), size);
    }
    for (std::uint32_t index = 0; index < tree.expr_count(); ++index) {
        expect_span_inside(parsed, tree.span(tree.expr(ExprId{.index = index}).span), size);
    }
}

// The items are in the tree, ordered and disjoint. The result is how many of them are error
// declarations.
[[nodiscard]] std::size_t count_ordered_items(const Parsed& parsed) {
    const nex::SyntaxTree& tree = tree_of(parsed);
    const std::span<const DeclId> items = tree.items();
    std::size_t error_decls = 0;
    for (std::size_t index = 0; index < items.size(); ++index) {
        EXPECT_TRUE(tree.contains(items[index]));
        if (is_error_decl(tree.decl(items[index]))) {
            ++error_decls;
        }
        if (index + 1 < items.size()) {
            EXPECT_LE(tree.decl(items[index]).span.end, tree.decl(items[index + 1]).span.begin);
        }
    }
    return error_decls;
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

// An error declaration may be anywhere among the items (the parse goes on after an error), and
// there are no more error nodes than regions. A syntax diagnostic is in an error node, so there is
// one when there is a diagnostic.
void expect_items(const Parsed& parsed, std::size_t syntax_diagnostics) {
    const std::size_t error_nodes =
        count_ordered_items(parsed) + count_error_statements(tree_of(parsed));
    const nex::ParseStats& stats = parsed.result.parse_stats;
    EXPECT_LE(error_nodes, stats.error_regions);
    EXPECT_EQ(error_nodes == 0, stats.error_regions == 0 || stats.tokens_skipped == 0);
    if (syntax_diagnostics > 0) {
        EXPECT_GT(error_nodes, 0U);
    }
}

// The work counter is the number of nodes in the tree when no region was entered, and at least that
// many when one was: the nodes of a failed item are created and then rolled back out of the tree.
void expect_node_count(const Parsed& parsed) {
    const nex::SyntaxTree& tree = tree_of(parsed);
    const std::uint64_t in_tree = std::uint64_t{tree.decl_count()} + tree.stmt_count() +
                                  tree.expr_count() + tree.type_count() + tree.pattern_count();
    EXPECT_EQ(tree.node_count(), in_tree);
    if (parsed.result.parse_stats.error_regions == 0) {
        EXPECT_EQ(parsed.result.parse_stats.nodes_created, in_tree);
    } else {
        EXPECT_GE(parsed.result.parse_stats.nodes_created, in_tree);
    }
}

void expect_cursor_steps(const Parsed& parsed) {
    const std::size_t tokens =
        nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens.size();
    EXPECT_GE(parsed.result.parse_stats.cursor_steps, tokens);
}

// The tokens that error nodes stand for are counted, and none when the tree has no error node.
void expect_skipped_accounting(const Parsed& parsed) {
    const std::vector<nex::Token> tokens =
        nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens;
    ASSERT_GE(tokens.size(), 1U);
    EXPECT_LT(parsed.result.parse_stats.tokens_skipped, tokens.size());
}

// What holds for every source: parse returns, a second parse gives the same result, the
// diagnostics ascend by offset and name this file, there are no more syntax diagnostics than error
// regions, every span of the tree is inside the file, the items are ordered and disjoint, and the
// counts add up.
void expect_parse_invariants(std::string_view text) {
    SCOPED_TRACE(text);
    const Parsed parsed = parse_checked(std::string{text});
    const Parsed again = parse_checked(std::string{text});
    expect_same_diagnostics(parsed, again);
    expect_same_stats(parsed.result.parse_stats, again.result.parse_stats);
    EXPECT_EQ(fingerprint(tree_of(parsed)), fingerprint(tree_of(again)));

    const std::size_t syntax_diagnostics = check_diagnostics(parsed, text.size());
    expect_node_spans(parsed, text.size());
    expect_items(parsed, syntax_diagnostics);
    expect_node_count(parsed);
    // Every node is reachable from items() exactly once: validate_syntax, in parse_checked.
    expect_cursor_steps(parsed);
    expect_skipped_accounting(parsed);
}

TEST(ParserProperties, RandomLexicalSourcesAlwaysParseAndAreDeterministic) {
    std::seed_seq seed{0x70617273U, 0x6C657831U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        expect_parse_invariants(random_pieces(rng, kLexicalPieces, 23));
    }
}

TEST(ParserProperties, RandomTokenSoupAlwaysParsesAndIsDeterministic) {
    std::seed_seq seed{0x70617273U, 0x6C657832U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        expect_parse_invariants(random_pieces(rng, kTokenPieces, 24));
    }
}

TEST(ParserProperties, MutatedValidSourcesAlwaysParseAndAreDeterministic) {
    std::seed_seq seed{0x70617273U, 0x6C657833U};
    std::mt19937_64 rng{seed};
    for (int round = 0; round < 20000; ++round) {
        expect_parse_invariants(mutated(rng));
    }
}

TEST(ParserProperties, TheSeedSourcesThemselvesAreValid) {
    for (const char* source : kSeedSources) {
        SCOPED_TRACE(source);
        const Parsed parsed = parse_checked(source);
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        EXPECT_GT(tree_of(parsed).items().size(), 0U);
    }
}

// ----- Linear work -----

[[nodiscard]] std::string repeated_items(std::string_view item, std::size_t count) {
    std::string text;
    text.reserve(item.size() * count);
    for (std::size_t index = 0; index < count; ++index) {
        text += item;
    }
    return text;
}

TEST(ParserScaling, CursorStepsStayLinearOnAHundredThousandItems) {
    // The bound of the plan: at most four steps for each token, and a fixed allowance.
    for (const std::string_view item : {"type T = u8\n", "pub type T = Option<[u8; 4]>\n",
                                        "import a.b.{x, y as z,}\n", "import records as rec\n"}) {
        SCOPED_TRACE(std::string{item});
        const Parsed parsed = parse_checked(repeated_items(item, 100000));
        EXPECT_TRUE(parsed.result.diagnostics.empty());
        EXPECT_EQ(tree_of(parsed).items().size(), 100000U);
        const std::size_t tokens =
            nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens.size();
        EXPECT_LE(parsed.result.parse_stats.cursor_steps, (4 * tokens) + 1024);
    }
}

TEST(ParserScaling, CursorStepsStayLinearWhenTheFirstItemFailsOnALongFile) {
    // The failed item and the recovery are linear too, and the items after it are all parsed.
    const std::string text = "import a.*\n" + repeated_items("type T = u8\n", 100000);
    const Parsed parsed = parse_checked(text);
    ASSERT_EQ(parsed.result.diagnostics.size(), 1U);
    EXPECT_EQ(tree_of(parsed).items().size(), 100001U);
    const std::size_t tokens =
        nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens.size();
    EXPECT_LE(parsed.result.parse_stats.cursor_steps, (4 * tokens) + 1024);
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 4U);
}

TEST(ParserScaling, CursorStepsStayLinearWhenEveryItemFails) {
    // One region and one diagnostic for each of 100,000 items, and the work stays linear.
    const Parsed parsed = parse_checked(repeated_items("import a.*\n", 100000));
    EXPECT_EQ(parsed.result.diagnostics.size(), 100000U);
    EXPECT_EQ(tree_of(parsed).items().size(), 100000U);
    EXPECT_EQ(parsed.result.parse_stats.error_regions, 100000U);
    EXPECT_EQ(parsed.result.parse_stats.tokens_skipped, 400000U);
    const std::size_t tokens =
        nex::lex(parsed.fixture.map, parsed.fixture.id).value().tokens.size();
    EXPECT_LE(parsed.result.parse_stats.cursor_steps, (4 * tokens) + 1024);
}

}  // namespace
