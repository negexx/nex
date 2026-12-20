// The recorded type arguments of generic uses (slice 6 spec, What slice 7 sees).
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::GenericUse;
using nex::analysis::ListRef;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;

[[nodiscard]] std::vector<Reported> reported(const Typed& typed) {
    return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
}

// The types of a list, in its order.
[[nodiscard]] std::vector<TypeRef> elements(const TypeTable& types, ListRef list) {
    std::vector<TypeRef> found;
    std::vector<ListRef> left{list};  // the nodes to read, the next one last
    while (!left.empty()) {
        const nex::analysis::ListNode node = types.list_node(left.back());
        left.pop_back();
        if (node.height == 0) {
            for (std::size_t at = 0; at < node.count; ++at) {
                found.push_back(nex::analysis::value_at(node, at));
            }
            continue;
        }
        for (std::size_t at = node.count; at-- > 0;) {
            left.push_back(nex::analysis::child_at(node, at));
        }
    }
    return found;
}

// Each type of the list, spelled.
[[nodiscard]] std::vector<std::string> spelled(const Typed& typed, ListRef list) {
    std::vector<std::string> all;
    for (const TypeRef type : elements(typed.analysis.types, list)) {
        all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
    }
    return all;
}

// The one entry of generic_uses whose expression begins on that line of main.
[[nodiscard]] GenericUse use_at(const Typed& typed, std::uint64_t line) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    std::vector<GenericUse> found;
    for (const auto& [expr, use] : typed.analysis.modules.front().generic_uses) {
        const nex::Span span = tree.span(tree.expr(nex::ExprId{.index = expr}).span);
        const auto begin = typed.checked.map.locate(span.file, span.begin);
        if (begin && begin->line == line) {
            found.push_back(use);
        }
    }
    if (found.size() != 1) {
        ADD_FAILURE() << found.size() << " generic uses begin on line " << line;
        return {};
    }
    return found.front();
}

[[nodiscard]] std::string_view name_of(const Typed& typed, const GenericUse& use) {
    return nex::names::symbol(typed.checked.resolution, use.declaration).name;
}

// What generic_types holds for one written type.
struct Written {
    std::vector<std::string> type_arguments;
    std::vector<std::string> arguments;

    friend bool operator==(const Written&, const Written&) = default;
};

// By the text of each written type that generic_types holds.
[[nodiscard]] std::map<std::string, Written> written_types(const Typed& typed) {
    const nex::SyntaxTree& tree = typed.checked.package.modules.front().tree;
    std::map<std::string, Written> all;
    for (const auto& [type, use] : typed.analysis.modules.front().generic_types) {
        const nex::Span span = tree.span(tree.type(nex::TypeId{.index = type}).span);
        const std::string_view text =
            typed.checked.map.text(span.file).value_or(std::string_view{});
        all.emplace(text.substr(span.begin, span.end - span.begin),
                    Written{.type_arguments = spelled(typed, use.type_arguments),
                            .arguments = spelled(typed, use.arguments)});
    }
    return all;
}

TEST(AnalysisGenericTypes, AGenericCallRecordsItsTypeArguments) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn first<A, B>(take a: A, b: B) -> A { return a }\n"
                                             "fn f(x: u8, y: bool) {\n    _ = first(x, y)\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const GenericUse use = use_at(typed, 3);
    EXPECT_EQ(name_of(typed, use), "first");
    EXPECT_TRUE(spelled(typed, use.type_arguments).empty());
    EXPECT_EQ(spelled(typed, use.arguments), (std::vector<std::string>{"u8", "bool"}));
}

TEST(AnalysisGenericTypes, AWrittenGenericTypeRecordsItsArguments) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Box<T> { v: T }\n"
                                             "fn g(b: Box<u8>) {}\n"
                                             "type B = Box<u16>\n"
                                             "fn h(b: B) {}\n"
                                             "enum Maybe<T> { one(T), no }\n"
                                             "fn i(m: Maybe<Box<bool>>) {}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const std::map<std::string, Written> expected{
        {"Box<u8>", {.type_arguments = {"u8"}, .arguments = {}}},
        {"Box<u16>", {.type_arguments = {"u16"}, .arguments = {}}},
        {"B", {.type_arguments = {"u16"}, .arguments = {}}},
        {"Box<bool>", {.type_arguments = {"bool"}, .arguments = {}}},
        {"Maybe<Box<bool>>", {.type_arguments = {"Box<bool>"}, .arguments = {}}},
    };
    EXPECT_EQ(written_types(typed), expected);
}

// A type parameter is interned where it is first written, b: B before a: A here, and the record is
// in the order of the <...>.
TEST(AnalysisGenericTypes, TheArgumentsAreInTheOrderOfTheDeclaration) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn second<A, B>(b: B, a: A) {}\n"
                                             "fn f(x: u8, y: bool) {\n    second(y, x)\n}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    EXPECT_EQ(spelled(typed, use_at(typed, 3).arguments), (std::vector<std::string>{"u8", "bool"}));
}

TEST(AnalysisGenericTypes, AGenericMethodAndAResultFixedCallRecordTheirOwnArguments) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = "struct W {\n    x: u8\n    fn one<U>(a: U) -> U { return a }\n}\n"
                             "fn make<T>() -> Option<T> { return .none }\n"
                             "fn f(w: W, flag: bool) {\n"
                             "    _ = w.one(flag)\n"
                             "    let o: Option<u16> = make()\n"
                             "}\n"}});
    EXPECT_EQ(reported(typed), std::vector<Reported>{});
    const GenericUse method = use_at(typed, 7);
    EXPECT_EQ(name_of(typed, method), "one");
    EXPECT_TRUE(spelled(typed, method.type_arguments).empty());
    EXPECT_EQ(spelled(typed, method.arguments), (std::vector<std::string>{"bool"}));
    const GenericUse made = use_at(typed, 8);
    EXPECT_EQ(name_of(typed, made), "make");
    EXPECT_EQ(spelled(typed, made.arguments), (std::vector<std::string>{"u16"}));
}

// A list is split at any place into its first types and the rest, lists of several nodes included.
TEST(AnalysisGenericTypes, AListIsSplitIntoItsFirstTypesAndTheRest) {
    TypeTable types;
    std::vector<TypeRef> all;
    for (std::size_t at = 0; at < 100; ++at) {
        all.push_back(types.of(at % 2 == 0 ? TypeKind::u8 : TypeKind::boolean));
    }
    all[40] = types.of(TypeKind::u16);
    const ListRef list = types.list(all);
    for (const std::size_t at : {std::size_t{0}, std::size_t{1}, std::size_t{41}, all.size()}) {
        SCOPED_TRACE(at);
        const auto [first, rest] = types.split(list, at);
        const auto cut = all.begin() + static_cast<std::ptrdiff_t>(at);
        EXPECT_EQ(first, types.list(std::vector<TypeRef>(all.begin(), cut)));
        EXPECT_EQ(rest, types.list(std::vector<TypeRef>(cut, all.end())));
    }
}

}  // namespace
