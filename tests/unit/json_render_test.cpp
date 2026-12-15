// The JSON document of render_json: golden strings for each shape that docs/contracts/diagnostics-
// json.md names, the escape table, parse-back of ill-formed text, and validation against
// docs/contracts/diagnostics.schema.json with negative controls that prove the check can fail.
// Each golden string is the whole document, character for character.
#include "support/diagnostic.hpp"
#include "support/json_render.hpp"
#include "support/source_map.hpp"
#include "support/utf8.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json-schema.hpp>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <source_location>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

// A diagnostic with no related locations and no help. The tests add the parts they need.
[[nodiscard]] nex::Diagnostic make_diagnostic(nex::DiagnosticCode code, nex::Severity severity,
                                              std::string message, nex::Location primary) {
    return nex::Diagnostic{.code = code,
                           .severity = severity,
                           .message = std::move(message),
                           .primary = std::move(primary),
                           .related = {},
                           .help = std::nullopt};
}

// Renders one error with the given message and a path-only location, which needs no source map.
[[nodiscard]] std::string render_message(std::string_view message) {
    const std::array diagnostics{make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error,
                                                 std::string{message},
                                                 nex::PathOnly{.path = "src/m.nex"})};
    return nex::render_json(nex::SourceMap{}, diagnostics);
}

// Parses a document without exceptions. The caller checks is_discarded before it reads the result.
[[nodiscard]] nlohmann::json parse_document(std::string_view text) {
    return nlohmann::json::parse(text, nullptr, false);
}

// The message of the first diagnostic of a document.
[[nodiscard]] std::string first_message(const nlohmann::json& document) {
    return document.at("diagnostics").at(0U).at("message").get<std::string>();
}

// This file is tests/unit/json_render_test.cpp, so the repository root is three directories up.
[[nodiscard]] fs::path schema_path() {
    const fs::path here{std::source_location::current().file_name()};
    return here.parent_path().parent_path().parent_path() / "docs" / "contracts" /
           "diagnostics.schema.json";
}

// Counts the errors that the schema validator reports. It keeps no messages: a count is enough
// to fail a test.
class CountingErrors final : public nlohmann::json_schema::basic_error_handler {
public:
    void error(const nlohmann::json::json_pointer& /*pointer*/, const nlohmann::json& /*instance*/,
               const std::string& /*message*/) override {
        ++count_;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
    std::size_t count_ = 0;
};

// Sets the validator's root schema to the checked-in schema. False when the file cannot be read
// or is not JSON.
[[nodiscard]] bool use_checked_in_schema(nlohmann::json_schema::json_validator& validator) {
    const std::ifstream input{schema_path()};
    if (!input.is_open()) {
        return false;
    }
    std::ostringstream text;
    text << input.rdbuf();
    const nlohmann::json schema = parse_document(text.view());
    if (schema.is_discarded()) {
        return false;
    }
    validator.set_root_schema(schema);
    return true;
}

// The number of errors that the validator reports for the document. Zero means it conforms.
[[nodiscard]] std::size_t schema_errors(const nlohmann::json_schema::json_validator& validator,
                                        const nlohmann::json& document) {
    CountingErrors handler;
    static_cast<void>(validator.validate(document, handler));
    return handler.count();
}

// The input of the rich document. A struct, because the map must outlive the spans of the list.
struct RichInput {
    nex::SourceMap map;
    std::array<nex::Diagnostic, 3> diagnostics;
};

// Every kind of location in one list: a span that resolves, a path only, and spans that do not
// resolve (a stale id and an unknown id). Related locations, help set and help null, and a message
// that holds all 256 byte values. The first diagnostic has a resolved primary and resolved and
// unresolved related locations, so each negative control can change a member it names.
[[nodiscard]] RichInput rich_input() {
    nex::SourceMap map;
    const nex::FileId source = map.add("src/a.nex", "let x = 1\nlet y = 2\n").value();
    const nex::FileId other = map.add("src/b.nex", "one\ntwo\n").value();
    const nex::FileId stale = map.add("src/old.nex", "old\n").value();
    static_cast<void>(map.replace(stale, "new\n").value());

    std::string every_byte;
    for (std::size_t byte = 0; byte < 256U; ++byte) {
        every_byte.push_back(static_cast<char>(byte));
    }

    nex::Diagnostic resolved =
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error, std::move(every_byte),
                        nex::Span{.file = source, .begin = 4, .end = 5});
    resolved.related = {
        nex::RelatedLocation{.span = nex::Span{.file = other, .begin = 4, .end = 7},
                             .message = "started here"},
        nex::RelatedLocation{.span = nex::Span{.file = stale, .begin = 0, .end = 1},
                             .message = "stale view"},
    };
    resolved.help = "replace the byte";

