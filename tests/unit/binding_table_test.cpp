// The table of the bindings of a module: what is held at each of the four kinds of site, what is
// missing there, and the order in which the entries are listed.
#include "analysis/binding_table.hpp"
#include "frontend/syntax.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using nex::ExprId;
using nex::FnId;
using nex::PatternId;
using nex::StmtId;
using nex::analysis::BindingSite;
using nex::analysis::BindingTable;
using nex::analysis::ParameterSite;
using nex::analysis::TypeRef;

using Entries = std::vector<std::pair<BindingSite, TypeRef>>;

[[nodiscard]] constexpr TypeRef type(std::uint32_t index) noexcept {
    return TypeRef{.index = index};
}

[[nodiscard]] constexpr ParameterSite parameter(std::uint32_t fn, std::uint32_t index) noexcept {
    return ParameterSite{.fn = {.index = fn}, .index = index};
}

// With four statements, three patterns and three functions.
[[nodiscard]] BindingTable small_table() {
    return BindingTable{{.statements = 4, .patterns = 3, .functions = 3}};
}

// Whether at fails for the site. An exception of another type leaves it, and fails the test.
[[nodiscard]] bool at_fails(const BindingTable& table, const BindingSite& site) {
    try {
        static_cast<void>(table.at(site));
    } catch (const std::out_of_range&) {
        return true;
    }
    return false;
}

void expect_missing(const BindingTable& table, const BindingSite& site) {
    EXPECT_EQ(table.find(site), std::nullopt);
    EXPECT_TRUE(at_fails(table, site));
}

void expect_held(const BindingTable& table, const BindingSite& site, TypeRef expected) {
    EXPECT_EQ(table.find(site), expected);
    EXPECT_EQ(table.at(site), expected);
}

// Number 0 is a type as any other, and the four sites have one index.
TEST(BindingTable, EachKindOfSiteHasItsOwnBinding) {
    BindingTable table = small_table();
    table.set(StmtId{.index = 1}, type(0));
    table.set(PatternId{.index = 1}, type(5));
    table.set(ExprId{.index = 1}, type(6));
    table.set_parameters(FnId{.index = 1}, std::array{type(7), type(0)});
    expect_held(table, StmtId{.index = 1}, type(0));
    expect_held(table, PatternId{.index = 1}, type(5));
    expect_held(table, ExprId{.index = 1}, type(6));
    expect_held(table, parameter(1, 0), type(7));
    expect_held(table, parameter(1, 1), type(0));
}

TEST(BindingTable, ASiteWithNoBindingIsMissing) {
    BindingTable table = small_table();
    table.set(StmtId{.index = 1}, type(4));
    table.set(PatternId{.index = 1}, type(5));
    table.set(ExprId{.index = 1}, type(6));
    table.set_parameters(FnId{.index = 1}, std::array{type(7), type(8)});
    table.set_parameters(FnId{.index = 2}, std::array{type(9)});
    for (const std::uint32_t index : {0U, 2U, 100U}) {
        expect_missing(table, StmtId{.index = index});
        expect_missing(table, PatternId{.index = index});
        expect_missing(table, ExprId{.index = index});
    }
    expect_missing(table, parameter(0, 0));
    // One past the last parameter of a function is not the first one of the next.
    expect_missing(table, parameter(1, 2));
    expect_missing(table, parameter(100, 0));
}

TEST(BindingTable, ATableOfNoModuleHasNothing) {
    const BindingTable table;
    expect_missing(table, StmtId{});
    expect_missing(table, PatternId{});
    expect_missing(table, ExprId{});
    expect_missing(table, ParameterSite{});
    EXPECT_EQ(table.entries(), Entries{});
}

TEST(BindingTable, ALaterTypeReplacesTheOneBefore) {
    BindingTable table = small_table();
    for (const std::uint32_t round : {10U, 20U}) {
        table.set(StmtId{.index = 3}, type(round));
        table.set(PatternId{.index = 2}, type(round + 1));
        table.set(ExprId{.index = 9}, type(round + 2));
    }
    EXPECT_EQ(table.entries(), (Entries{{StmtId{.index = 3}, type(20)},
                                        {PatternId{.index = 2}, type(21)},
                                        {ExprId{.index = 9}, type(22)}}));
}

