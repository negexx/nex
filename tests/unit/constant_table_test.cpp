// The values of constants and literals, and the payload types of enum cases, that the analysis
// keeps for lowering.
#include "analysis/analysis.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::ConstantArray;
using nex::analysis::ConstantCase;
using nex::analysis::ConstantField;
using nex::analysis::ConstantId;
using nex::analysis::ConstantInteger;
using nex::analysis::ConstantPart;
using nex::analysis::ConstantStruct;
using nex::analysis::ConstantTable;
using nex::analysis::ConstantValue;
using nex::analysis::integer_literal;
using nex::analysis::text_literal;

// The checker keeps the constants only when it is asked to.
constexpr nex::analysis::Options kKeep{.keep_constants = true};

// One module "main", which has no diagnostic.
[[nodiscard]] Typed clean(std::string text) {
    Typed typed = type_check({{.path = "main", .text = std::move(text)}}, kKeep);
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    return typed;
}

[[nodiscard]] std::string_view name_of(const Typed& typed, nex::names::SymbolId symbol) {
    return nex::names::symbol(typed.checked.resolution, symbol).name;
}

// One value, by the texts of those before it. A part that is not before it reads "?".
[[nodiscard]] std::string text_of(const Typed& typed, const ConstantValue& value,
                                  const std::vector<std::string>& before) {
    const auto text_at = [&before](ConstantId id) {
        return id.index < before.size() ? before[id.index] : std::string{"?"};
    };
    std::string text;
    const auto add = [&text](const std::string& part) {
        text += text.empty() ? part : ", " + part;
    };
    if (const auto* integer = std::get_if<ConstantInteger>(&value)) {
        return std::format("{}{}", integer->negative ? "-" : "", integer->magnitude);
    }
    if (const auto* truth = std::get_if<bool>(&value)) {
        return std::format("{}", *truth);
    }
    if (const auto* string = std::get_if<std::string>(&value)) {
        return std::format("'{}'", *string);
    }
    if (const auto* array = std::get_if<ConstantArray>(&value)) {
        for (const ConstantPart& part : array->parts) {
            add((part.spread ? ".." : "") + text_at(part.value));
        }
        return std::format("[{}]", text);
    }
    if (const auto* fields = std::get_if<ConstantStruct>(&value)) {
        for (const ConstantField& field : fields->given) {
            add(std::format("{}: {}", name_of(typed, field.field), text_at(field.value)));
        }
        return std::format("{{{}}}", text);
    }
    if (const auto* made = std::get_if<ConstantCase>(&value)) {
        for (const ConstantId part : made->payload) {
            add(text_at(part));
        }
        return std::format(".{}({})", name_of(typed, made->symbol), text);
    }
    return "unsupported";
}

// The constants by name, each with the text of its value. Only for tables with no long sharing.
[[nodiscard]] std::map<std::string, std::string> constants_of(const Typed& typed) {
    const ConstantTable& table = typed.analysis.constants;
    std::vector<std::string> texts;
    texts.reserve(table.values.size());
    for (const ConstantValue& value : table.values) {
        texts.push_back(text_of(typed, value, texts));
    }
    std::map<std::string, std::string> shown;
    for (const auto& [symbol, id] : table.constants) {
        const bool known = id.index < texts.size();
        EXPECT_TRUE(shown.emplace(name_of(typed, symbol), known ? texts[id.index] : "?").second);
    }
    return shown;
}

using Shown = std::map<std::string, std::string>;

TEST(ConstantTable, Scalars) {
    EXPECT_EQ(constants_of(clean("const a: u8 = 0x1F\n"
                                 "const b = 2 + 3 * 4\n"
                                 "const zero: i8 = -0\n"
                                 "const least: i64 = -9223372036854775808\n"
                                 "const most: u64 = 18446744073709551615\n"
                                 "const yes = !false\n"
                                 "const no = yes && 1 > 2\n")),
              (Shown{{"a", "31"},
                     {"b", "14"},
                     {"zero", "0"},
                     {"least", "-9223372036854775808"},
                     {"most", "18446744073709551615"},
                     {"yes", "true"},
                     {"no", "false"}}));
}

// What the IR has no value for is told from a value, and stops nothing beside it.
TEST(ConstantTable, FloatsAndWideIntegersAreUnsupported) {
    EXPECT_EQ(constants_of(clean("const f: f32 = 1.5\n"
                                 "const wide = 18446744073709551615 + 1\n"
                                 "const low = -18446744073709551615 - 1\n"
                                 "const back = wide - 1\n"
                                 "const mixed = [1.5, 2.5]\n")),
              (Shown{{"f", "unsupported"},
                     {"wide", "unsupported"},
                     {"low", "unsupported"},
                     {"back", "18446744073709551615"},
                     {"mixed", "[unsupported, unsupported]"}}));
}