    nex::Diagnostic unresolved =
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::warning, "stale span",
                        nex::Span{.file = stale, .begin = 0, .end = 1});
    unresolved.help = "fix the id";

    return RichInput{
        .map = std::move(map),
        .diagnostics = {std::move(resolved),
                        make_diagnostic(nex::codes::kCannotReadFile, nex::Severity::error,
                                        "cannot read src/missing.nex",
                                        nex::PathOnly{.path = "src/missing.nex"}),
                        std::move(unresolved)}};
}

// The rendered rich document.
[[nodiscard]] std::string rich_document() {
    const RichInput input = rich_input();
    return nex::render_json(input.map, input.diagnostics);
}

}  // namespace

TEST(JsonRender, ContractExampleIsTheDocumentByteForByte) {
    nex::SourceMap map;
    const nex::FileId file = map.add("src/a.nex", "let x = 1\nlet \xE2( = 1\n").value();
    const std::array diagnostics{make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error,
                                                 "invalid UTF-8 byte sequence",
                                                 nex::Span{.file = file, .begin = 14, .end = 15})};

    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "invalid UTF-8 byte sequence",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 14, "line": 2, "column": 5 },
          "end": { "offset": 15, "line": 2, "column": 6 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
)json";

    EXPECT_EQ(nex::render_json(map, diagnostics), kExpected);
}

TEST(JsonRender, EmptyListIsAnEmptyDiagnosticsArray) {
    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": []
}
)json";

    EXPECT_EQ(nex::render_json(nex::SourceMap{}, std::span<const nex::Diagnostic>{}), kExpected);
}

TEST(JsonRender, TwoDiagnosticsWithRelatedLocationsInTwoFiles) {
    nex::SourceMap map;
    const nex::FileId first_file = map.add("src/a.nex", "let x = 1\nlet y = 2\n").value();
    const nex::FileId second_file = map.add("src/b.nex", "one\ntwo\n").value();

    nex::Diagnostic first =
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error, "first problem",
                        nex::Span{.file = first_file, .begin = 4, .end = 5});
    first.related = {nex::RelatedLocation{
        .span = nex::Span{.file = second_file, .begin = 4, .end = 7}, .message = "started here"}};
    first.help = "rename it";

    nex::Diagnostic second =
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::warning, "second problem",
                        nex::Span{.file = second_file, .begin = 0, .end = 3});
    second.related = {
        nex::RelatedLocation{.span = nex::Span{.file = first_file, .begin = 10, .end = 14},
                             .message = "see here"},
        nex::RelatedLocation{.span = nex::Span{.file = second_file, .begin = 4, .end = 7},
                             .message = "and here"},
    };

    const std::array diagnostics{std::move(first), std::move(second)};
    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "first problem",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 4, "line": 1, "column": 5 },
          "end": { "offset": 5, "line": 1, "column": 6 }
        }
      },
      "related": [
        {
          "message": "started here",
          "location": {
            "path": "src/b.nex",
            "range": {
              "start": { "offset": 4, "line": 2, "column": 1 },
              "end": { "offset": 7, "line": 2, "column": 4 }
            }
          }
        }
      ],
      "help": "rename it"
    },
    {
      "code": "NX0101",
      "severity": "warning",
      "message": "second problem",
      "location": {
        "path": "src/b.nex",
        "range": {
          "start": { "offset": 0, "line": 1, "column": 1 },
          "end": { "offset": 3, "line": 1, "column": 4 }
        }
      },
      "related": [
        {
          "message": "see here",
          "location": {
            "path": "src/a.nex",
            "range": {
              "start": { "offset": 10, "line": 2, "column": 1 },
              "end": { "offset": 14, "line": 2, "column": 5 }
            }
          }
        },
        {
          "message": "and here",
          "location": {
            "path": "src/b.nex",
            "range": {
              "start": { "offset": 4, "line": 2, "column": 1 },
              "end": { "offset": 7, "line": 2, "column": 4 }
            }
          }
        }
      ],
      "help": null
    }
  ]
}
)json";

    EXPECT_EQ(nex::render_json(map, diagnostics), kExpected);
}

