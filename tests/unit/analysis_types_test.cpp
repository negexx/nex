// The interner of types (slice 5 refactor, step 1): the numbers that types and argument lists get,
// the flags found when they are made, their spelling, and the numbers that analyze leaves in the
// table. Numbers follow first interning and are observable, so every one here is exact.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using nex::analysis::ListRef;
using nex::analysis::Openness;
using nex::analysis::TypeData;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;
using nex::names::SymbolId;

[[nodiscard]] TypeData array_of(TypeTable& types, TypeRef element,
                                std::optional<std::uint64_t> length) {
    return TypeData{.kind = TypeKind::array,
                    .arguments = types.list(std::vector{element}),
                    .length = length,
                    .symbol = {}};
}

[[nodiscard]] TypeData of_list(TypeKind kind, ListRef arguments,
                               std::optional<SymbolId> symbol = std::nullopt) {
    return TypeData{.kind = kind, .arguments = arguments, .length = {}, .symbol = symbol};
}

// [u8; 0] to [u8; count - 1], after u8.
[[nodiscard]] std::vector<TypeRef> byte_arrays(TypeTable& types, std::size_t count) {
    const TypeRef byte = types.of(TypeKind::u8);
    std::vector<TypeRef> made;
    made.reserve(count);
    for (std::size_t length = 0; length < count; ++length) {
        made.push_back(types.intern(array_of(types, byte, length)));
    }
    return made;
}

[[nodiscard]] std::vector<TypeRef> first_of(const std::vector<TypeRef>& all, std::size_t count) {
    return {all.begin(), all.begin() + static_cast<std::ptrdiff_t>(count)};
}

// The numbers of the kinds, made in this order.
[[nodiscard]] std::vector<std::uint32_t> numbers_of(TypeTable& types,
                                                    const std::vector<TypeKind>& kinds) {
    std::vector<std::uint32_t> numbers;
    numbers.reserve(kinds.size());
    for (const TypeKind kind : kinds) {
        numbers.push_back(types.of(kind).index);
    }
    return numbers;
}

void expect_sizes(const TypeTable& types, std::size_t size, std::size_t lists) {
    EXPECT_EQ(types.size(), size);
    EXPECT_EQ(types.lists(), lists);
}

// ----- Numbers -----

TEST(AnalysisTypes, NumbersFollowTheFirstInterning) {
    TypeTable types;
    using enum TypeKind;
    expect_sizes(types, 0, 1);  // the one list is the empty one
    EXPECT_EQ(numbers_of(types, {i32, boolean, error, i32, usize}),
              (std::vector<std::uint32_t>{0, 1, 2, 0, 3}));
    expect_sizes(types, 4, 1);

    // u8 is 4, and [u8; n] is 5 + n. The one list made for them is [u8].
    const std::vector<TypeRef> arrays = byte_arrays(types, 1000);
    std::vector<TypeRef> expected;
    expected.reserve(1000);
    for (std::uint32_t index = 5; index < 1005; ++index) {
        expected.push_back(TypeRef{.index = index});
    }
    EXPECT_EQ(arrays, expected);
    expect_sizes(types, 1005, 2);
    // All again, so nothing is new.
    EXPECT_EQ(byte_arrays(types, 1000), arrays);
    EXPECT_EQ(types.of(boolean).index, 1U);
    expect_sizes(types, 1005, 2);
}

TEST(AnalysisTypes, ListsOfEveryShapeGetTheirNumbers) {
    TypeTable types;
    const std::vector<TypeRef> all = byte_arrays(types, 257);
    ASSERT_EQ(types.lists(), 2U);  // the empty list and [u8], which is node 1

    EXPECT_EQ(types.list({}).index, 0U);
    // One node each.
    EXPECT_EQ(types.list(first_of(all, 1)).index, 2U);
    EXPECT_EQ(types.list(first_of(all, 16)).index, 3U);
    // Its first 16 are node 3: the node of the seventeenth, 4, and the one above the two, 5.
    EXPECT_EQ(types.list(first_of(all, 17)).index, 5U);
    EXPECT_EQ(types.lists(), 6U);
    // Leaves 6 to 20 for the other full groups, 21 for the last type, 22 above the 16 full ones
    // and 23 above that and the last.
    EXPECT_EQ(types.list(all).index, 23U);
    EXPECT_EQ(types.lists(), 24U);

    EXPECT_EQ(types.list(first_of(all, 17)).index, 5U);
    EXPECT_EQ(types.list(all).index, 23U);
    EXPECT_EQ(types.lists(), 24U);
    EXPECT_EQ(types.size(), 258U);  // a list makes no type
}

