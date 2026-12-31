// The built-in names (slice 4 spec, Built-in names; reference appendix): the table, its symbols and
// the lookups that reach them.
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/context.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using nex::AccessMode;
using nex::Receiver;
using nex::names::BuiltinHome;
using nex::names::BuiltinType;
using nex::names::SymbolId;
using nex::names::SymbolKind;
using Names = std::vector<std::string_view>;

// The names of the built-in types that satisfy the predicate, in table order.
[[nodiscard]] Names types_where(auto predicate) {
    return nex::names::builtin_types() | std::views::filter(predicate) |
           std::views::transform(&BuiltinType::name) | std::ranges::to<Names>();
}

[[nodiscard]] Names names_of_home(BuiltinHome home) {
    return types_where([home](const BuiltinType& type) { return type.home == home; });
}

// The type of that name (ADD_FAILURE when there is none, and then a type with nothing).
[[nodiscard]] BuiltinType type_named(std::string_view name) {
    const auto types = nex::names::builtin_types();
    const auto found = std::ranges::find(types, name, &BuiltinType::name);
    if (found == types.end()) {
        ADD_FAILURE() << "no built-in type " << name;
        return {};
    }
    return *found;
}

// The members of the type of that name, one line each: name, form, result and error.
[[nodiscard]] std::vector<std::string> members_of(std::string_view type_name) {
    std::vector<std::string> lines;
    for (const nex::names::BuiltinMember& member : type_named(type_name).members) {
        std::string_view form = "field";
        if (member.method) {
            form = member.is_static ? "static" : "method";
        }
        lines.push_back(
            member.error.empty()
                ? std::format("{} {} {}", member.name, form, member.result)
                : std::format("{} {} {} {}", member.name, form, member.result, member.error));
    }
    return lines;
}

[[nodiscard]] Names cases_of(std::string_view type_name) {
    return type_named(type_name).cases | std::ranges::to<Names>();
}

[[nodiscard]] std::vector<std::string> function_lines() {
    std::vector<std::string> lines;
    for (const nex::names::BuiltinFunction& function : nex::names::builtin_functions()) {
        lines.push_back(std::format("{} {}", function.name, function.result));
    }
    return lines;
}

// A member or a function as "<name> <result>[<element>](<parameter>, ...)".
[[nodiscard]] std::string row_line(std::string_view name, std::string_view result,
                                   std::string_view element,
                                   std::span<const std::string_view> params) {
    std::string types;
    for (const std::string_view param : params) {
        types += std::format("{}{}", types.empty() ? "" : ", ", param);
    }
    return std::format("{} {}[{}]({})", name, result, element, types);
}

// The names of the symbols of one kind, in symbol order.
[[nodiscard]] Names symbol_names(const nex::names::Resolution& resolution, SymbolKind kind) {
    Names names;
    for (const nex::names::Symbol& symbol : resolution.symbols) {
        if (symbol.kind == kind) {
            names.emplace_back(symbol.name);
        }
    }
    return names;
}

[[nodiscard]] std::string_view receiver_name(Receiver receiver) {
    switch (receiver) {
        case Receiver::none:
            return "-";
        case Receiver::read:
            return "read";
        case Receiver::edit:
            return "edit";
        case Receiver::take:
            return "take";
        case Receiver::static_fn:
            return "static";
    }
    return "?";
}

[[nodiscard]] std::string_view mode_name(AccessMode mode) {
    switch (mode) {
        case AccessMode::implicit_read:
            return "implicit";
        case AccessMode::read:
            return "read";
        case AccessMode::edit:
            return "edit";
        case AccessMode::take:
            return "take";
    }
    return "?";
}

// The member, its receiver and then one mode for each parameter.
[[nodiscard]] std::string modes_line(const BuiltinType& type,
                                     const nex::names::BuiltinMember& member) {
    std::string line =
        std::format("{}.{} {}", type.name, member.name, receiver_name(member.receiver));
    for (const AccessMode mode : member.modes) {
        line += std::format(" {}", mode_name(mode));
    }
    return line;
}

// What the modes of a member agree with in its row.
void expect_modes_agree(const nex::names::BuiltinMember& member) {
    EXPECT_EQ(member.modes.size(), member.params.size()) << member.name;
    EXPECT_EQ(member.is_static, member.receiver == Receiver::static_fn) << member.name;
    EXPECT_EQ(member.method, member.receiver != Receiver::none) << member.name;
}

}  // namespace

