// The read-only lookup interface of a finished resolution (slice 5 spec, Components).
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using names_fixture::Checked;
using names_fixture::Module;
using nex::names::ModuleId;
using nex::names::Queries;
using nex::names::Resolution;
using nex::names::SymbolId;
using nex::names::SymbolKind;

// The modules are sorted by path: lib before main.
constexpr ModuleId kLib{.index = 0};
constexpr ModuleId kMain{.index = 1};

[[nodiscard]] Checked library_and_main() {
    Checked checked = names_fixture::check({Module{.path = "lib",
                                                   .text = "pub struct S {\n"
                                                           "    pub a: u8,\n"
                                                           "    b: u8,\n"
                                                           "    pub fn get() -> u8 {\n"
                                                           "        return self.a\n"
                                                           "    }\n"
                                                           "}\n"
                                                           "pub type Bytes = View<u8>\n"},
                                            Module{.path = "main",
                                                   .text = "import lib.{S as T, Bytes}\n"
                                                           "fn f(x: T, y: Bytes) { }\n"}});
    EXPECT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
    return checked;
}

// The type written for the parameter of main's f at that position.
[[nodiscard]] nex::TypeId parameter_type(const Checked& checked, std::ptrdiff_t position) {
    const nex::SyntaxTree& syntax = checked.package.modules[kMain.index].tree;
    return syntax.list(syntax.fn(nex::FnId{.index = 0}).signature.params)[position].type;
}

[[nodiscard]] std::optional<SymbolId> struct_s(const Queries& queries) {
    return queries.declared(kLib, SymbolKind::struct_type, nex::StructId{.index = 0});
}

// The name of the symbol, or "-" when there is none.
[[nodiscard]] std::string name_of(const Resolution& resolution, std::optional<SymbolId> id) {
    return id ? nex::names::symbol(resolution, *id).name : std::string{"-"};
}

[[nodiscard]] std::optional<SymbolKind> kind_of(const Resolution& resolution,
                                                std::optional<SymbolId> id) {
    return id.transform(
        [&resolution](SymbolId some) { return nex::names::symbol(resolution, some).kind; });
}

// One answer of each sort, to compare two resolutions of one package.
[[nodiscard]] std::vector<std::optional<SymbolId>> answers(const Checked& checked,
                                                           const Resolution& resolution) {
    const Queries queries{checked.map, checked.package, resolution};
    const SymbolId type = struct_s(queries).value_or(SymbolId{});
    const std::optional<SymbolId> alias = queries.written_type(kMain, parameter_type(checked, 1));
    return {struct_s(queries),
            queries.member_of(type, "b"),
            queries.written_type(kMain, parameter_type(checked, 0)),
            alias,
            queries.unaliased(alias.value_or(SymbolId{})),
            queries.builtin("View")};
}

}  // namespace

TEST(NamesQueries, MembersIncludeFieldsAndMethodsAndVisibility) {
    const Checked checked = library_and_main();
    const Queries queries{checked.map, checked.package, checked.resolution};
    const SymbolId type = struct_s(queries).value_or(SymbolId{});
    EXPECT_EQ(name_of(checked.resolution, type), "S");

    const std::optional<SymbolId> a = queries.member_of(type, "a");
    const std::optional<SymbolId> b = queries.member_of(type, "b");
    const std::optional<SymbolId> get = queries.member_of(type, "get");
    EXPECT_EQ(kind_of(checked.resolution, a), SymbolKind::field);
    EXPECT_EQ(kind_of(checked.resolution, b), SymbolKind::field);
    EXPECT_EQ(kind_of(checked.resolution, get), SymbolKind::method);
    EXPECT_FALSE(queries.member_of(type, "zz"));

    EXPECT_TRUE(queries.is_visible(a.value_or(SymbolId{}), kMain));
    EXPECT_FALSE(queries.is_visible(b.value_or(SymbolId{}), kMain));
    EXPECT_TRUE(queries.is_visible(b.value_or(SymbolId{}), kLib));
}