TEST(JsonRender, PathOnlyHasANullRangeWithOrWithoutHelp) {
    nex::Diagnostic with_help =
        make_diagnostic(nex::codes::kCannotReadFile, nex::Severity::error,
                        "cannot read src/c.nex: no such file", nex::PathOnly{.path = "src/c.nex"});
    with_help.help = "check the path";
    const std::array diagnostics{std::move(with_help),
                                 make_diagnostic(nex::codes::kCannotReadFile, nex::Severity::error,
                                                 "cannot read src/d.nex: is a directory",
                                                 nex::PathOnly{.path = "src/d.nex"})};

    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0001",
      "severity": "error",
      "message": "cannot read src/c.nex: no such file",
      "location": {
        "path": "src/c.nex",
        "range": null
      },
      "related": [],
      "help": "check the path"
    },
    {
      "code": "NX0001",
      "severity": "error",
      "message": "cannot read src/d.nex: is a directory",
      "location": {
        "path": "src/d.nex",
        "range": null
      },
      "related": [],
      "help": null
    }
  ]
}
)json";

    EXPECT_EQ(nex::render_json(nex::SourceMap{}, diagnostics), kExpected);
}

TEST(JsonRender, UnresolvedPrimaryAndRelatedHaveNullPathAndNullRange) {
    nex::SourceMap map;
    const nex::FileId stale = map.add("src/s.nex", "old\n").value();
    static_cast<void>(map.replace(stale, "new\n").value());

    nex::Diagnostic diagnostic =
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error, "stale primary",
                        nex::Span{.file = stale, .begin = 0, .end = 1});
    diagnostic.related = {
        nex::RelatedLocation{.span = nex::Span{.file = stale, .begin = 0, .end = 1},
                             .message = "stale related"},
        nex::RelatedLocation{
            .span = nex::Span{.file = nex::FileId{.index = 9, .revision = 1}, .begin = 0, .end = 0},
            .message = "unknown file"},
    };

    const std::array diagnostics{std::move(diagnostic)};
    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "stale primary",
      "location": {
        "path": null,
        "range": null
      },
      "related": [
        {
          "message": "stale related",
          "location": {
            "path": null,
            "range": null
          }
        },
        {
          "message": "unknown file",
          "location": {
            "path": null,
            "range": null
          }
        }
      ],
      "help": null
    }
  ]
}
)json";

    EXPECT_EQ(nex::render_json(map, diagnostics), kExpected);
}

TEST(JsonRender, ZeroLengthAndMultiLineSpans) {
    nex::SourceMap map;
    const nex::FileId file = map.add("src/a.nex", "let x = 1\nlet y = 2\n").value();

    const std::array diagnostics{
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::note, "empty span",
                        nex::Span{.file = file, .begin = 5, .end = 5}),
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error, "spans two lines",
                        nex::Span{.file = file, .begin = 4, .end = 14}),
    };
    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "note",
      "message": "empty span",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 5, "line": 1, "column": 6 },
          "end": { "offset": 5, "line": 1, "column": 6 }
        }
      },
      "related": [],
      "help": null
    },
    {
      "code": "NX0101",
      "severity": "error",
      "message": "spans two lines",
      "location": {
        "path": "src/a.nex",
        "range": {
          "start": { "offset": 4, "line": 1, "column": 5 },
          "end": { "offset": 14, "line": 2, "column": 5 }
        }
      },
      "related": [],
      "help": null
    }
  ]
}
)json";

    EXPECT_EQ(nex::render_json(map, diagnostics), kExpected);
}