TEST(NamesBuiltins, PreludeTypesAreTheTwentyThreeInOrder) {
    EXPECT_EQ(
        names_of_home(BuiltinHome::prelude),
        (Names{"bool", "i8",      "i16",   "i32",    "i64",    "u8",         "u16",      "u32",
               "u64",  "isize",   "usize", "f32",    "f64",    "void",       "str",      "String",
               "View", "ViewMut", "Vec",   "Option", "Result", "AllocError", "Allocator"}));
}

TEST(NamesBuiltins, NumericTypesAreTheIntegersAndFloats) {
    EXPECT_EQ(types_where(&BuiltinType::numeric),
              (Names{"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "isize", "usize", "f32",
                     "f64"}));
}

TEST(NamesBuiltins, FileAndIoErrorLiveInStdFsNotInThePrelude) {
    EXPECT_EQ(names_of_home(BuiltinHome::std_fs), (Names{"File", "IoError"}));
    EXPECT_EQ(names_of_home(BuiltinHome::hidden), (Names{"[T; n]", "expect"}));
}

TEST(NamesBuiltins, GetCloneAndExtendNeedCopyElements) {
    std::vector<std::string> marked;
    for (const BuiltinType& type : nex::names::builtin_types()) {
        for (const nex::names::BuiltinMember& member : type.members) {
            if (member.copy_element) {
                marked.push_back(std::format("{}.{}", type.name, member.name));
            }
        }
    }
    EXPECT_EQ(marked, (std::vector<std::string>{"View.get", "Vec.get", "Vec.clone", "Vec.extend",
                                                "[T; n].get"}));
}

TEST(NamesBuiltins, MembersAndCasesAreThoseOfTheSpecTable) {
    using Lines = std::vector<std::string>;
    EXPECT_EQ(members_of("str"), (Lines{"len field usize", "bytes method View"}));
    EXPECT_EQ(members_of("View"), (Lines{"len field usize", "get method Option"}));
    EXPECT_EQ(members_of("ViewMut"), (Lines{"len field usize"}));
    EXPECT_EQ(members_of("Vec"),
              (Lines{"len field usize", "get method Option", "clear method void",
                     "reserve method void AllocError", "push_reserved method void",
                     "push method void AllocError", "allocator method Allocator",
                     "clone method Vec AllocError", "insert method void AllocError",
                     "remove method T", "extend method void AllocError", "pop method Option",
                     "new static Vec", "new_in static Vec"}));
    EXPECT_EQ(members_of("Allocator"), (Lines{"heap static Allocator"}));
    EXPECT_EQ(members_of("File"), (Lines{"open static File IoError", "close method void IoError"}));
    EXPECT_EQ(members_of("[T; n]"), (Lines{"len field usize", "get method Option"}));
    EXPECT_EQ(members_of("expect"), (Lines{"error method void", "equal method void"}));
    EXPECT_EQ(cases_of("Option"), (Names{"some", "none"}));
    EXPECT_EQ(cases_of("Result"), (Names{"ok", "err"}));
}

TEST(NamesBuiltins, NoOtherTypeHasAMemberOrACase) {
    EXPECT_EQ(types_where([](const BuiltinType& type) { return !type.members.empty(); }),
              (Names{"str", "View", "ViewMut", "Vec", "Allocator", "File", "[T; n]", "expect"}));
    EXPECT_EQ(types_where([](const BuiltinType& type) { return !type.cases.empty(); }),
              (Names{"Option", "Result"}));
}

TEST(NamesBuiltins, FunctionsConstraintsAndAttributesAreThoseOfTheAppendix) {
    EXPECT_EQ(function_lines(),
              (std::vector<std::string>{"print void", "assert void", "replace T"}));
    EXPECT_EQ(nex::names::builtin_constraints() | std::ranges::to<Names>(),
              (Names{"Copy", "Ordered"}));
    EXPECT_EQ(nex::names::builtin_attributes() | std::ranges::to<Names>(),
              (Names{"repr", "export"}));
}