TEST(NamesQueries, AWrittenTypeFollowsImportsAndAliases) {
    const Checked checked = library_and_main();
    const Queries queries{checked.map, checked.package, checked.resolution};
    const std::optional<SymbolId> view = queries.builtin("View");
    ASSERT_TRUE(view.has_value());
    EXPECT_FALSE(queries.builtin("Nothing"));

    // The import binding T is followed to the struct.
    const std::optional<SymbolId> imported =
        queries.written_type(kMain, parameter_type(checked, 0));
    EXPECT_EQ(name_of(checked.resolution, imported), "S");
    EXPECT_EQ(imported, struct_s(queries));
    // An alias is what the written type names: alias_target and unaliased follow it.
    const std::optional<SymbolId> bytes = queries.written_type(kMain, parameter_type(checked, 1));
    EXPECT_EQ(kind_of(checked.resolution, bytes), SymbolKind::type_alias);
    EXPECT_EQ(queries.unaliased(bytes.value_or(SymbolId{})), view);
    EXPECT_EQ(queries.unaliased(struct_s(queries).value_or(SymbolId{})), struct_s(queries));
    EXPECT_FALSE(queries.alias_target(struct_s(queries).value_or(SymbolId{})));

    const std::optional<nex::names::AliasTarget> target =
        queries.alias_target(bytes.value_or(SymbolId{}));
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(target->type, view);
    EXPECT_EQ(target->module, kLib);
    EXPECT_TRUE(target->takes_arguments);
    EXPECT_EQ(queries.written_type(target->module, target->node), view);
}

TEST(NamesQueries, AFunctionGivesItsParametersAndSelf) {
    const Checked checked = library_and_main();
    const Queries queries{checked.map, checked.package, checked.resolution};

    const auto f = queries.function(kMain, nex::FnId{.index = 0});
    ASSERT_TRUE(f.has_value());
    EXPECT_EQ(name_of(checked.resolution, f->symbol), "f");
    ASSERT_EQ(f->params.size(), 2U);
    EXPECT_EQ(name_of(checked.resolution, f->params[0]), "x");
    EXPECT_EQ(name_of(checked.resolution, f->params[1]), "y");
    EXPECT_EQ(queries.declared(kMain, SymbolKind::param, nex::FnId{.index = 0}, 1), f->params[1]);
    EXPECT_FALSE(f->self_type);
    EXPECT_FALSE(f->self_value);

    const auto get = queries.function(kLib, nex::FnId{.index = 0});
    ASSERT_TRUE(get.has_value());
    EXPECT_EQ(get->symbol, queries.member_of(struct_s(queries).value_or(SymbolId{}), "get"));
    EXPECT_TRUE(get->params.empty());
    EXPECT_EQ(get->self_type, struct_s(queries));
    EXPECT_EQ(name_of(checked.resolution, get->self_value), "self");
}

TEST(NamesQueries, AnImplGivesItsTargetAndWhatOnlyAGenericOneSupplies) {
    const Checked checked = names_fixture::check_one("interface Greet { }\n"
                                                     "struct P<T> {\n"
                                                     "    value: T,\n"
                                                     "}\n"
                                                     "struct Q { }\n"
                                                     "impl Greet for P<u8> {\n"
                                                     "    fn hello() { }\n"
                                                     "}\n"
                                                     "impl Greet for Q {\n"
                                                     "    fn hello() { }\n"
                                                     "}\n");
    EXPECT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
    const Queries queries{checked.map, checked.package, checked.resolution};
    constexpr ModuleId kImplementor{.index = 0};
    const std::optional<SymbolId> p = queries.impl_target(kImplementor, nex::ImplId{.index = 0});
    const std::optional<SymbolId> q = queries.impl_target(kImplementor, nex::ImplId{.index = 1});
    EXPECT_EQ(name_of(checked.resolution, p), "P");
    EXPECT_EQ(name_of(checked.resolution, q), "Q");

    EXPECT_TRUE(queries.generic_impl_supplies(p.value_or(SymbolId{}), "hello"));
    EXPECT_FALSE(queries.member_of(p.value_or(SymbolId{}), "hello"));
    EXPECT_FALSE(queries.generic_impl_supplies(q.value_or(SymbolId{}), "hello"));
    EXPECT_TRUE(queries.member_of(q.value_or(SymbolId{}), "hello"));
}