TEST(JsonRender, EscapeTableIsGolden) {
    // Quote, backslash, BS, FF, LF, CR, TAB, 0x01, 0x1F, DEL, e-acute, euro sign, U+1F600, U+2028
    // (written as it is: it is data, not a control of the JSON grammar) and one ill-formed byte.
    const std::string message{"\"\\\b\f\n\r\t\x01\x1F\x7F\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"
                              "\xE2\x80\xA8\xFF"};

    constexpr std::string_view kPrefix = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": ")json";
    constexpr std::string_view kEscapedMessage =
        R"json(\"\\\b\f\n\r\t\u0001\u001f\u007f)json"
        "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xE2\x80\xA8\xEF\xBF\xBD";
    constexpr std::string_view kSuffix = R"json(",
      "location": {
        "path": "src/m.nex",
        "range": null
      },
      "related": [],
      "help": null
    }
  ]
}
)json";

    std::string expected{kPrefix};
    expected += kEscapedMessage;
    expected += kSuffix;
    EXPECT_EQ(render_message(message), expected);
}

TEST(JsonRender, C1ControlIsWrittenRawInAString) {
    // U+0085 is a valid C1 control. The contract writes it as it is, because JSON is data.
    constexpr std::string_view kPrefix = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "a)json";
    constexpr std::string_view kSuffix = R"json(b",
      "location": {
        "path": "src/m.nex",
        "range": null
      },
      "related": [],
      "help": null
    }
  ]
}
)json";

    const std::string message = std::string{"a"} + "\xC2\x85" + "b";
    const std::string expected = std::string{kPrefix} + "\xC2\x85" + std::string{kSuffix};
    EXPECT_EQ(render_message(message), expected);
}

TEST(JsonRender, AllAsciiBytesParseBackToTheSameMessage) {
    std::string message;
    for (std::size_t byte = 0; byte < 128U; ++byte) {
        message.push_back(static_cast<char>(byte));
    }

    const nlohmann::json document = parse_document(render_message(message));

    ASSERT_FALSE(document.is_discarded());
    EXPECT_EQ(first_message(document), message);
}

TEST(JsonRender, EachByteAboveAsciiAloneIsOneReplacementCharacter) {
    for (std::size_t byte = 0x80U; byte <= 0xFFU; ++byte) {
        const std::string message(1U, static_cast<char>(byte));

        const nlohmann::json document = parse_document(render_message(message));

        ASSERT_FALSE(document.is_discarded()) << "byte " << byte;
        EXPECT_EQ(first_message(document), nex::kReplacementCharacter) << "byte " << byte;
    }
}

TEST(JsonRender, IllFormedRunIsOneReplacementPerByte) {
    // E2 28: a truncated sequence, then "(". E2 82 28: a truncated sequence, a stray continuation
    // byte, then "(".
    constexpr std::string_view kTruncated{"\xE2\x28"};
    constexpr std::string_view kStacked{"\xE2\x82\x28"};

    EXPECT_EQ(first_message(parse_document(render_message(kTruncated))),
              std::format("{}(", nex::kReplacementCharacter));
    EXPECT_EQ(first_message(parse_document(render_message(kStacked))),
              std::format("{0}{0}(", nex::kReplacementCharacter));
}

