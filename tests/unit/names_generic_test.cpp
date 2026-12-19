// Generic parameters in bodies (slice 4 spec, Name lookup, Deferred lookups): a name that only a
// generic parameter declares is deferred as generic_type, whatever else the resolver has declared
// by then. The first tests grow the symbols of the package between two uses of one generic name,
// which once left a view of the name dangling.
#include "names/generic_scope.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "names_generic_work.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::deferred_reason;
using names_fixture::Module;
using names_fixture::Reported;
using names_fixture::reported;
using nex::names::DeferReason;
using Diagnostics = std::vector<Reported>;

constexpr std::string_view kMake{"interface Make {\n    static fn make()\n}\n"};

// Names around the size of the small-string buffer of the standard libraries (15 characters fit
// in MSVC and libstdc++, 22 in libc++), and one that is always on the heap.
constexpr std::array<std::string_view, 6> kGenericNames{
    "T",
    "Elem",
    "FifteenChars_ab",
    "SixteenChars_abc",
    "TwentyThreeChars_abcdef",
    "AVeryLongGenericParameterNameThatNoSmallStringBufferHolds",
};

[[nodiscard]] Reported unresolved(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

// "fn f<name: Make>(p0: name, ...) { name.make(), locals, name.make() }": the uses are the first
// and the second one after `parameters` parameters and `locals` locals.
[[nodiscard]] std::string function_text(std::string_view name, std::size_t parameters,
                                        std::size_t locals) {
    std::string text{kMake};
    text += std::format("fn f<{}: Make>(", name);
    for (std::size_t index = 0; index < parameters; ++index) {
        text += std::format("{}p{}: {}", index == 0 ? "" : ", ", index, name);
    }
    text += std::format(") {{\n    {}.make()\n", name);
    for (std::size_t index = 0; index < locals; ++index) {
        text += std::format("    let l{} = 1\n", index);
    }
    text += std::format("    {}.make()\n}}\n", name);
    return text;
}

// Both uses of the name and both members have the outcome that a generic parameter gives them.
void expect_deferred_uses(const Checked& checked, std::string_view name, std::size_t parameters,
                          const std::string& label) {
    // The declaration, the parameters, then the two uses in the body.
    const std::size_t first = parameters + 1;
    EXPECT_EQ(deferred_reason(checked, "main", name, first), DeferReason::generic_type) << label;
    EXPECT_EQ(deferred_reason(checked, "main", name, first + 1), DeferReason::generic_type)
        << label;
    // `make` of the interface comes first.
    EXPECT_EQ(deferred_reason(checked, "main", "make", 1), DeferReason::unknown_receiver) << label;
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::unknown_receiver) << label;
}

}  // namespace