// The parameters of a function are typed twice where a length is computed, and those of others
// are typed between.
TEST(BindingTable, ALaterRunOfParametersReplacesTheWholeOneBefore) {
    BindingTable table = small_table();
    table.set_parameters(FnId{.index = 0}, std::array{type(1), type(2)});
    table.set_parameters(FnId{.index = 1}, std::array{type(3)});
    table.set_parameters(FnId{.index = 0}, std::array{type(4), type(5)});
    EXPECT_EQ(table.entries(), (Entries{{parameter(0, 0), type(4)},
                                        {parameter(0, 1), type(5)},
                                        {parameter(1, 0), type(3)}}));
}

TEST(BindingTable, AFunctionCannotChangeItsNumberOfParameters) {
    BindingTable table = small_table();
    table.set_parameters(FnId{.index = 0}, std::array{type(1), type(2)});
    EXPECT_THROW(table.set_parameters(FnId{.index = 0}, std::array{type(3)}), std::logic_error);
    EXPECT_THROW(table.set_parameters(FnId{.index = 0}, std::array{type(3), type(4), type(5)}),
                 std::logic_error);
}

TEST(BindingTable, AFunctionWithoutParametersHasNoBinding) {
    BindingTable table = small_table();
    table.set_parameters(FnId{.index = 0}, {});
    table.set_parameters(FnId{.index = 1}, std::array{type(3)});
    expect_missing(table, parameter(0, 0));
    EXPECT_EQ(table.entries(), (Entries{{parameter(1, 0), type(3)}}));
}

// Statements, patterns, catches and parameters, each by its index, whatever the order they came in.
TEST(BindingTable, TheEntriesAreInTheOrderOfTheirSites) {
    BindingTable table = small_table();
    table.set_parameters(FnId{.index = 2}, std::array{type(1), type(2)});
    table.set_parameters(FnId{.index = 0}, std::array{type(3)});
    table.set(ExprId{.index = 70}, type(4));
    table.set(ExprId{.index = 7}, type(5));
    table.set(PatternId{.index = 2}, type(6));
    table.set(PatternId{.index = 0}, type(7));
    table.set(StmtId{.index = 3}, type(8));
    table.set(StmtId{.index = 0}, type(9));
    EXPECT_EQ(table.entries(), (Entries{{StmtId{.index = 0}, type(9)},
                                        {StmtId{.index = 3}, type(8)},
                                        {PatternId{.index = 0}, type(7)},
                                        {PatternId{.index = 2}, type(6)},
                                        {ExprId{.index = 7}, type(5)},
                                        {ExprId{.index = 70}, type(4)},
                                        {parameter(0, 0), type(3)},
                                        {parameter(2, 0), type(1)},
                                        {parameter(2, 1), type(2)}}));
}

// Enough catches and parameters to grow what holds them, set from the last to the first.
TEST(BindingTable, ManyBindingsAreEachFound) {
    constexpr std::uint32_t kCount = 1000;
    BindingTable table{{.statements = 0, .patterns = 0, .functions = kCount}};
    for (std::uint32_t at = kCount; at > 0; --at) {
        table.set(ExprId{.index = 3 * at}, type(at));
        table.set_parameters(FnId{.index = at - 1}, std::array{type(at), type(2 * at)});
    }
    for (std::uint32_t at = 1; at <= kCount; ++at) {
        expect_held(table, ExprId{.index = 3 * at}, type(at));
        expect_missing(table, ExprId{.index = (3 * at) + 1});
        expect_held(table, parameter(at - 1, 0), type(at));
        expect_held(table, parameter(at - 1, 1), type(2 * at));
    }
    EXPECT_EQ(table.entries().size(), std::size_t{3} * kCount);
}

// A statement, a pattern or a function that the module does not have is a mistake of the caller.
TEST(BindingTable, ASiteOutsideTheModuleCannotBeSet) {
    BindingTable table = small_table();
    EXPECT_THROW(table.set(StmtId{.index = 4}, type(1)), std::out_of_range);
    EXPECT_THROW(table.set(PatternId{.index = 3}, type(1)), std::out_of_range);
    EXPECT_THROW(table.set_parameters(FnId{.index = 3}, std::array{type(1)}), std::out_of_range);
    EXPECT_EQ(table.entries(), Entries{});
}

}  // namespace