TEST(JsonRender, EscapesApplyToPathHelpAndRelatedMessageInAThreeDiagnosticList) {
    nex::Diagnostic first = make_diagnostic(nex::codes::kMalformedToken, nex::Severity::error, "m",
                                            nex::PathOnly{.path = "a\"b\\c"});
    first.related = {nex::RelatedLocation{
        .span = nex::Span{.file = nex::FileId{.index = 9, .revision = 1}, .begin = 0, .end = 0},
        .message = "r\tx"}};
    first.help = "h\n";
    const std::vector<nex::Diagnostic> diagnostics{
        first,
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::warning, "w",
                        nex::PathOnly{.path = "b"}),
        make_diagnostic(nex::codes::kMalformedToken, nex::Severity::note, "n",
                        nex::PathOnly{.path = "c"}),
    };

    constexpr std::string_view kExpected = R"json({
  "schema_version": 1,
  "diagnostics": [
    {
      "code": "NX0101",
      "severity": "error",
      "message": "m",
      "location": {
        "path": "a\"b\\c",
        "range": null
      },
      "related": [
        {
          "message": "r\tx",
          "location": {
            "path": null,
            "range": null
          }
        }
      ],
      "help": "h\n"
    },
    {
      "code": "NX0101",
      "severity": "warning",
      "message": "w",
      "location": {
        "path": "b",
        "range": null
      },
      "related": [],
      "help": null
    },
    {
      "code": "NX0101",
      "severity": "note",
      "message": "n",
      "location": {
        "path": "c",
        "range": null
      },
      "related": [],
      "help": null
    }
  ]
}
)json";

    EXPECT_EQ(nex::render_json(nex::SourceMap{}, diagnostics), kExpected);
}

TEST(JsonRender, SameInputGivesTheSameDocument) {
    const RichInput input = rich_input();

    const std::string first = nex::render_json(input.map, input.diagnostics);
    const std::string second = nex::render_json(input.map, input.diagnostics);

    EXPECT_EQ(first, second);
}

TEST(JsonSchema, RichDocumentParsesAndValidatesWithNoErrors) {
    nlohmann::json_schema::json_validator validator;
    ASSERT_TRUE(use_checked_in_schema(validator));

    const nlohmann::json document = parse_document(rich_document());

    ASSERT_FALSE(document.is_discarded());
    EXPECT_EQ(schema_errors(validator, document), 0U);
}

TEST(JsonSchema, NullPathAndNullRangeAreAccepted) {
    nlohmann::json_schema::json_validator validator;
    ASSERT_TRUE(use_checked_in_schema(validator));
    constexpr std::string_view kText{
        R"json({"schema_version":1,"diagnostics":[{"code":"NX0101","severity":"error","message":"m","location":{"path":null,"range":null},"related":[{"message":"r","location":{"path":null,"range":null}}],"help":null},{"code":"NX0001","severity":"error","message":"m","location":{"path":"src/c.nex","range":null},"related":[],"help":null}]})json"};

    const nlohmann::json document = parse_document(kText);

    ASSERT_FALSE(document.is_discarded());
    EXPECT_EQ(schema_errors(validator, document), 0U);
}

TEST(JsonSchema, NullPathWithARangeIsRejected) {
    nlohmann::json_schema::json_validator validator;
    ASSERT_TRUE(use_checked_in_schema(validator));
    nlohmann::json document = parse_document(rich_document());
    ASSERT_FALSE(document.is_discarded());
    ASSERT_EQ(schema_errors(validator, document), 0U);

    // The first diagnostic's primary has a resolved range. A null path with that range breaks the
    // rule that a null path has a null range.
    document["diagnostics"][0]["location"]["path"] = nullptr;

    EXPECT_GT(schema_errors(validator, document), 0U);
}

TEST(JsonSchema, LineAndColumnUpToTheFileSizePlusOneAreAccepted) {
    nlohmann::json_schema::json_validator validator;
    ASSERT_TRUE(use_checked_in_schema(validator));
    nlohmann::json document = parse_document(rich_document());
    ASSERT_FALSE(document.is_discarded());
    // A file of 4294967295 bytes: its end can be at offset 4294967295, and at line or column
    // 4294967296, one more than the offset.
    nlohmann::json& end = document["diagnostics"][0]["location"]["range"]["end"];
    end["offset"] = 4294967295;
    end["line"] = 4294967296;
    end["column"] = 4294967296;

    EXPECT_EQ(schema_errors(validator, document), 0U);
}