TEST(NamesBuiltins, ResultsAndParametersHaveTheirElementsAndTypes) {
    struct Row {
        std::string_view name;  // "<type>.<member>", or a function
        std::string_view result;
        std::string_view element;
        Names params;
    };

    const std::vector<Row> expected{
        {.name = "str.len", .result = "usize", .element = "", .params = {}},
        {.name = "str.bytes", .result = "View", .element = "u8", .params = {}},
        {.name = "View.len", .result = "usize", .element = "", .params = {}},
        {.name = "View.get", .result = "Option", .element = "T", .params = {"usize"}},
        {.name = "ViewMut.len", .result = "usize", .element = "", .params = {}},
        {.name = "Vec.len", .result = "usize", .element = "", .params = {}},
        {.name = "Vec.get", .result = "Option", .element = "T", .params = {"usize"}},
        {.name = "Vec.clear", .result = "void", .element = "", .params = {}},
        {.name = "Vec.reserve", .result = "void", .element = "", .params = {"usize"}},
        {.name = "Vec.push_reserved", .result = "void", .element = "", .params = {"T"}},
        {.name = "Vec.push", .result = "void", .element = "", .params = {"T"}},
        {.name = "Vec.allocator", .result = "Allocator", .element = "", .params = {}},
        {.name = "Vec.clone", .result = "Vec", .element = "T", .params = {"Allocator"}},
        {.name = "Vec.insert", .result = "void", .element = "", .params = {"usize", "T"}},
        {.name = "Vec.remove", .result = "T", .element = "", .params = {"usize"}},
        {.name = "Vec.extend", .result = "void", .element = "", .params = {"View<T>"}},
        {.name = "Vec.pop", .result = "Option", .element = "T", .params = {}},
        {.name = "Vec.new", .result = "Vec", .element = "T", .params = {}},
        {.name = "Vec.new_in", .result = "Vec", .element = "T", .params = {"Allocator"}},
        {.name = "Allocator.heap", .result = "Allocator", .element = "", .params = {}},
        {.name = "File.open", .result = "File", .element = "", .params = {"str"}},
        {.name = "File.close", .result = "void", .element = "", .params = {}},
        {.name = "[T; n].len", .result = "usize", .element = "", .params = {}},
        {.name = "[T; n].get", .result = "Option", .element = "T", .params = {"usize"}},
        {.name = "expect.error", .result = "void", .element = "", .params = {"Result", "E"}},
        {.name = "expect.equal", .result = "void", .element = "", .params = {}},
        {.name = "print", .result = "void", .element = "", .params = {}},
        {.name = "assert", .result = "void", .element = "", .params = {"bool"}},
        {.name = "replace", .result = "T", .element = "", .params = {"T", "T"}},
    };

    std::vector<std::string> expected_lines;
    expected_lines.reserve(expected.size());
    for (const auto& [name, result, element, params] : expected) {
        expected_lines.push_back(row_line(name, result, element, params));
    }
    std::vector<std::string> lines;
    for (const BuiltinType& type : nex::names::builtin_types()) {
        for (const nex::names::BuiltinMember& member : type.members) {
            lines.push_back(row_line(std::format("{}.{}", type.name, member.name), member.result,
                                     member.element, member.params));
        }
    }
    for (const nex::names::BuiltinFunction& function : nex::names::builtin_functions()) {
        lines.push_back(row_line(function.name, function.result, "", function.params));
    }
    EXPECT_EQ(lines, expected_lines);
}

// The receiver and then one mode for each parameter, as the described signatures of the reference
// give them: a plain fn reads its receiver, and an unmarked parameter is read.
TEST(NamesBuiltins, MembersHaveTheReceiverAndParameterModesOfTheReference) {
    std::vector<std::string> lines;
    for (const BuiltinType& type : nex::names::builtin_types()) {
        for (const nex::names::BuiltinMember& member : type.members) {
            lines.push_back(modes_line(type, member));
            expect_modes_agree(member);
        }
    }
    const std::vector<std::string> expected{
        "str.len -",
        "str.bytes read",
        "View.len -",
        "View.get read read",
        "ViewMut.len -",
        "Vec.len -",
        "Vec.get read read",
        "Vec.clear edit",
        "Vec.reserve edit read",
        "Vec.push_reserved edit take",
        "Vec.push edit take",
        "Vec.allocator read",
        "Vec.clone read read",
        "Vec.insert edit read take",
        "Vec.remove edit read",
        "Vec.extend edit read",
        "Vec.pop edit",
        "Vec.new static",
        "Vec.new_in static read",
        "Allocator.heap static",
        "File.open static read",
        "File.close take",
        "[T; n].len -",
        "[T; n].get read read",
        "expect.error read read read",
        "expect.equal read",
    };
    EXPECT_EQ(lines, expected);

    // A function lists its modes only where they are not one read parameter.
    for (const nex::names::BuiltinFunction& function : nex::names::builtin_functions()) {
        const std::vector<AccessMode> modes(function.modes.begin(), function.modes.end());
        EXPECT_EQ(modes, function.name == "replace"
                             ? (std::vector<AccessMode>{AccessMode::edit, AccessMode::take})
                             : std::vector<AccessMode>{})
            << function.name;
    }
}