TEST(ConstantTable, StringsAreDecoded) {
    EXPECT_EQ(
        constants_of(clean("const plain = \"abc\"\n"
                           "const escaped = (\"a\\n\\\"b\\\\n\")\n"
                           "const same = plain\n"
                           "const empty: str = \"\"\n")),
        (Shown{
            {"plain", "'abc'"}, {"escaped", "'a\n\"b\\n'"}, {"same", "'abc'"}, {"empty", "''"}}));
}

// A string is that of the module which writes it, whoever reads it.
TEST(ConstantTable, AStringOfAnotherModule) {
    const Typed typed =
        type_check({{.path = "far",
                     .text = "// a line that moves the literal\npub const word = \"far off\"\n"},
                    {.path = "main", .text = "import far\nconst here = far.word\n"}},
                   kKeep);
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    EXPECT_EQ(constants_of(typed), (Shown{{"word", "'far off'"}, {"here", "'far off'"}}));
}

// The fields are in the order of the literal.
TEST(ConstantTable, ArraysStructsAndCases) {
    EXPECT_EQ(constants_of(clean("struct P { x: u8, y: [u8; 2], z: u8 = 7 }\n"
                                 "enum E { bad, worse(u8, bool) }\n"
                                 "const part: [u8; 2] = [1, 2]\n"
                                 "const all: [u8; 4] = [0, ..part, 3]\n"
                                 "const nested: [[u8; 2]; 2] = [part, [3, 4]]\n"
                                 "const none: [u8; 0] = []\n"
                                 "const p = P { y: part, x: 5 }\n"
                                 "const e: E = .worse(9, true)\n"
                                 "const b = E.bad\n"
                                 "const o: Option<u8> = .some(p.x)\n"
                                 "const n: Option<u8> = .none\n")),
              (Shown{{"part", "[1, 2]"},
                     {"all", "[0, ..[1, 2], 3]"},
                     {"nested", "[[1, 2], [3, 4]]"},
                     {"none", "[]"},
                     {"p", "{y: [1, 2], x: 5}"},
                     {"e", ".worse(9, true)"},
                     {"b", ".bad()"},
                     {"o", ".some(5)"},
                     {"n", ".none()"}}));
}

// A plain check does not pay for what only lowering reads.
TEST(ConstantTable, NothingIsKeptUnlessAsked) {
    const Typed typed = type_check({{.path = "main", .text = "const a: u8 = 1\n"}});
    EXPECT_TRUE(typed.analysis.constants.values.empty());
    EXPECT_TRUE(typed.analysis.constants.constants.empty());
}

TEST(ConstantTable, ConstantsOfBlocksAreKept) {
    EXPECT_EQ(constants_of(clean("fn f() -> u8 {\n"
                                 "    const inner: u8 = outer + 1\n"
                                 "    let other: u8 = 3\n"
                                 "    return inner\n"
                                 "}\n"
                                 "const outer: u8 = 4\n")),
              (Shown{{"inner", "5"}, {"outer", "4"}}));
}

// Neither a length, an assert nor a default is a constant, nor is what evaluating one left behind.
TEST(ConstantTable, OnlyWhatAConstantReachesIsKept) {
    const Typed typed = clean("struct S { n: u8 = 9 }\n"
                              "fn f(a: [u8; 2 + 2]) {}\n"
                              "comptime assert(10 + 20 == 30)\n"
                              "comptime assert(S {}.n == 9)\n"
                              "const sum = 40 + 2\n");
    EXPECT_EQ(constants_of(typed), (Shown{{"sum", "42"}}));
    EXPECT_EQ(typed.analysis.constants.values.size(), 1U);
}

TEST(ConstantTable, AConstantWithoutAValueHasNoEntry) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "const bad: u8 = 1 / 0\n"
                                             "const reads = bad\n"
                                             "const good: u8 = 1\n"}},
                                   kKeep);
    EXPECT_EQ(typed.analysis.diagnostics.size(), 1U);
    EXPECT_EQ(constants_of(typed), (Shown{{"good", "1"}}));
}

// The one value that every part of an array has, where that comes before the array itself.
[[nodiscard]] std::optional<ConstantId> only_part(const ConstantTable& table, ConstantId id) {
    const auto* array = std::get_if<ConstantArray>(&table.values[id.index]);
    if (array == nullptr || array->parts.empty()) {
        return std::nullopt;
    }
    const ConstantId first = array->parts.front().value;
    const bool same = std::ranges::all_of(
        array->parts, [first](const ConstantPart& part) { return part.value == first; });
    return same && first < id ? std::optional{first} : std::nullopt;
}