TEST(JsonSchema, NegativeControlsAreRejected) {
    nlohmann::json_schema::json_validator validator;
    ASSERT_TRUE(use_checked_in_schema(validator));
    const nlohmann::json base = parse_document(rich_document());
    ASSERT_FALSE(base.is_discarded());
    // The base conforms, so every failure below comes from the mutation that names it.
    ASSERT_EQ(schema_errors(validator, base), 0U);

    struct Mutation {
        std::string_view name;
        void (*apply)(nlohmann::json&);
    };

    constexpr auto kMutations = std::to_array<Mutation>({
        {.name = "schema_version is 2",
         .apply = [](nlohmann::json& document) { document["schema_version"] = 2; }},
        {.name = "schema_version missing",
         .apply = [](nlohmann::json& document) { document.erase("schema_version"); }},
        {.name = "diagnostics not an array",
         .apply = [](nlohmann::json& document) { document["diagnostics"] = "none"; }},
        {.name = "extra top-level member",
         .apply = [](nlohmann::json& document) { document["extra"] = 1; }},
        {.name = "diagnostic without help",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0].erase("help"); }},
        {.name = "extra member in a diagnostic",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0]["extra"] = true; }},
        {.name = "code NX101",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0]["code"] = "NX101"; }},
        {.name = "code nx0101",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0]["code"] = "nx0101"; }},
        {.name = "severity fatal",
         .apply =
             [](nlohmann::json& document) { document["diagnostics"][0]["severity"] = "fatal"; }},
        {.name = "line 0",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["line"] = 0;
             }},
        {.name = "column 0",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["column"] = 0;
             }},
        {.name = "offset -1",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["offset"] = -1;
             }},
        {.name = "location without range",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"].erase("range");
             }},
        {.name = "related entry without message",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["related"][0].erase("message");
             }},
        {.name = "path is a number",
         .apply =
             [](nlohmann::json& document) { document["diagnostics"][0]["location"]["path"] = 7; }},
        {.name = "extra member in a position",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["extra"] = 1;
             }},
        {.name = "extra member in a location",
         .apply =
             [](nlohmann::json& document) { document["diagnostics"][0]["location"]["extra"] = 1; }},
        {.name = "extra member in a related entry",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["related"][0]["extra"] = 1;
             }},
        {.name = "help is a number",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0]["help"] = 3; }},
        {.name = "range is a string",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"] = "1:1";
             }},
        {.name = "line above 2^32",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["line"] = 4294967297;
             }},
        {.name = "column above 2^32",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["column"] = 4294967297;
             }},
        {.name = "offset above 2^32-1",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"]["offset"] = 4294967296;
             }},
        {.name = "diagnostics missing",
         .apply = [](nlohmann::json& document) { document.erase("diagnostics"); }},
        {.name = "code missing",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0].erase("code"); }},
        {.name = "severity missing",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0].erase("severity"); }},
        {.name = "message missing",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0].erase("message"); }},
        {.name = "location missing",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0].erase("location"); }},
        {.name = "related missing",
         .apply = [](nlohmann::json& document) { document["diagnostics"][0].erase("related"); }},
        {.name = "path missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"].erase("path");
             }},
        {.name = "start missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"].erase("start");
             }},
        {.name = "end missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"].erase("end");
             }},
        {.name = "offset missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"].erase("offset");
             }},
        {.name = "line missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"].erase("line");
             }},
        {.name = "column missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["location"]["range"]["start"].erase("column");
             }},
        {.name = "related location missing",
         .apply =
             [](nlohmann::json& document) {
                 document["diagnostics"][0]["related"][0].erase("location");
             }},
    });

    for (const Mutation& mutation : kMutations) {
        nlohmann::json mutated = base;
        mutation.apply(mutated);
        EXPECT_GT(schema_errors(validator, mutated), 0U) << mutation.name;
    }
}