// The program of the review: three parameters and one local made the second use NX0301.
TEST(NamesGenerics, SecondUseAfterThreeParametersAndALocal) {
    const Checked checked = check_one("interface Make { static fn make() }\n"
                                      "fn f<T: Make>(x: T, y: T, z: T) {\n"
                                      "    T.make()\n"
                                      "    let a = 1\n"
                                      "    T.make()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 4), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "T", 5), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 1), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::unknown_receiver);
}

// The second program of the review: the fourth local made the second use NX0301.
TEST(NamesGenerics, SecondUseAfterFourLocals) {
    const Checked checked = check_one("interface Make { static fn make() }\n"
                                      "fn f<T: Make>() {\n"
                                      "    T.make()\n"
                                      "    let a0 = 1\n"
                                      "    let a1 = 1\n"
                                      "    let a2 = 1\n"
                                      "    let a3 = 1\n"
                                      "    T.make()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "T", 2), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 1), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::unknown_receiver);
}

TEST(NamesGenerics, OutcomeDoesNotDependOnTheNumberOfSymbols) {
    for (const std::string_view name : kGenericNames) {
        for (const std::size_t parameters : {0U, 1U, 2U, 3U, 4U, 7U}) {
            for (const std::size_t locals : {0U, 1U, 2U, 3U, 4U, 5U, 9U, 17U, 40U}) {
                const std::string label =
                    std::format("{} with {} parameters, {} locals", name, parameters, locals);
                const Checked checked = check_one(function_text(name, parameters, locals));
                EXPECT_EQ(reported(checked), Diagnostics{}) << label;
                expect_deferred_uses(checked, name, parameters, label);
            }
        }
    }
}

namespace {

// The function with the generic name, between `unrelated` other functions on each side.
void expect_same_outcome_among(std::string_view name, std::size_t unrelated) {
    std::string before;
    std::string after;
    for (std::size_t index = 0; index < unrelated; ++index) {
        before += std::format("fn before{}() {{ }}\n", index);
        after += std::format("fn after{}() {{ }}\n", index);
    }
    const std::string label = std::format("{} with {} unrelated functions", name, unrelated);
    const Checked checked = check({Module{
        .path = "main", .text = std::format("{}{}{}", before, function_text(name, 1, 2), after)}});
    EXPECT_EQ(reported(checked), Diagnostics{}) << label;
    EXPECT_EQ(deferred_reason(checked, "main", name, 2), DeferReason::generic_type) << label;
    EXPECT_EQ(deferred_reason(checked, "main", name, 3), DeferReason::generic_type) << label;
}

}  // namespace

TEST(NamesGenerics, UnrelatedDeclarationsDoNotChangeTheOutcome) {
    for (const std::string_view name : kGenericNames) {
        for (const std::size_t unrelated : {0U, 1U, 2U, 3U, 5U, 8U, 30U}) {
            expect_same_outcome_among(name, unrelated);
        }
    }
}

TEST(NamesGenerics, UnrelatedModulesDoNotChangeTheOutcome) {
    for (const std::size_t modules : {0U, 1U, 2U, 3U, 6U}) {
        std::vector<Module> package;
        package.reserve((2 * modules) + 1);
        for (std::size_t index = 0; index < modules; ++index) {
            package.push_back(
                Module{.path = std::format("a{}", index), .text = "fn one() { }\nfn two() { }\n"});
        }
        package.push_back(Module{.path = "main", .text = function_text("T", 2, 4)});
        for (std::size_t index = 0; index < modules; ++index) {
            package.push_back(Module{.path = std::format("z{}", index),
                                     .text = "struct S { n: u8 }\nfn one() { }\nfn two() { }\n"});
        }
        const Checked checked = check(std::move(package));
        const std::string label = std::format("{} unrelated modules on each side", modules);
        EXPECT_EQ(reported(checked), Diagnostics{}) << label;
        expect_deferred_uses(checked, "T", 2, label);
    }
}

// A parameter of the enclosing struct is in scope in each of its methods, and a method may add its
// own.
namespace {

// Each of those uses of the word in "main" is deferred for the reason.
void expect_reason_of_uses(const Checked& checked, std::string_view needle,
                           std::initializer_list<std::size_t> uses, DeferReason reason,
                           const std::string& label) {
    for (const std::size_t use : uses) {
        EXPECT_EQ(deferred_reason(checked, "main", needle, use), reason)
            << label << " " << needle << " use " << use;
    }
}

// A struct with a generic parameter and two methods, the first with one of its own, which use the
// parameters on each side of `locals` locals.
void expect_generics_in_methods(std::string_view name, std::size_t locals) {
    std::string body;
    for (std::size_t index = 0; index < locals; ++index) {
        body += std::format("        let l{} = 1\n", index);
    }
    const std::string text = std::string{kMake} + std::format("struct Box<{0}: Make> {{\n"
                                                              "    fn m<U: Make>(a: {0}, b: U) {{\n"
                                                              "        {0}.make()\n"
                                                              "        U.make()\n"
                                                              "{1}"
                                                              "        {0}.make()\n"
                                                              "        U.make()\n"
                                                              "    }}\n"
                                                              "    fn n() {{\n"
                                                              "        {0}.make()\n"
                                                              "{1}"
                                                              "        {0}.make()\n"
                                                              "    }}\n"
                                                              "}}\n",
                                                              name, body);
    const Checked checked = check_one(text);
    const std::string label = std::format("{} with {} locals", name, locals);
    EXPECT_EQ(reported(checked), Diagnostics{}) << label;
    // The declaration, the parameter a, then four uses in m and two in n.
    expect_reason_of_uses(checked, name, {2U, 3U, 4U, 5U}, DeferReason::generic_type, label);
    expect_reason_of_uses(checked, "U", {2U, 3U}, DeferReason::generic_type, label);
    expect_reason_of_uses(checked, "make", {1U, 2U, 3U, 4U, 5U, 6U}, DeferReason::unknown_receiver,
                          label);
}

}  // namespace

TEST(NamesGenerics, GenericsOfTheEnclosingStructInsideMethods) {
    for (const std::string_view name : kGenericNames) {
        for (const std::size_t locals : {0U, 1U, 2U, 3U, 4U, 6U, 11U, 25U}) {
            expect_generics_in_methods(name, locals);
        }
    }
}

// The name of a generic parameter of another declaration, a spelling that differs from one in a
// character, and a name that nothing declares are still NX0301, after as many symbols as before.
TEST(NamesGenerics, UndeclaredNamesAreStillReported) {
    for (const std::size_t locals : {0U, 1U, 4U, 12U}) {
        std::string body;
        for (std::size_t index = 0; index < locals; ++index) {
            body += std::format("    let l{} = 1\n", index);
        }
        const std::string text = std::string{kMake} + "fn g<U: Make>() { }\n" +
                                 "fn f<T: Make>(x: T, y: T, z: T) {\n" + "    T.make()\n" + body +
                                 "    U.make()\n"        // another declaration's parameter
                                 "    TT.make()\n"       // longer than T
                                 "    Nothing.make()\n"  // not declared at all
                                 "    T.make()\n"
                                 "}\n";
        const Checked checked = check_one(text);
        const std::uint64_t first = 7 + locals;  // the line of `U.make()`
        const std::string label = std::format("{} locals", locals);
        EXPECT_EQ(reported(checked),
                  (Diagnostics{unresolved("main", first), unresolved("main", first + 1),
                               unresolved("main", first + 2)}))
            << label;
        EXPECT_EQ(deferred_reason(checked, "main", "T", 4), DeferReason::generic_type) << label;
        EXPECT_EQ(deferred_reason(checked, "main", "T", 5), DeferReason::generic_type) << label;
    }
}

// ----- Scope of the generic parameters of a type position -----

namespace {

using names_fixture::resolved;
using names_fixture::use_of;
using names_fixture::whole_word;
using nex::names::SymbolKind;

// The offset at which the resolved generic parameter is declared in the module "main".
[[nodiscard]] std::uint32_t declared_at(const Checked& checked, std::string_view needle,
                                        std::size_t occurrence) {
    const auto& symbol = resolved(checked, use_of(checked, "main", needle, occurrence));
    EXPECT_EQ(symbol.kind, SymbolKind::generic_param);
    return symbol.name_span ? symbol.name_span->begin : 0;
}

[[nodiscard]] std::uint32_t offset_of(std::string_view text, std::string_view needle,
                                      std::size_t occurrence) {
    return static_cast<std::uint32_t>(whole_word(text, needle, occurrence).value_or(0));
}

}  // namespace

TEST(NamesGenericScope, InnermostGenericShadowsAnEnclosingOne) {
    const std::string text{"struct Box<T> {\n"
                           "    fn m<T>(a: T) { }\n"
                           "    fn n(a: T) { }\n"
                           "}\n"};
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(declared_at(checked, "T", 2), offset_of(text, "T", 1));  // the T of m
    EXPECT_EQ(declared_at(checked, "T", 3), offset_of(text, "T", 0));  // the T of Box
}

TEST(NamesGenericScope, EnclosingGenericsAreVisibleToMethods) {
    const std::string text{"struct Box<T, U> {\n"
                           "    fn m<V>(a: T, b: U, c: V) -> T { }\n"
                           "}\n"};
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(declared_at(checked, "T", 1), offset_of(text, "T", 0));
    EXPECT_EQ(declared_at(checked, "U", 1), offset_of(text, "U", 0));
    EXPECT_EQ(declared_at(checked, "V", 1), offset_of(text, "V", 0));
    EXPECT_EQ(declared_at(checked, "T", 2), offset_of(text, "T", 0));
}

TEST(NamesGenericScope, RepeatedGenericIsReportedAndTheFirstOneIsUsed) {
    const std::string text{"fn f<T, T>(a: T) { }\n"};
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), (Diagnostics{{.code = nex::names::kDuplicateDeclaration.text(),
                                               .module = "main",
                                               .line = 1}}));
    EXPECT_EQ(declared_at(checked, "T", 2), offset_of(text, "T", 0));
}