// Each array spreads the one before it twice, so the last has 2^60 elements. The table has one
// value for each of the 60 arrays and one for the element of the first.
TEST(ConstantTable, AChainOfSharedSpreadsStaysSmall) {
    constexpr std::size_t kLength = 60;
    std::string text{"const a0 = [7]\n"};
    for (std::size_t at = 1; at <= kLength; ++at) {
        std::format_to(std::back_inserter(text), "const a{0} = [..a{1}, ..a{1}]\n", at, at - 1);
    }
    const Typed typed = clean(std::move(text));
    const ConstantTable& table = typed.analysis.constants;
    EXPECT_EQ(table.constants.size(), kLength + 1);
    ASSERT_EQ(table.values.size(), kLength + 2);
    for (const auto& [symbol, id] : table.constants) {
        EXPECT_TRUE(only_part(table, id)) << name_of(typed, symbol);
    }
}

TEST(ConstantTable, PayloadTypesOfTheCases) {
    const Typed typed = clean("enum E { bad, worse(u8, [bool; 2]) }\n"
                              "enum G<T> { one(T) }\n");
    std::map<std::string, std::vector<std::string>> shown;
    for (const auto& [symbol, types] : typed.analysis.payloads) {
        std::vector<std::string>& texts = shown[std::string{name_of(typed, symbol)}];
        for (const nex::analysis::TypeRef type : types) {
            texts.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
        }
    }
    EXPECT_EQ(shown, (std::map<std::string, std::vector<std::string>>{
                         {"bad", {}}, {"worse", {"u8", "[bool; 2]"}}, {"one", {"T"}}}));
}

struct IntegerRow {
    std::string_view text;
    std::optional<ConstantInteger> expected;
};

TEST(ConstantTable, IntegerLiterals) {
    constexpr std::uint64_t kMost = std::numeric_limits<std::uint64_t>::max();
    const std::vector<IntegerRow> rows{
        {.text = "0", .expected = ConstantInteger{.magnitude = 0}},
        {.text = "1_000", .expected = ConstantInteger{.magnitude = 1000}},
        {.text = "0xfF", .expected = ConstantInteger{.magnitude = 255}},
        {.text = "0b101", .expected = ConstantInteger{.magnitude = 5}},
        {.text = "18446744073709551615", .expected = ConstantInteger{.magnitude = kMost}},
        {.text = "18446744073709551616", .expected = std::nullopt},
        {.text = "-9223372036854775808",
         .expected = ConstantInteger{.magnitude = 9223372036854775808U, .negative = true}},
        {.text = "-0", .expected = ConstantInteger{.magnitude = 0}},
        {.text = "- ((0x10))", .expected = ConstantInteger{.magnitude = 16, .negative = true}},
        {.text = "-(5 // not 6\n)", .expected = ConstantInteger{.magnitude = 5, .negative = true}},
        {.text = "1.5", .expected = std::nullopt},
        {.text = "-1.5", .expected = std::nullopt},
        {.text = "true", .expected = std::nullopt},
        {.text = "\"1\"", .expected = std::nullopt},
        {.text = "", .expected = std::nullopt},
    };
    for (const IntegerRow& row : rows) {
        EXPECT_EQ(integer_literal(row.text), row.expected) << row.text;
    }
}

TEST(ConstantTable, TextLiterals) {
    EXPECT_EQ(text_literal(R"("")"), "");
    EXPECT_EQ(text_literal(R"("plain")"), "plain");
    EXPECT_EQ(text_literal(R"("\n\r\t\\\"")"), "\n\r\t\\\"");
    EXPECT_EQ(text_literal(R"("a\0b")"), (std::string{'a', '\0', 'b'}));
    EXPECT_EQ(text_literal(R"("\\n")"), "\\n");           // a backslash, and then an n
    EXPECT_EQ(text_literal("\"\xC3\xA9\""), "\xC3\xA9");  // UTF-8 as it is
}

// Through the parentheses around it, so that lowering reads its elements.
TEST(ConstantTable, AStaticViewNamesItsLiteral) {
    const flow_fixture::Lowered made = flow_fixture::lowered({{.path = "main",
                                                               .text = "const before = [9]\n"
                                                                       "fn signed() -> View<i8> {\n"
                                                                       "    return ([-1, (2)])\n"
                                                                       "}\n"}});
    const nex::analysis::flow::Graph* graph = flow_fixture::graph_of(made, "signed");
    ASSERT_NE(graph, nullptr);
    std::vector<std::string_view> literals;
    for (const nex::analysis::flow::Block& block : graph->blocks) {
        for (const nex::analysis::flow::Instruction& instruction : block.instructions) {
            if (const auto* found = std::get_if<nex::analysis::flow::Static>(&instruction.data)) {
                const nex::SyntaxTree& tree =
                    made.typed.checked.package.modules[graph->module.index].tree;
                const nex::Span span = tree.span(tree.expr(found->literal).span);
                literals.push_back(made.typed.checked.map.text(span.file).value_or("").substr(
                    span.begin, span.end - span.begin));
            }
        }
    }
    EXPECT_EQ(literals, std::vector<std::string_view>{"[-1, (2)]"});
}

}  // namespace