TEST(NamesQueries, AMovedResolutionStillAnswers) {
    static_assert(std::is_copy_constructible_v<Resolution>);
    Checked checked = library_and_main();
    const std::vector<std::optional<SymbolId>> before = answers(checked, checked.resolution);
    for (const std::optional<SymbolId>& answer : before) {
        EXPECT_TRUE(answer.has_value());
    }

    std::optional<Resolution> moved{std::move(checked.resolution)};
    EXPECT_EQ(answers(checked, *moved), before);
    // A copy answers alone, after the resolution that it was made from is gone.
    const Resolution copy = *moved;
    moved.reset();
    EXPECT_EQ(answers(checked, copy), before);
}

namespace {

// The names of the symbols, in order.
[[nodiscard]] std::vector<std::string> names_of(const Checked& checked,
                                                const std::vector<SymbolId>& symbols) {
    std::vector<std::string> names;
    names.reserve(symbols.size());
    for (const SymbolId each : symbols) {
        names.push_back(nex::names::symbol(checked.resolution, each).name);
    }
    return names;
}

// An interface of two signatures and a function of two parameters, the first with three
// constraints.
constexpr std::string_view kOrdered{"interface I {\n"
                                    "    fn a()\n"
                                    "    static fn b()\n"
                                    "}\n"
                                    "fn f<T: Ordered + I + Copy, U>(take x: T) {}\n"};

// The symbols of the program above.
struct OrderedSymbols {
    SymbolId first;
    SymbolId second;
    SymbolId interface;
};

[[nodiscard]] std::optional<OrderedSymbols> ordered_symbols(const Queries& queries) {
    constexpr ModuleId kOnly{.index = 0};
    const auto first = queries.declared(kOnly, SymbolKind::generic_param, nex::FnId{.index = 0}, 0);
    const auto second =
        queries.declared(kOnly, SymbolKind::generic_param, nex::FnId{.index = 0}, 1);
    const auto interface =
        queries.declared(kOnly, SymbolKind::interface, nex::InterfaceId{.index = 0});
    if (!first || !second || !interface) {
        return std::nullopt;
    }
    return OrderedSymbols{.first = *first, .second = *second, .interface = *interface};
}

}  // namespace

// The constraints of a parameter come in the order written.
TEST(NamesQueries, ConstraintsAreInWrittenOrder) {
    const Checked checked = names_fixture::check_one(std::string{kOrdered});
    EXPECT_EQ(names_fixture::reported(checked), std::vector<names_fixture::Reported>{});
    const Queries queries{checked.map, checked.package, checked.resolution};
    const auto symbols = ordered_symbols(queries);
    ASSERT_TRUE(symbols.has_value());
    EXPECT_EQ(names_of(checked, queries.constraints_of(symbols->first)),
              (std::vector<std::string>{"Ordered", "I", "Copy"}));
    EXPECT_EQ(names_of(checked, queries.constraints_of(symbols->second)),
              std::vector<std::string>{});
}

// The signatures of an interface come in the order written. Anything else has neither them nor
// constraints.
TEST(NamesQueries, InterfaceMethodsAreInWrittenOrder) {
    const Checked checked = names_fixture::check_one(std::string{kOrdered});
    const Queries queries{checked.map, checked.package, checked.resolution};
    const auto symbols = ordered_symbols(queries);
    ASSERT_TRUE(symbols.has_value());
    EXPECT_EQ(names_of(checked, queries.interface_methods(symbols->interface)),
              (std::vector<std::string>{"a", "b"}));
    EXPECT_TRUE(queries.constraints_of(symbols->interface).empty());
    EXPECT_TRUE(queries.interface_methods(symbols->first).empty());
}

TEST(NamesQueries, AConstraintThatIsNoInterfaceIsLeftOut) {
    const Checked checked = names_fixture::check_one("struct P { x: u8 }\n"
                                                     "interface I {}\n"
                                                     "fn f<T: P + I, U: Missing>(take x: T) {}\n");
    const Queries queries{checked.map, checked.package, checked.resolution};
    constexpr ModuleId kOnly{.index = 0};
    const std::optional<SymbolId> first =
        queries.declared(kOnly, SymbolKind::generic_param, nex::FnId{.index = 0}, 0);
    const std::optional<SymbolId> second =
        queries.declared(kOnly, SymbolKind::generic_param, nex::FnId{.index = 0}, 1);
    ASSERT_TRUE(first && second);
    const std::vector<SymbolId> found = queries.constraints_of(*first);
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(nex::names::symbol(checked.resolution, found.front()).name, "I");
    EXPECT_TRUE(queries.constraints_of(*second).empty());  // an unknown name: NX0301
}