TEST(NamesGenericScope, GenericComesBeforeTheModuleNamespaceAndThePrelude) {
    const std::string text{"struct T { }\n"
                           "struct u8 { }\n"
                           "fn f<T, u8>(a: T, b: u8) { }\n"
                           "fn g(a: T, b: u8) { }\n"};
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(declared_at(checked, "T", 2), offset_of(text, "T", 1));
    EXPECT_EQ(declared_at(checked, "u8", 2), offset_of(text, "u8", 1));
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "T", 3)).kind, SymbolKind::struct_type);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "u8", 3)).kind, SymbolKind::struct_type);
}

TEST(NamesGenericScope, GenericsOfOneDeclarationAreNotVisibleToAnother) {
    const Checked checked = check_one("fn f<T>(a: T) { }\n"
                                      "fn g(a: T) { }\n"
                                      "struct S<U> { n: U }\n"
                                      "struct R { n: U }\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 2), unresolved("main", 4)}));
}

TEST(NamesGenericScope, ArrayLengthsOfSignaturesSeeTheirOwnGenerics) {
    const Checked checked = check_one("struct S<T> {\n"
                                      "    fn m<U>(a: [u8; T.size], b: [u8; U.size]) { }\n"
                                      "    fn n(a: [T; 4], b: [u8; V.size]) { }\n"
                                      "}\n"
                                      "fn f<W>(a: [u8; W.size], b: [u8; T.size]) { }\n");
    // V is declared by nothing, and the T of S is not in scope in f.
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 3), unresolved("main", 5)}));
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "U", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "W", 1), DeferReason::generic_type);
}