void expect_read_back(TypeTable& types, const std::vector<TypeRef>& expected) {
    const std::size_t count = expected.size();
    SCOPED_TRACE(count);
    const ListRef list = types.list(expected);
    const TypeRef made = types.intern(of_list(TypeKind::structure, list, SymbolId{.index = 0}));
    EXPECT_EQ(types.arity(made), count);
    EXPECT_EQ(types.arguments(made), expected);
    EXPECT_EQ(analysis_fixture::elements(types, list), expected);
    for (std::size_t at = 0; at < count; ++at) {
        ASSERT_EQ(types.argument(made, at), expected[at]);
        ASSERT_EQ(types.element(list, at), expected[at]);
    }
}

TEST(AnalysisTypes, TheArgumentsOfAListOfAnyLengthAreReadBack) {
    TypeTable types;
    const std::vector<TypeRef> all = byte_arrays(types, 257);
    for (const std::size_t count : {0U, 1U, 16U, 17U, 257U}) {
        expect_read_back(types, first_of(all, count));
    }
}

TEST(AnalysisTypes, AReferenceOutlivesLaterInterning) {
    TypeTable types;
    const TypeRef byte = types.of(TypeKind::u8);
    const TypeRef three = types.intern(array_of(types, byte, 3U));
    const TypeData& of_byte = types.get(byte);
    const TypeData& of_three = types.get(three);
    const ListRef element = of_three.arguments;

    static_cast<void>(byte_arrays(types, 5000));
    std::vector<TypeRef> many;
    many.reserve(5000);
    for (std::uint32_t at = 0; at < 5000; ++at) {
        many.push_back(types.intern(of_list(TypeKind::structure, {}, SymbolId{.index = at})));
    }
    static_cast<void>(types.list(many));

    EXPECT_EQ(&types.get(byte), &of_byte);
    EXPECT_EQ(&types.get(three), &of_three);
    EXPECT_EQ(of_byte.kind, TypeKind::u8);
    EXPECT_EQ(of_three.kind, TypeKind::array);
    EXPECT_EQ(of_three.length, std::optional<std::uint64_t>{3U});
    EXPECT_EQ(of_three.arguments, element);
}

// ----- Flags -----

// The flags of a type, as one line of letters: g mentions a generic parameter, o has an open
// length, h holds handed_off, e holds error, l holds a type of literals, u is untyped.
[[nodiscard]] std::string flags(const TypeTable& types, TypeRef type) {
    std::string found;
    if (types.mentions_generic(type)) {
        found += 'g';
    }
    if (types.has_open_length(type)) {
        found += 'o';
    }
    if (types.has_handed_off(type)) {
        found += 'h';
    }
    if (types.has_error(type)) {
        found += 'e';
    }
    if (types.has_literal_type(type)) {
        found += 'l';
    }
    if (types.is_untyped(type)) {
        found += 'u';
    }
    return found;
}

// A struct of the arguments has the flags, and so has their list.
void expect_passed_up(TypeTable& types, const std::vector<TypeRef>& items, std::string_view passed,
                      SymbolId symbol) {
    SCOPED_TRACE(items.size());
    const ListRef list = types.list(items);
    EXPECT_EQ(flags(types, types.intern(of_list(TypeKind::structure, list, symbol))), passed);
    EXPECT_EQ(types.mentions_generic(list), passed == "g");
    EXPECT_EQ(types.has_handed_off(list), passed == "h");
    EXPECT_EQ(types.has_error(list), passed == "e");
}

TEST(AnalysisTypes, AFlagIsPassedUpThroughAListOfAnyLength) {
    TypeTable types;
    const std::vector<TypeRef> plain = byte_arrays(types, 257);
    const TypeRef generic =
        types.intern(of_list(TypeKind::generic_param, {}, SymbolId{.index = 1}));
    const TypeRef open = types.intern(TypeData{.kind = TypeKind::array,
                                               .arguments = types.list(std::vector{plain[0]}),
                                               .length = {},
                                               .symbol = {},
                                               .open_length = true});

    struct Row {
        std::string_view name;
        TypeRef odd;
        std::string_view flags;  // of odd and of what holds it in a list
    };

    const std::vector<Row> rows{
        {.name = "generic", .odd = generic, .flags = "g"},
        {.name = "open length", .odd = open, .flags = "o"},
        {.name = "handed off", .odd = types.of(TypeKind::handed_off), .flags = "h"},
        {.name = "error", .odd = types.of(TypeKind::error), .flags = "e"},
        {.name = "i64", .odd = types.of(TypeKind::i64), .flags = "l"},
        {.name = "u64", .odd = types.of(TypeKind::u64), .flags = "l"},
        {.name = "f64", .odd = types.of(TypeKind::f64), .flags = "l"},
        {.name = "i32", .odd = types.of(TypeKind::i32), .flags = ""},
    };
    std::uint32_t symbol = 2;
    for (const Row& row : rows) {
        SCOPED_TRACE(row.name);
        EXPECT_EQ(flags(types, row.odd), row.flags);
        for (const std::size_t count : {1U, 16U, 17U, 257U}) {
            std::vector<TypeRef> items = first_of(plain, count);
            items.back() = row.odd;
            expect_passed_up(types, items, row.flags, SymbolId{.index = ++symbol});
        }
    }
}