TEST(NamesBuiltins, EmptyPackageHasEveryBuiltinSymbolAndNoDiagnostic) {
    const names_fixture::Checked checked = names_fixture::check({});
    const nex::names::Resolution& resolution = checked.resolution;
    EXPECT_TRUE(resolution.diagnostics.empty());
    EXPECT_EQ(symbol_names(resolution, SymbolKind::builtin_type),
              types_where([](const BuiltinType&) { return true; }));
    EXPECT_EQ(symbol_names(resolution, SymbolKind::module), (Names{"std.fs"}));
    EXPECT_EQ(symbol_names(resolution, SymbolKind::function),
              (Names{"print", "assert", "replace"}));
    EXPECT_EQ(symbol_names(resolution, SymbolKind::constraint), (Names{"Copy", "Ordered"}));
    EXPECT_EQ(symbol_names(resolution, SymbolKind::attribute), (Names{"repr", "export"}));
    EXPECT_EQ(symbol_names(resolution, SymbolKind::test_context), (Names{"expect"}));
    EXPECT_TRUE(std::ranges::all_of(resolution.symbols, [](const nex::names::Symbol& symbol) {
        return symbol.is_pub && !symbol.module && !symbol.name_span;
    }));
}

TEST(NamesBuiltins, LookupsSeeThePreludeAndExpectOnlyInATest) {
    namespace detail = nex::names::detail;
    const names_fixture::Checked checked = names_fixture::check({});
    const detail::Context context = detail::make_context(checked.map, checked.package);
    const auto kind_of = [&context](std::optional<SymbolId> found) -> std::optional<SymbolKind> {
        return found.transform(
            [&context](SymbolId id) { return nex::names::symbol(context.result, id).kind; });
    };

    EXPECT_EQ(kind_of(detail::prelude(context, "usize", false)), SymbolKind::builtin_type);
    EXPECT_EQ(kind_of(detail::prelude(context, "Copy", false)), SymbolKind::constraint);
    EXPECT_EQ(kind_of(detail::prelude(context, "print", false)), SymbolKind::function);
    EXPECT_EQ(kind_of(detail::prelude(context, "expect", true)), SymbolKind::test_context);
    EXPECT_TRUE(std::ranges::none_of(Names{"expect", "File", "IoError", "[T; n]", "repr", "len"},
                                     [&context](std::string_view name) {
                                         return detail::prelude(context, name, false).has_value();
                                     }));
}

TEST(NamesBuiltins, HiddenTypesAndStdFsAreFoundByTheirOwnLookups) {
    namespace detail = nex::names::detail;
    const names_fixture::Checked checked = names_fixture::check({});
    const detail::Context context = detail::make_context(checked.map, checked.package);
    const auto is_type = [&context](std::string_view name) {
        return detail::builtin(context, name)
            .transform([&context](SymbolId id) {
                return nex::names::symbol(context.result, id).kind == SymbolKind::builtin_type;
            })
            .value_or(false);
    };

    EXPECT_TRUE(std::ranges::all_of(Names{"File", "[T; n]", "expect", "u8"}, is_type));
    EXPECT_FALSE(detail::builtin(context, "print"));
    EXPECT_TRUE(detail::std_module(context, "std.fs"));
    EXPECT_FALSE(detail::std_module(context, "std"));
    EXPECT_FALSE(detail::std_module(context, "std.io"));
}

TEST(NamesBuiltins, MemberSymbolsBelongToTheirTypeAndStdFsItemsToTheModule) {
    namespace detail = nex::names::detail;
    const names_fixture::Checked checked = names_fixture::check({});
    const detail::Context context = detail::make_context(checked.map, checked.package);
    const SymbolId file = detail::builtin(context, "File").value_or(SymbolId{});
    const SymbolId option = detail::builtin(context, "Option").value_or(SymbolId{});

    EXPECT_EQ(nex::names::symbol(context.result, file).parent,
              detail::std_module(context, "std.fs"));
    EXPECT_FALSE(nex::names::symbol(context.result, option).parent);

    const auto open = detail::member_of(context, file, "open");
    ASSERT_TRUE(open);
    EXPECT_EQ(nex::names::symbol(context.result, *open).kind, SymbolKind::method);
    EXPECT_TRUE(nex::names::symbol(context.result, *open).is_static);
    EXPECT_EQ(nex::names::symbol(context.result, *open).parent, file);

    const auto some = detail::member_of(context, option, "some");
    ASSERT_TRUE(some);
    EXPECT_EQ(nex::names::symbol(context.result, *some).kind, SymbolKind::enum_case);
    EXPECT_EQ(nex::names::symbol(context.result, *some).parent, option);
    EXPECT_FALSE(detail::member_of(context, file, "some"));
}
