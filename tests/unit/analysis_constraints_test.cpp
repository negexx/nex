// Constraint names, interface signatures and NX0604 (slice 6 spec, Type constraints).
#include "analysis/analysis.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::AccessMode;
using nex::analysis::HandoffReason;
using nex::analysis::TypeKind;
using nex::analysis::detail::constraints_of;
using nex::analysis::detail::Context;
using nex::analysis::detail::declare_types;
using nex::analysis::detail::FnTypes;
using nex::analysis::detail::make_context;
using nex::analysis::detail::ParamConstraints;
using nex::names::SymbolId;

[[nodiscard]] std::vector<HandoffReason> handoff_reasons(const Typed& typed) {
    std::vector<HandoffReason> all;
    for (const nex::analysis::Handoff& handoff : typed.analysis.handoffs) {
        all.push_back(handoff.reason);
    }
    return all;
}

// A name that is no interface and no built-in constraint is NX0401 in a constraint, a conformance
// and an impl, each at that name, and none of them is handed off.
TEST(AnalysisConstraints, ANameThatIsNoConstraintIsNX0401) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct P { x: u8 }\n"
                                             "fn f<T: P>(take x: T) {}\n"
                                             "struct Q: P {}\n"
                                             "impl P for Q {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{
                  {"NX0401", "main", 2}, {"NX0401", "main", 3}, {"NX0401", "main", 4}}));
    EXPECT_EQ(handoff_reasons(typed), std::vector<HandoffReason>{});
}

// Copy and Ordered are satisfied by built-in types alone: declaring either is NX0604 (G6 and the
// ruling for Ordered), and not handed off.
TEST(AnalysisConstraints, DeclaringOrderedOrCopyIsNX0604) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "struct V: Ordered { x: u8 }\n"
                                             "impl Copy for V {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{"NX0604", "main", 1}, {"NX0604", "main", 2}}));
    EXPECT_EQ(handoff_reasons(typed), std::vector<HandoffReason>{});
}

TEST(AnalysisConstraints, AnEnumThatDeclaresCopyIsNX0604) {
    EXPECT_EQ(type_errors("enum E: Copy { a }\n"), (std::vector<Reported>{{"NX0604", "main", 1}}));
}

// As a constraint of a parameter, either name is as good as an interface.
TEST(AnalysisConstraints, CopyAndOrderedOnAParameterAreNotNX0604) {
    EXPECT_EQ(type_errors("fn f<T: Ordered + Copy>(take x: T) {}\n"), std::vector<Reported>{});
}

// What a parameter declares: the two built-in constraints as flags, the interfaces in the order
// written, and nothing for a name that is no constraint.
TEST(AnalysisConstraints, AParameterDeclaresFlagsAndInterfacesInOrder) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface I { fn a() }\n"
                                 "interface J {}\n"
                                 "struct P { x: u8 }\n"
                                 "fn f<T: Ordered + J + I + Copy, U: I + P, V>(take x: T) {}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    const auto parameter = [&context](std::uint32_t index) {
        return context.queries.declared(nex::names::ModuleId{.index = 0},
                                        nex::names::SymbolKind::generic_param,
                                        nex::FnId{.index = 0}, index);
    };
    const auto interfaces_of = [&](std::uint32_t index) {
        std::vector<std::string> names;
        for (const nex::names::SymbolId each :
             constraints_of(context, parameter(index).value_or(nex::names::SymbolId{}))
                 .interfaces) {
            names.push_back(nex::names::symbol(checked.resolution, each).name);
        }
        return names;
    };

    const ParamConstraints& first = constraints_of(context, parameter(0).value_or(SymbolId{}));
    EXPECT_TRUE(first.copy);
    EXPECT_TRUE(first.ordered);
    EXPECT_EQ(interfaces_of(0), (std::vector<std::string>{"J", "I"}));
    // P is no constraint: it is left out (NX0401 is reported where it is written).
    const ParamConstraints& second = constraints_of(context, parameter(1).value_or(SymbolId{}));
    EXPECT_FALSE(second.copy);
    EXPECT_FALSE(second.ordered);
    EXPECT_EQ(interfaces_of(1), std::vector<std::string>{"I"});
    EXPECT_EQ(interfaces_of(2), std::vector<std::string>{});
    // Found once: the answer is the same object, and the first answer is still valid.
    EXPECT_EQ(&constraints_of(context, parameter(0).value_or(SymbolId{})), &first);
    EXPECT_EQ(first.interfaces.size(), 2U);
}

// The signatures of an interface are typed with its generic parameters, by method symbol, and are
// not among the functions that a call can name.
TEST(AnalysisConstraints, TheSignaturesOfAnInterfaceAreKept) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface I {\n"
                                 "    fn a(x: u8) -> bool\n"
                                 "    static fn b<T>(take y: T) -> T throws(u8)\n"
                                 "}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    const std::optional<SymbolId> interface = context.queries.declared(
        nex::names::ModuleId{.index = 0}, nex::names::SymbolKind::interface, nex::InterfaceId{});
    ASSERT_TRUE(interface.has_value());
    const std::vector<SymbolId> methods = context.queries.interface_methods(*interface);
    ASSERT_EQ(methods.size(), 2U);
    EXPECT_TRUE(context.declared.functions.empty());
    ASSERT_EQ(context.declared.interface_methods.size(), 2U);

    const FnTypes& a = context.declared.interface_methods.at(methods[0]);
    ASSERT_EQ(a.params.size(), 1U);
    EXPECT_EQ(context.result.types.get(a.params[0]).kind, TypeKind::u8);
    EXPECT_EQ(context.result.types.get(a.result).kind, TypeKind::boolean);
    EXPECT_FALSE(a.throws.has_value());

    const FnTypes& b = context.declared.interface_methods.at(methods[1]);
    ASSERT_EQ(b.params.size(), 1U);
    EXPECT_EQ(b.modes, std::vector<AccessMode>{AccessMode::take});
    EXPECT_EQ(context.result.types.get(b.params[0]).kind, TypeKind::generic_param);
    EXPECT_EQ(b.result, b.params[0]);
    ASSERT_TRUE(b.throws.has_value());
    EXPECT_EQ(context.result.types.get(*b.throws).kind, TypeKind::u8);
}

}  // namespace