// The flags of the literals of the kind, an array of them, an Option of that and a view of them.
[[nodiscard]] std::vector<std::string> flags_of_literals(TypeTable& types, TypeKind kind) {
    const TypeRef leaf = types.of(kind);
    const TypeRef array = types.intern(array_of(types, leaf, 2U));
    const TypeRef option = types.intern(of_list(TypeKind::option, types.list(std::vector{array})));
    const TypeRef view = types.intern(of_list(TypeKind::view, types.list(std::vector{leaf})));
    return {flags(types, leaf), flags(types, array), flags(types, option), flags(types, view)};
}

TEST(AnalysisTypes, AnArrayOrAnOptionOfLiteralsIsUntyped) {
    TypeTable types;
    const std::vector<std::string> expected{"lu", "lu", "lu", "l"};
    EXPECT_EQ(flags_of_literals(types, TypeKind::untyped_integer), expected);
    EXPECT_EQ(flags_of_literals(types, TypeKind::untyped_float), expected);
    // A bare type name names no argument, so it wraps nothing.
    EXPECT_EQ(flags(types, types.intern(of_list(TypeKind::option, {}))), "");
    // The checker closes a list as the arguments of an Option, however many they are. The first one
    // says whether that is untyped.
    const TypeRef byte = types.of(TypeKind::u8);
    const TypeRef literal = types.of(TypeKind::untyped_integer);
    const ListRef last = types.list(std::vector{byte, literal});
    const ListRef first = types.list(std::vector{literal, byte});
    EXPECT_EQ(flags(types, types.intern(of_list(TypeKind::option, last))), "l");
    EXPECT_EQ(flags(types, types.intern(of_list(TypeKind::option, first))), "lu");
}

TEST(AnalysisTypes, AnArrayOfAnyLengthIsOpenToAnExpectedType) {
    TypeTable types;
    const TypeRef byte = types.of(TypeKind::u8);
    const TypeRef sized = types.intern(array_of(types, byte, 4U));
    const TypeRef any = types.intern(array_of(types, byte, std::nullopt));
    const TypeRef view = types.intern(of_list(TypeKind::view, types.list(std::vector{any})));
    const TypeRef array = types.intern(array_of(types, view, 2U));
    const TypeRef option = types.intern(of_list(TypeKind::option, types.list(std::vector{any})));
    const TypeRef above = types.intern(array_of(types, option, 2U));

    EXPECT_EQ(types.openness(byte), Openness::closed);
    EXPECT_EQ(types.openness(sized), Openness::closed);
    EXPECT_EQ(types.openness(any), Openness::hint);
    EXPECT_EQ(types.openness(view), Openness::hint);
    EXPECT_EQ(types.openness(array), Openness::hint);
    EXPECT_EQ(types.openness(option), Openness::mixed);
    EXPECT_EQ(types.openness(above), Openness::mixed);
}

// ----- Spelling -----

[[nodiscard]] SymbolId struct_named(const names_fixture::Checked& checked, std::string_view name) {
    for (std::uint32_t index = 0; index < checked.resolution.symbols.size(); ++index) {
        const nex::names::Symbol& symbol = checked.resolution.symbols[index];
        if (symbol.module && symbol.kind == nex::names::SymbolKind::struct_type &&
            symbol.name == name) {
            return SymbolId{.index = index};
        }
    }
    ADD_FAILURE() << "no struct named " << name;
    return SymbolId{};
}

TEST(AnalysisTypes, TypesAreSpelledAsTheyAreWritten) {
    const names_fixture::Checked checked =
        names_fixture::check({{.path = "main", .text = "struct Pair { a: u8 }\n"}});
    const SymbolId pair = struct_named(checked, "Pair");
    TypeTable types;
    const TypeRef byte = types.of(TypeKind::u8);
    const TypeRef flag = types.of(TypeKind::boolean);
    const TypeRef three = types.intern(array_of(types, byte, 3U));
    const auto spell = [&](TypeKind kind, const std::vector<TypeRef>& arguments,
                           std::optional<SymbolId> symbol = std::nullopt) {
        const TypeRef made = types.intern(of_list(kind, types.list(arguments), symbol));
        return types.spell(made, checked.resolution);
    };

    const TypeRef unsized_array = types.intern(array_of(types, three, std::nullopt));
    EXPECT_EQ(
        (std::vector{types.spell(three, checked.resolution),
                     types.spell(unsized_array, checked.resolution), spell(TypeKind::view, {byte}),
                     spell(TypeKind::view_mut, {byte}), spell(TypeKind::buffer, {byte}),
                     spell(TypeKind::option, {three}), spell(TypeKind::result, {byte, flag}),
                     spell(TypeKind::structure, {}, pair),
                     spell(TypeKind::structure, {byte, three}, pair)}),
        (std::vector<std::string>{"[u8; 3]", "[[u8; 3]; _]", "View<u8>", "ViewMut<u8>",
                                  "Buffer<u8>", "Option<[u8; 3]>", "Result<u8, bool>", "Pair",
                                  "Pair<u8, [u8; 3]>"}));
    EXPECT_EQ(types.spell_arguments(types.list({}), checked.resolution), "");
    EXPECT_EQ(types.spell_arguments(types.list(std::vector{byte, flag}), checked.resolution),
              "<u8, bool>");
}