// ----- The work of the lookup of generic parameters -----
//
// The counters of GenericScopes measure what the lookups did, so these tests bound the work and
// not the time (names_generic_work.hpp).

namespace {

using names_generic_work::bisection;
using names_generic_work::earliest_generic;
using names_generic_work::Measured;
using names_generic_work::module_types_in_wide_scope;
using names_generic_work::module_types_in_wide_struct;
using names_generic_work::wide_body;
using names_generic_work::wide_function;
using names_generic_work::wide_lengths;
using names_generic_work::wide_struct;

// One frame of `count` names, and one bisection for each of `count` lookups.
void expect_one_lookup_each(std::size_t count) {
    const Measured measured = wide_function(count);
    const std::string label = std::format("{} generic parameters", count);
    EXPECT_EQ(measured.diagnostics, Diagnostics{}) << label;
    EXPECT_EQ(measured.work.frames, 1U) << label;
    EXPECT_EQ(measured.work.entries, count) << label;
    EXPECT_EQ(measured.work.lookups, count) << label;
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(count)) << label;
}

// The frames of a struct of 2,000 generic parameters, and a bisection for each lookup.
void expect_two_frames_of_2000(const Measured& measured) {
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.frames, 2U);
    EXPECT_EQ(measured.work.entries, 4000U);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(2000));
}

// The array lengths of one signature: one index for all of them.
void expect_one_shared_index(std::size_t count) {
    const Measured measured = wide_lengths(count);
    const std::string label = std::format("{} lengths", count);
    EXPECT_EQ(measured.diagnostics, Diagnostics{}) << label;
    // The index is made once for the signature, and not for each length.
    EXPECT_EQ(measured.work.frames, 1U) << label;
    EXPECT_EQ(measured.work.entries, count) << label;
    EXPECT_EQ(measured.length_scopes, 1U) << label;
    // The element type u8 and the T1 of the length of each parameter.
    EXPECT_EQ(measured.work.lookups, 2 * count) << label;
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(count)) << label;
}

}  // namespace

TEST(NamesGenericWork, OrdinaryTypeLookupsOfAWideFunctionDoNotScanTheGenerics) {
    for (const std::size_t count : {1U, 2U, 5U, 100U, 1000U, 4000U}) {
        expect_one_lookup_each(count);
    }
}

TEST(NamesGenericWork, WorkGrowsLinearlyWithTheNumberOfGenerics) {
    const Measured small = wide_function(1000);
    const Measured large = wide_function(8000);
    // Eight times the names, and a bisection of one or two more steps: a scan would be 64 times.
    EXPECT_LE(large.work.probes, small.work.probes * 12);
    EXPECT_EQ(large.work.entries, small.work.entries * 8);
}

TEST(NamesGenericWork, ReferencesToTheEarliestGenericDoNotScanEither) {
    for (const std::size_t count : {2U, 100U, 3000U}) {
        const Measured measured = earliest_generic(count);
        const std::string label = std::format("{} generic parameters", count);
        EXPECT_EQ(measured.diagnostics, Diagnostics{}) << label;
        // The type Option and the argument T1 of each parameter.
        EXPECT_EQ(measured.work.lookups, 2 * count) << label;
        EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(count)) << label;
    }
}

TEST(NamesGenericWork, TypesOfTheModuleInAWideScopeCostABisectionEach) {
    for (const std::size_t count : {1U, 100U, 3000U}) {
        const Measured measured = module_types_in_wide_scope(count);
        const std::string label = std::format("{} generic parameters", count);
        EXPECT_EQ(measured.diagnostics, Diagnostics{}) << label;
        EXPECT_EQ(measured.work.frames, 1U) << label;
        // Point and Kind of each pair of parameters: each is looked up among the generics before
        // the module has it.
        EXPECT_EQ(measured.work.lookups, 2 * count) << label;
        EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(count)) << label;
    }
}

TEST(NamesGenericWork, TypesOfTheModuleInTheMethodsOfAWideStructCostABisectionEach) {
    const Measured few = module_types_in_wide_struct(2000, 5);
    const Measured many = module_types_in_wide_struct(2000, 500);
    for (const Measured* measured : {&few, &many}) {
        expect_two_frames_of_2000(*measured);
    }
    // Point, Kind, View and u8 of each method: the work follows the number of names, not the
    // number of generics times it.
    EXPECT_EQ(few.work.lookups, 4 * 5U);
    EXPECT_EQ(many.work.lookups, 4 * 500U);
}

TEST(NamesGenericWork, ArrayLengthsOfASignatureShareOneIndex) {
    for (const std::size_t count : {1U, 50U, 2000U}) {
        expect_one_shared_index(count);
    }
}

TEST(NamesGenericWork, BodyUsesOfGenericsAreLookedUpByTheirNames) {
    const Measured measured = wide_body(2000);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.frames, 1U);
    EXPECT_EQ(measured.work.lookups, 2000U);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(2000));
}

TEST(NamesGenericWork, MethodsShareTheFrameOfTheirType) {
    const Measured few = wide_struct(500, 10, 0);
    const Measured many = wide_struct(500, 2000, 0);
    EXPECT_EQ(few.diagnostics, Diagnostics{});
    EXPECT_EQ(many.diagnostics, Diagnostics{});
    // The frame of the signatures of the struct, and the one of its bodies: not one for a method.
    EXPECT_EQ(few.work.frames, 2U);
    EXPECT_EQ(many.work.frames, 2U);
    EXPECT_EQ(few.work.entries, 1000U);
    EXPECT_EQ(many.work.entries, 1000U);
    EXPECT_EQ(few.length_scopes, 1U);
    EXPECT_EQ(many.length_scopes, 1U);
    EXPECT_EQ(many.work.lookups, 2 * 2000U);
    EXPECT_LE(many.work.probes, many.work.lookups * bisection(500));
}

TEST(NamesGenericWork, MethodsWithTheirOwnGenericsAddOnlyThose) {
    const std::size_t methods = 300;
    const std::size_t own = 7;
    const Measured measured = wide_struct(400, methods, own);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.frames, 2 + methods);
    EXPECT_EQ(measured.work.entries, (std::size_t{2} * 400) + (methods * own));
    EXPECT_EQ(measured.length_scopes, methods);
    // A name of the struct is looked up in the frame of the method and then in the frame around it.
    EXPECT_LE(measured.work.probes, measured.work.lookups * (bisection(400) + bisection(own)));
}

// ----- The index of one scope, on its own -----

namespace {

namespace detail = nex::names::detail;

[[nodiscard]] detail::GenericName generic(std::string name, std::uint32_t symbol) {
    return detail::GenericName{.name = std::move(name), .symbol = {.index = symbol}};
}

[[nodiscard]] std::vector<std::uint32_t> indexes(std::span<const nex::names::SymbolId> ids) {
    std::vector<std::uint32_t> all;
    for (const nex::names::SymbolId id : ids) {
        all.push_back(id.index);
    }
    return all;
}

// One lookup, which gives `expected` and compares at most `bound` names.
void expect_bisected_find(const detail::GenericScopes& scopes, const detail::TypeScope& scope,
                          std::string_view name, std::optional<nex::names::SymbolId> expected,
                          std::uint64_t bound) {
    const std::uint64_t before = scopes.work().probes;
    EXPECT_EQ(scopes.find(scope, name), expected) << name;
    EXPECT_LE(scopes.work().probes - before, bound) << name;
}

}  // namespace