// The text, cut to 200 bytes where it is to be.
[[nodiscard]] std::string shown(const std::string& text, bool cut) {
    return cut ? text.substr(0, 197) + "..." : text;
}

TEST(AnalysisTypes, ALongSpellingIsCut) {
    const names_fixture::Checked checked =
        names_fixture::check({{.path = "main", .text = "struct Pair { a: u8 }\n"}});
    TypeTable types;
    const std::vector<TypeRef> all = byte_arrays(types, 257);
    for (const std::size_t count : {16U, 17U, 257U}) {
        SCOPED_TRACE(count);
        std::string whole{"Pair<"};
        for (std::size_t length = 0; length < count; ++length) {
            whole += std::format("{}[u8; {}]", length == 0 ? "" : ", ", length);
        }
        whole += '>';
        // 16 and 17 of these are under the limit of 200 bytes, and 257 are over it.
        const bool cut = count == 257U;
        ASSERT_EQ(whole.size() > 200U, cut);
        const ListRef list = types.list(first_of(all, count));
        const TypeRef made =
            types.intern(of_list(TypeKind::structure, list, struct_named(checked, "Pair")));
        EXPECT_EQ(types.spell(made, checked.resolution), shown(whole, cut));
        EXPECT_EQ(types.spell_arguments(list, checked.resolution), shown(whole.substr(4), cut));
    }
}

// ----- The numbers that analyze gives -----

[[nodiscard]] std::vector<TypeKind> kinds_of(const TypeTable& types) {
    std::vector<TypeKind> kinds;
    kinds.reserve(types.size());
    for (std::uint32_t at = 0; at < types.size(); ++at) {
        kinds.push_back(types.get(TypeRef{.index = at}).kind);
    }
    return kinds;
}

TEST(AnalysisTypes, TheNumbersOfAFunctionWithOneParameter) {
    const Typed typed = type_check({{.path = "main", .text = "fn f(a: i32) {}\n"}});
    using enum TypeKind;
    EXPECT_EQ(kinds_of(typed.analysis.types),
              (std::vector<TypeKind>{handed_off, usize, boolean, void_type, error, i32}));
    EXPECT_EQ(typed.analysis.types.lists(), 1U);
}

TEST(AnalysisTypes, TheNumbersOfABodyWithPathsAndNoWrittenType) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct P { x: u8 }\n"
                                             "fn g() {\n"
                                             "    let p = P { x: 1 }\n"
                                             "    var q = p.x\n"
                                             "    let r = q\n"
                                             "}\n"}});
    using enum TypeKind;
    EXPECT_EQ(kinds_of(typed.analysis.types),
              (std::vector<TypeKind>{handed_off, usize, boolean, structure, error, u8, void_type}));
    EXPECT_EQ(typed.analysis.types.lists(), 1U);
}

// The values of the unknown fields of a literal are typed before what the known ones give is looked
// for, so the parameters of the function that an unknown one calls are the first of the two lists.
TEST(AnalysisTypes, TheListsOfALiteralWithAnUnknownField) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct Box<T> { item: T }\n"
                                             "fn f() {\n"
                                             "    _ = Box { item: one(1, 2), other: two(1, 2) }\n"
                                             "}\n"
                                             "fn one<A, B>(a: A, b: B) -> A { return a }\n"
                                             "fn two<C, D>(a: C, b: D) -> C { return a }\n"}});
    const TypeTable& types = typed.analysis.types;
    ASSERT_GT(types.lists(), 5U);
    const auto spelled = [&typed, &types](std::uint32_t list) {
        std::vector<std::string> all;
        for (const TypeRef type : analysis_fixture::elements(types, ListRef{.index = list})) {
            all.push_back(types.spell(type, typed.checked.resolution));
        }
        return all;
    };
    EXPECT_EQ(spelled(2), (std::vector<std::string>{"C", "D"}));
    EXPECT_EQ(spelled(5), (std::vector<std::string>{"A", "B"}));
}

}  // namespace