TEST(NamesGenericScopes, LaterOfTwoEqualNamesWinsAndTheOrderIsKept) {
    detail::GenericScopes scopes;
    const detail::TypeScope scope =
        scopes.open({}, {generic("T", 10), generic("U", 11), generic("T", 12), generic("A", 13)});
    EXPECT_EQ(scopes.find(scope, "T"), nex::names::SymbolId{.index = 12});
    EXPECT_EQ(scopes.find(scope, "U"), nex::names::SymbolId{.index = 11});
    EXPECT_EQ(scopes.find(scope, "A"), nex::names::SymbolId{.index = 13});
    EXPECT_EQ(scopes.find(scope, "V"), std::nullopt);
    EXPECT_EQ(scopes.find(scope, ""), std::nullopt);
    EXPECT_EQ(scopes.find(scope, "TT"), std::nullopt);
    EXPECT_EQ(indexes(scopes.declared(scope)), (std::vector<std::uint32_t>{10, 11, 12, 13}));
}

// A scan of the names of a frame, which a bisection replaced, would compare up to a hundred
// thousand names for one lookup. The counter is the one of find itself, so this bounds the work
// that find reports, whatever the speed of the machine.
TEST(NamesGenericScopes, FindInAFrameOfAHundredThousandNamesIsABisection) {
    constexpr std::uint32_t kNames = 100'000;
    std::vector<detail::GenericName> names;
    names.reserve(kNames);
    for (std::uint32_t index = 0; index < kNames; ++index) {
        names.push_back(generic(std::format("T{}", index), index));
    }
    detail::GenericScopes scopes;
    const detail::TypeScope scope = scopes.open({}, std::move(names));
    EXPECT_EQ(scopes.work().entries, kNames);

    const std::uint64_t bound = names_generic_work::bisection(kNames);
    std::uint64_t lookups = 0;
    for (const std::uint32_t index : {0U, 1U, 777U, 50'000U, 99'999U}) {
        expect_bisected_find(scopes, scope, std::format("T{}", index),
                             nex::names::SymbolId{.index = index}, bound);
        ++lookups;
    }
    // A name that is not there is a bisection too.
    expect_bisected_find(scopes, scope, "Missing", std::nullopt, bound);
    ++lookups;
    EXPECT_EQ(scopes.work().lookups, lookups);
    EXPECT_LE(scopes.work().probes, lookups * bound);
}

TEST(NamesGenericScopes, InnerFrameShadowsTheOnesAroundIt) {
    detail::GenericScopes scopes;
    const detail::TypeScope outer = scopes.open({}, {generic("T", 1), generic("U", 2)});
    const detail::TypeScope inner = scopes.open(outer, {generic("T", 3), generic("V", 4)});
    EXPECT_EQ(scopes.find(inner, "T"), nex::names::SymbolId{.index = 3});
    EXPECT_EQ(scopes.find(inner, "U"), nex::names::SymbolId{.index = 2});
    EXPECT_EQ(scopes.find(inner, "V"), nex::names::SymbolId{.index = 4});
    EXPECT_EQ(scopes.find(outer, "T"), nex::names::SymbolId{.index = 1});
    EXPECT_EQ(scopes.find(outer, "V"), std::nullopt);
    EXPECT_EQ(indexes(scopes.declared(inner)), (std::vector<std::uint32_t>{1, 2, 3, 4}));
}

TEST(NamesGenericScopes, NothingDeclaredIsTheScopeAroundAndNoFrameFindsNothing) {
    detail::GenericScopes scopes;
    const detail::TypeScope none;
    EXPECT_EQ(scopes.find(none, "T"), std::nullopt);
    EXPECT_EQ(scopes.open(none, {}), none);
    const detail::TypeScope outer = scopes.open(none, {generic("T", 1)});
    EXPECT_EQ(scopes.open(outer, {}), outer);
    EXPECT_EQ(scopes.work().frames, 1U);
    EXPECT_EQ(scopes.work().entries, 1U);
    EXPECT_TRUE(scopes.declared(none).empty());
}
