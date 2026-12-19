// Bodies (slice 4 spec, Check stage 7): the scopes of locals, the lookup of a name in an expression
// and in a pattern, dot lookup through modules and types, and what is left deferred. No test here
// relies on the outcome of a member of a value.
#include "names/bodies.hpp"
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/imports.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::deferred_reason;
using names_fixture::Reported;
using names_fixture::reported;
using names_fixture::resolved;
using names_fixture::use_of;
using names_fixture::whole_word;
using nex::names::DeferReason;
using nex::names::Symbol;
using nex::names::SymbolKind;
using nex::names::UseKind;
using Diagnostics = std::vector<Reported>;

namespace detail = nex::names::detail;

// The context of the package after stage 7, run even when a signature is rejected.
[[nodiscard]] detail::Context through_bodies(const Checked& checked) {
    detail::Context context = detail::make_context(checked.map, checked.package);
    detail::collect_declarations(context);
    detail::resolve_imports(context);
    detail::resolve_signatures(context);
    detail::resolve_signature_lengths(context);
    detail::resolve_bodies(context);
    return context;
}

[[nodiscard]] Reported unresolved(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

[[nodiscard]] Reported private_item(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kPrivateItem.text(), .module = std::move(module), .line = line};
}

[[nodiscard]] Reported duplicate(std::string module, std::uint64_t line) {
    return Reported{.code = nex::names::kDuplicateDeclaration.text(),
                    .module = std::move(module),
                    .line = line};
}

// The line of the symbol's name in the module that declares it, 0 when it has no name span.
[[nodiscard]] std::uint64_t line_of(const Checked& checked, const Symbol& symbol) {
    if (!symbol.name_span) {
        return 0;
    }
    return checked.map.locate(symbol.name_span->file, symbol.name_span->begin)
        .value_or(nex::LineColumn{})
        .line;
}

// Whether a use was recorded at the n-th whole-word match of needle in the first module.
[[nodiscard]] bool has_use(const Checked& checked, std::string_view needle,
                           std::size_t occurrence = 0) {
    const std::string_view text =
        checked.map.text(checked.package.modules.front().tree.file()).value_or(std::string_view{});
    const std::optional<std::size_t> at = whole_word(text, needle, occurrence);
    if (!at) {
        ADD_FAILURE() << "no match " << occurrence << " of " << needle;
        return false;
    }
    return nex::names::use_at(checked.resolution.modules.front(), static_cast<std::uint32_t>(*at))
        .has_value();
}

// The reference's Counter.
constexpr std::string_view kCounter{"struct Counter {\n"
                                    "    count: usize,\n"
                                    "\n"
                                    "    fn is_empty() -> bool {\n"
                                    "        return count == 0\n"
                                    "    }\n"
                                    "\n"
                                    "    edit fn set(count: usize) {\n"
                                    "        self.count = count\n"
                                    "    }\n"
                                    "}\n"};

constexpr std::string_view kLookup{"enum Lookup {\n"
                                   "    found(u8),\n"
                                   "    missing,\n"
                                   "}\n"};

}  // namespace

TEST(NamesBodies, UnresolvedNameIsNx0301) {
    const Checked checked = check_one("fn size(input: View<u8>) -> usize {\n"
                                      "    return input.len + extra\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "input", 1)).kind, SymbolKind::param);
}

TEST(NamesBodies, ReferenceScopeExamples) {
    const Checked shadow = check_one("fn shadow() {\n"
                                     "    let n: usize = 1\n"
                                     "    {\n"
                                     "        let n: usize = 2\n"
                                     "        print(n)\n"
                                     "    }\n"
                                     "    print(n)\n"
                                     "}\n");
    EXPECT_EQ(reported(shadow), Diagnostics{});
    EXPECT_EQ(line_of(shadow, resolved(shadow, use_of(shadow, "main", "n", 2))), 4U);
    EXPECT_EQ(line_of(shadow, resolved(shadow, use_of(shadow, "main", "n", 3))), 2U);
    const Checked parameter = check_one("fn shadow_param(n: usize) {\n"
                                        "    {\n"
                                        "        let n: usize = 2\n"
                                        "        print(n)\n"
                                        "    }\n"
                                        "    print(n)\n"
                                        "}\n");
    EXPECT_EQ(reported(parameter), Diagnostics{});
    EXPECT_EQ(resolved(parameter, use_of(parameter, "main", "n", 2)).kind, SymbolKind::local);
    EXPECT_EQ(resolved(parameter, use_of(parameter, "main", "n", 3)).kind, SymbolKind::param);
    const Checked twice = check_one("fn twice() {\n"
                                    "    let n: usize = 1\n"
                                    "    let n: usize = 2\n"
                                    "}\n");
    EXPECT_EQ(reported(twice), Diagnostics{duplicate("main", 3)});
    const Checked reuse = check_one("fn reuse(n: usize) {\n"
                                    "    let n: usize = 1\n"
                                    "}\n");
    EXPECT_EQ(reported(reuse), Diagnostics{duplicate("main", 2)});
}

TEST(NamesBodies, DuplicateBindingIsRelatedToTheFirstAndStaysOutOfScope) {
    const Checked checked = check_one("fn f() {\n"
                                      "    let n = 1\n"
                                      "    var n = 2\n"
                                      "    const n = 3\n"
                                      "    print(n)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 3), duplicate("main", 4)}));
    ASSERT_EQ(checked.resolution.diagnostics.size(), 2U);
    for (const nex::Diagnostic& diagnostic : checked.resolution.diagnostics) {
        ASSERT_EQ(diagnostic.related.size(), 1U);
        EXPECT_EQ(
            checked.map
                .locate(diagnostic.related.front().span.file, diagnostic.related.front().span.begin)
                .value_or(nex::LineColumn{})
                .line,
            2U);
    }
    EXPECT_EQ(line_of(checked, resolved(checked, use_of(checked, "main", "n", 3))), 2U);
}

TEST(NamesBodies, LocalIsInScopeAfterItsInitializer) {
    EXPECT_EQ(reported(check_one("fn f() {\n    let x = x\n}\n")),
              Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(reported(check_one("fn f() {\n    const x = x\n}\n")),
              Diagnostics{unresolved("main", 2)});
}

TEST(NamesBodies, BlockEndsTheScopeOfItsLocals) {
    const Checked checked = check_one("fn f(c: bool) {\n"
                                      "    if c {\n"
                                      "        let a = 1\n"
                                      "    } else {\n"
                                      "        print(a)\n"
                                      "    }\n"
                                      "    for i in 0..3 {\n"
                                      "    }\n"
                                      "    print(i)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 5), unresolved("main", 9)}));
}

TEST(NamesBodies, ForCaptureAndArmBindingsMayBeShadowedInTheirBlock) {
    const Checked loop = check_one("fn f() {\n"
                                   "    for i in 0..3 {\n"
                                   "        let i: usize = 1\n"
                                   "        print(i)\n"
                                   "    }\n"
                                   "}\n");
    EXPECT_EQ(reported(loop), Diagnostics{});
    EXPECT_EQ(line_of(loop, resolved(loop, use_of(loop, "main", "i", 2))), 3U);
    const Checked capture = check_one("fn g() -> u8 {\n"
                                      "    return 1\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    g() catch |e| {\n"
                                      "        print(e)\n"
                                      "        let e: u8 = 1\n"
                                      "        print(e)\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(capture), Diagnostics{});
    EXPECT_EQ(line_of(capture, resolved(capture, use_of(capture, "main", "e", 1))), 5U);
    EXPECT_EQ(line_of(capture, resolved(capture, use_of(capture, "main", "e", 3))), 7U);
    const Checked arm = check_one("fn f(p: u8) {\n"
                                  "    match p {\n"
                                  "        a => {\n"
                                  "            let a: u8 = 1\n"
                                  "            print(a)\n"
                                  "        },\n"
                                  "        b => print(b),\n"
                                  "    }\n"
                                  "}\n");
    EXPECT_EQ(reported(arm), Diagnostics{});
    EXPECT_EQ(line_of(arm, resolved(arm, use_of(arm, "main", "a", 2))), 4U);
    EXPECT_EQ(line_of(arm, resolved(arm, use_of(arm, "main", "b", 1))), 7U);
}

TEST(NamesBodies, ArmAndCaptureBindingsEndWithTheirArm) {
    const Checked checked = check_one("fn f(p: u8) {\n"
                                      "    match p {\n"
                                      "        a => 0,\n"
                                      "        _ => a,\n"
                                      "    }\n"
                                      "    let x = p catch |e| e\n"
                                      "    print(e)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 4), unresolved("main", 7)}));
}

TEST(NamesBodies, RepeatedBindingInOnePatternIsNx0303) {
    const Checked checked = check_one("fn f(p: u8) {\n"
                                      "    let r = match p {\n"
                                      "        .pair(a, a) => 0,\n"
                                      "        _ => 1,\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{duplicate("main", 3)});
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(checked.resolution.diagnostics.front().related.size(), 1U);
}

TEST(NamesBodies, BareFieldParameterAndExplicitSelf) {
    const Checked checked = check_one(std::string{kCounter});
    EXPECT_EQ(reported(checked), Diagnostics{});
    const Symbol& bare = resolved(checked, use_of(checked, "main", "count", 1));
    EXPECT_EQ(bare.kind, SymbolKind::field);
    EXPECT_EQ(line_of(checked, bare), 2U);
    const Symbol& parameter = resolved(checked, use_of(checked, "main", "count", 4));
    EXPECT_EQ(parameter.kind, SymbolKind::param);
    EXPECT_EQ(line_of(checked, parameter), 8U);
    const nex::names::NameUse self = use_of(checked, "main", "self", 0);
    EXPECT_EQ(self.kind, UseKind::self_value);
    EXPECT_EQ(resolved(checked, self).kind, SymbolKind::self_value);
    // The token after the dot in self.count is the field, although the parameter hides the field
    // by its bare name in the same line.
    const nex::names::NameUse member = use_of(checked, "main", "count", 3);
    EXPECT_EQ(member.kind, UseKind::member);
    const Symbol& through_self = resolved(checked, member);
    EXPECT_EQ(through_self.kind, SymbolKind::field);
    EXPECT_EQ(line_of(checked, through_self), 2U);
    // The same declaration as the bare name, and not the parameter's.
    ASSERT_TRUE(through_self.name_span && bare.name_span && parameter.name_span);
    EXPECT_EQ(through_self.name_span->begin, bare.name_span->begin);
    EXPECT_NE(through_self.name_span->begin, parameter.name_span->begin);
}

// A local in a nested block hides the parameter, and the one in another method hides the field.
// Only self.count reaches the field in every one of them.
TEST(NamesBodies, NestedLocalHidesTheFieldAndTheParameterButNotSelfCount) {
    const Checked checked = check_one("struct Counter {\n"
                                      "    count: usize,\n"
                                      "    edit fn set(count: usize) {\n"
                                      "        {\n"
                                      "            let count = 1\n"
                                      "            self.count = count\n"
                                      "        }\n"
                                      "        self.count = count\n"
                                      "    }\n"
                                      "    fn get() -> usize {\n"
                                      "        let count = 2\n"
                                      "        return self.count + count\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    // The occurrences of "count": 0 field, 1 parameter, 2 nested local, 3 self.count (nested),
    // 4 its value (nested local), 5 self.count, 6 its value (parameter), 7 local in get, 8
    // self.count, 9 its operand (local).
    const auto expect_kind_at = [&checked](std::size_t occurrence, SymbolKind kind,
                                           std::uint64_t line) {
        const Symbol& symbol = resolved(checked, use_of(checked, "main", "count", occurrence));
        EXPECT_EQ(symbol.kind, kind) << occurrence;
        EXPECT_EQ(line_of(checked, symbol), line) << occurrence;
    };
    expect_kind_at(3, SymbolKind::field, 2);
    expect_kind_at(4, SymbolKind::local, 5);
    expect_kind_at(5, SymbolKind::field, 2);
    expect_kind_at(6, SymbolKind::param, 3);
    expect_kind_at(8, SymbolKind::field, 2);
    expect_kind_at(9, SymbolKind::local, 11);
    EXPECT_EQ(use_of(checked, "main", "count", 3).kind, UseKind::member);
    EXPECT_EQ(use_of(checked, "main", "count", 4).kind, UseKind::path);
}

TEST(NamesBodies, PrivateFieldByBareNameInAnotherModuleIsNx0302) {
    const Checked checked = check({{.path = "m",
                                    .text = "import s.{S, I}\n"
                                            "\n"
                                            "impl I for S {\n"
                                            "    pub fn f() -> u8 {\n"
                                            "        return n\n"
                                            "    }\n"
                                            "}\n"},
                                   {.path = "s",
                                    .text = "pub struct S {\n"
                                            "    n: u8,\n"
                                            "}\n"
                                            "pub interface I {\n"
                                            "    fn f() -> u8\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{private_item("m", 5)});
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    const auto& related = checked.resolution.diagnostics.front().related;
    ASSERT_EQ(related.size(), 1U);
    EXPECT_EQ(related.front().span.file, checked.package.modules.back().tree.file());
    EXPECT_EQ(checked.map.locate(related.front().span.file, related.front().span.begin)
                  .value_or(nex::LineColumn{})
                  .line,
              2U);
}

TEST(NamesBodies, StaticMemberOnlyAGenericImplSuppliesIsDeferred) {
    const Checked checked = check_one("struct Box<T> {\n"
                                      "    value: T,\n"
                                      "}\n"
                                      "interface Factory {\n"
                                      "    static fn make() -> u8\n"
                                      "}\n"
                                      "impl Factory for Box<u8> {\n"
                                      "    static fn make() -> u8 {\n"
                                      "        return 1\n"
                                      "    }\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    Box.make()\n"
                                      "    Box.nothing()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 14)});
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::generic_type);
}

TEST(NamesBodies, StaticFnHasNoFieldsAndNoSelf) {
    EXPECT_EQ(reported(check_one("struct C {\n"
                                 "    count: usize,\n"
                                 "    static fn make() -> usize {\n"
                                 "        return count\n"
                                 "    }\n"
                                 "}\n")),
              Diagnostics{unresolved("main", 4)});
    EXPECT_EQ(reported(check_one("struct C {\n"
                                 "    static fn make() {\n"
                                 "        print(self)\n"
                                 "    }\n"
                                 "}\n")),
              Diagnostics{unresolved("main", 3)});
}

TEST(NamesBodies, SelfOutsideAMethodIsNx0301) {
    EXPECT_EQ(reported(check_one("fn f() {\n    print(self)\n}\n")),
              Diagnostics{unresolved("main", 2)});
}

TEST(NamesBodies, MethodByBareNameIsNx0301WithHelp) {
    const Checked checked = check_one("struct C {\n"
                                      "    fn a() -> u8 {\n"
                                      "        return 1\n"
                                      "    }\n"
                                      "    fn b() -> u8 {\n"
                                      "        return a()\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 6)});
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    const std::optional<std::string>& help = checked.resolution.diagnostics.front().help;
    ASSERT_TRUE(help.has_value());
    EXPECT_TRUE(help.value_or("").contains("self.a()"));
}

TEST(NamesBodies, NoHelpToCallAMethodWhereThereIsNoReceiver) {
    const Checked checked = check_one("struct C {\n"
                                      "    fn a() -> u8 {\n"
                                      "        return 1\n"
                                      "    }\n"
                                      "    static fn b() -> u8 {\n"
                                      "        return a()\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 6)});
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_FALSE(checked.resolution.diagnostics.front().help.has_value());
}

TEST(NamesBodies, BareNameInAMethodOfAnUnresolvedImplTargetIsDeferred) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn f() -> u8\n"
                                      "}\n"
                                      "impl I for Missing {\n"
                                      "    fn f() -> u8 {\n"
                                      "        return n\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 4)});
    EXPECT_EQ(deferred_reason(checked, "main", "n"), DeferReason::unknown_receiver);
}

TEST(NamesBodies, ModuleMemberResolvesAndPrivateIsNx0302) {
    const std::string records{"fn helper() -> u32 {\n"
                              "    return 1\n"
                              "}\n"
                              "\n"
                              "pub fn version() -> u32 {\n"
                              "    return 2\n"
                              "}\n"};
    const Checked checked = check({{.path = "main",
                                    .text = "import records\n"
                                            "\n"
                                            "fn main() {\n"
                                            "    print(records.helper())\n"
                                            "}\n"},
                                   {.path = "records", .text = records}});
    EXPECT_EQ(reported(checked), Diagnostics{private_item("main", 4)});
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(checked.resolution.diagnostics.front().related.size(), 1U);
    const Checked visible = check({{.path = "main",
                                    .text = "import records\n"
                                            "\n"
                                            "fn main() {\n"
                                            "    print(records.version())\n"
                                            "    print(records.nothing())\n"
                                            "}\n"},
                                   {.path = "records", .text = records}});
    EXPECT_EQ(reported(visible), Diagnostics{unresolved("main", 5)});
    EXPECT_EQ(resolved(visible, use_of(visible, "main", "version")).kind, SymbolKind::function);
}

TEST(NamesBodies, TypeMembers) {
    const Checked checked = check_one("import std.fs.{File}\n" + std::string{kLookup} +
                                      "struct Counter {\n"
                                      "    count: usize,\n"
                                      "    static fn make() -> usize {\n"
                                      "        return 1\n"
                                      "    }\n"
                                      "    edit fn reset() {\n"
                                      "    }\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    print(Lookup.found(1))\n"
                                      "    print(Lookup.nothing)\n"
                                      "    Counter.reset()\n"
                                      "    print(Counter.make())\n"
                                      "    print(Counter.count)\n"
                                      "    let a = File.open(\"records.bin\")\n"
                                      "    print(u32.max)\n"
                                      "    print(str.len)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 16), unresolved("main", 17),
                                              unresolved("main", 19), unresolved("main", 22)}));
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "found", 1)).kind, SymbolKind::enum_case);
    EXPECT_TRUE(resolved(checked, use_of(checked, "main", "make", 1)).is_static);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "open")).kind, SymbolKind::method);
    EXPECT_EQ(deferred_reason(checked, "main", "max"), DeferReason::library_member);
}

// ----- An interface used as a type receiver -----

namespace {

[[nodiscard]] bool failed(const Checked& checked, std::string_view module, std::string_view needle,
                          std::size_t occurrence = 0) {
    return std::holds_alternative<nex::names::Failed>(
        use_of(checked, module, needle, occurrence).outcome);
}

}  // namespace

TEST(NamesBodies, MissingMemberOnAnInterfaceTypeIsNx0301) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn run()\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    I.nope()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 5)});
    EXPECT_TRUE(failed(checked, "main", "nope"));
    // The interface itself is the type that the path names.
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "I", 1)).kind, SymbolKind::interface);
}

TEST(NamesBodies, InstanceSignatureThroughAnInterfaceTypeNeedsAValue) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn run()\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    I.run()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 5)});
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_TRUE(checked.resolution.diagnostics.front().message.contains("needs a value of type"));
    EXPECT_TRUE(failed(checked, "main", "run", 1));
}

TEST(NamesBodies, StaticSignatureOfAnInterfaceTypeResolves) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn run()\n"
                                      "    static fn make() -> u8\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    I.make()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    const Symbol& made = resolved(checked, use_of(checked, "main", "make", 1));
    EXPECT_EQ(made.kind, SymbolKind::method);
    EXPECT_TRUE(made.is_static);
    EXPECT_EQ(line_of(checked, made), 3U);
}

TEST(NamesBodies, InterfaceTypeThroughAnAliasGetsTypeMemberLookup) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn run()\n"
                                      "    static fn make() -> u8\n"
                                      "}\n"
                                      "type Alias = I\n"
                                      "type Loop = Back\n"
                                      "type Back = Loop\n"
                                      "fn f() {\n"
                                      "    Alias.make()\n"
                                      "    Alias.nope()\n"
                                      "    Alias.run()\n"
                                      "    Loop.anything()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 10), unresolved("main", 11)}));
    EXPECT_TRUE(resolved(checked, use_of(checked, "main", "make", 1)).is_static);
    EXPECT_TRUE(failed(checked, "main", "nope"));
    EXPECT_TRUE(failed(checked, "main", "run", 1));
    // An alias cycle is not an interface: the retained deferral.
    EXPECT_EQ(deferred_reason(checked, "main", "anything"), DeferReason::unknown_receiver);
}

TEST(NamesBodies, ImportedInterfaceTypeGetsTypeMemberLookup) {
    const Checked checked = check({{.path = "main",
                                    .text = "import api.{I}\n"
                                            "fn f() {\n"
                                            "    I.make()\n"
                                            "    I.nope()\n"
                                            "    I.run()\n"
                                            "    I.hidden()\n"
                                            "}\n"},
                                   {.path = "api",
                                    .text = "pub interface I {\n"
                                            "    fn run()\n"
                                            "    static fn make() -> u8\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 4), unresolved("main", 5), unresolved("main", 6)}));
    EXPECT_TRUE(resolved(checked, use_of(checked, "main", "make")).is_static);
    EXPECT_TRUE(failed(checked, "main", "nope"));
    EXPECT_TRUE(failed(checked, "main", "run"));
    EXPECT_TRUE(failed(checked, "main", "hidden"));
}

TEST(NamesBodies, InterfaceTypeThroughAModulePathGetsTypeMemberLookup) {
    const Checked checked = check({{.path = "main",
                                    .text = "import api\n"
                                            "fn f() {\n"
                                            "    api.I.make()\n"
                                            "    api.I.nope()\n"
                                            "}\n"},
                                   {.path = "api",
                                    .text = "pub interface I {\n"
                                            "    static fn make() -> u8\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 4)});
    EXPECT_TRUE(resolved(checked, use_of(checked, "main", "make")).is_static);
}

TEST(NamesBodies, InterfaceNameShadowedByAParameterOrALocalIsAValue) {
    const Checked checked = check_one("interface I {\n"
                                      "    static fn make() -> u8\n"
                                      "}\n"
                                      "fn f(I: View<u8>) {\n"
                                      "    print(I.len)\n"
                                      "    I.make()\n"
                                      "}\n"
                                      "fn g(x: View<u8>) {\n"
                                      "    let I = x\n"
                                      "    print(I.len)\n"
                                      "    I.other()\n"
                                      "}\n"
                                      "fn h() {\n"
                                      "    I.make()\n"
                                      "}\n");
    // The value has the members of a view, not those of the interface of its name.
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 6), unresolved("main", 11)}));
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "I", 2)).kind, SymbolKind::param);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "len", 0)).kind, SymbolKind::field);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "I", 5)).kind, SymbolKind::local);
    EXPECT_TRUE(failed(checked, "main", "make", 1));
    EXPECT_TRUE(failed(checked, "main", "other"));
    // Where nothing hides it, the name is the interface.
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "I", 7)).kind, SymbolKind::interface);
    EXPECT_TRUE(resolved(checked, use_of(checked, "main", "make", 2)).is_static);
}

TEST(NamesBodies, InterfaceImportedUnderAnAliasGetsTypeMemberLookup) {
    const Checked checked = check({{.path = "main",
                                    .text = "import api.{I as J}\n"
                                            "fn f() {\n"
                                            "    J.make()\n"
                                            "    J.nope()\n"
                                            "    J.run()\n"
                                            "}\n"},
                                   {.path = "api",
                                    .text = "pub interface I {\n"
                                            "    fn run()\n"
                                            "    static fn make() -> u8\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 4), unresolved("main", 5)}));
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "J", 1)).kind, SymbolKind::interface);
    EXPECT_TRUE(resolved(checked, use_of(checked, "main", "make")).is_static);
    EXPECT_TRUE(failed(checked, "main", "nope"));
    EXPECT_TRUE(failed(checked, "main", "run"));
}

TEST(NamesBodies, InterfaceValueMembersStayDeferred) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn run()\n"
                                      "    static fn make() -> u8\n"
                                      "}\n"
                                      "fn f(x: I) {\n"
                                      "    x.run()\n"
                                      "    x.nope()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "run", 1), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "nope"), DeferReason::unknown_receiver);
}

// Whether an interface is a type of values is for slice 5 to say. Until then, however a value of
// that type is reached, its members are deferred and none is reported.
TEST(NamesBodies, MembersOfAnInterfaceTypedFieldResultAndLocalStayDeferred) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn run()\n"
                                      "}\n"
                                      "struct S {\n"
                                      "    held: I,\n"
                                      "}\n"
                                      "fn give(x: I) -> I {\n"
                                      "    return x\n"
                                      "}\n"
                                      "fn f(s: S, x: I) {\n"
                                      "    s.held.nope()\n"
                                      "    give(x).gone()\n"
                                      "    let local: I = x\n"
                                      "    local.missing()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    for (const std::string_view name : {"nope", "gone", "missing"}) {
        EXPECT_EQ(deferred_reason(checked, "main", name), DeferReason::unknown_receiver) << name;
    }
}

TEST(NamesBodies, PrivateStaticMethodOfAnotherModuleIsNx0302) {
    const Checked checked = check({{.path = "main",
                                    .text = "import s.{S}\n"
                                            "fn f() {\n"
                                            "    S.make()\n"
                                            "}\n"},
                                   {.path = "s",
                                    .text = "pub struct S {\n"
                                            "    static fn make() {\n"
                                            "    }\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{private_item("main", 3)});
}

TEST(NamesBodies, TypeMembersAreFoundThroughAnAlias) {
    const Checked checked = check_one("type Found = Lookup\n" + std::string{kLookup} +
                                      "type A = B\n"
                                      "type B = A\n"
                                      "fn f() {\n"
                                      "    print(Found.missing)\n"
                                      "    print(A.anything)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "missing", 1)).kind, SymbolKind::enum_case);
    EXPECT_EQ(deferred_reason(checked, "main", "anything"), DeferReason::unknown_receiver);
}

TEST(NamesBodies, PreludeAndTestContext) {
    const Checked checked = check_one("fn f() {\n"
                                      "    print(1)\n"
                                      "    assert(true)\n"
                                      "}\n"
                                      "test \"context\" {\n"
                                      "    expect.equal(1, 1)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "print")).kind, SymbolKind::function);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "assert")).kind, SymbolKind::function);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "expect")).kind, SymbolKind::test_context);
    EXPECT_EQ(reported(check_one("fn g() {\n    expect.equal(1, 1)\n}\n")),
              Diagnostics{unresolved("main", 2)});
}

TEST(NamesBodies, LeadingDotCasesAreDeferred) {
    const Checked checked = check_one("fn f() {\n"
                                      "    throw .missing_length\n"
                                      "}\n"
                                      "fn g(p: u8) {\n"
                                      "    match p {\n"
                                      "        .some(x) => print(x),\n"
                                      "        _ => print(p),\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "missing_length"), DeferReason::leading_dot_case);
    EXPECT_EQ(deferred_reason(checked, "main", "some"), DeferReason::leading_dot_case);
}

TEST(NamesBodies, WrongKindIsDeferred) {
    const Checked checked = check({{.path = "main",
                                    .text = "import records\n"
                                            "struct Counter {\n"
                                            "    n: u8,\n"
                                            "}\n"
                                            "fn f() {\n"
                                            "    let x = Counter\n"
                                            "    let m = records\n"
                                            "    let c = Counter()\n"
                                            "    let t = usize\n"
                                            "    let b = bool(1)\n"
                                            "}\n"},
                                   {.path = "records", .text = ""}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "Counter", 1), DeferReason::wrong_kind);
    EXPECT_EQ(deferred_reason(checked, "main", "records", 1), DeferReason::wrong_kind);
    EXPECT_EQ(deferred_reason(checked, "main", "Counter", 2), DeferReason::wrong_kind);
    EXPECT_EQ(deferred_reason(checked, "main", "usize"), DeferReason::wrong_kind);
    EXPECT_EQ(deferred_reason(checked, "main", "bool"), DeferReason::wrong_kind);
}

TEST(NamesBodies, NumericConversionResolvesTheType) {
    const Checked checked = check_one("type Index = u32\n"
                                      "fn f(x: u8) {\n"
                                      "    print(usize(x))\n"
                                      "    print(Index(x))\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    const Symbol& type = resolved(checked, use_of(checked, "main", "usize"));
    EXPECT_EQ(type.kind, SymbolKind::builtin_type);
    EXPECT_EQ(type.name, "usize");
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "Index", 1)).kind, SymbolKind::type_alias);
}

TEST(NamesBodies, StructLiteralFields) {
    const std::string config{"struct Config {\n"
                             "    port: u16,\n"
                             "    retries: u8 = 3,\n"
                             "}\n"
                             "fn config() -> Config {\n"};
    const Checked accepted = check_one(config + "    return Config { port: 8080 }\n}\n");
    EXPECT_EQ(reported(accepted), Diagnostics{});
    const nex::names::NameUse port = use_of(accepted, "main", "port", 1);
    EXPECT_EQ(port.kind, UseKind::literal_field);
    EXPECT_EQ(resolved(accepted, port).kind, SymbolKind::field);
    EXPECT_EQ(resolved(accepted, use_of(accepted, "main", "Config", 2)).kind,
              SymbolKind::struct_type);
    const Checked unknown = check_one(config + "    return Config { port: 1, speed: 3 }\n}\n");
    EXPECT_EQ(reported(unknown), Diagnostics{});
    EXPECT_EQ(deferred_reason(unknown, "main", "speed"), DeferReason::later_rule);
    const Checked hidden = check({{.path = "config",
                                   .text = "pub struct Config {\n"
                                           "    pub port: u16,\n"
                                           "    secret: u8 = 0,\n"
                                           "}\n"},
                                  {.path = "main",
                                   .text = "import config.{Config}\n"
                                           "\n"
                                           "fn main() {\n"
                                           "    let c = Config { port: 1, secret: 2 }\n"
                                           "}\n"}});
    EXPECT_EQ(reported(hidden), Diagnostics{private_item("main", 4)});
}

TEST(NamesBodies, StructLiteralPathIsATypePosition) {
    const Checked checked = check_one("struct Config {\n"
                                      "    port: u16,\n"
                                      "}\n"
                                      "enum E {\n"
                                      "    a,\n"
                                      "}\n"
                                      "fn f<T>() {\n"
                                      "    let Config = 1\n"
                                      "    let c = Config { port: 1 }\n"
                                      "    let t = T { left: Config }\n"
                                      "    let e = E { right: 1 }\n"
                                      "    let m = Missing { gone: nothing }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 12), unresolved("main", 12)}));
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "Config", 2)).kind,
              SymbolKind::struct_type);
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "left"), DeferReason::unknown_receiver);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "Config", 3)).kind, SymbolKind::local);
    EXPECT_EQ(deferred_reason(checked, "main", "E", 1), DeferReason::wrong_kind);
    EXPECT_EQ(deferred_reason(checked, "main", "right"), DeferReason::unknown_receiver);
    EXPECT_FALSE(has_use(checked, "gone"));
}

TEST(NamesBodies, UnknownCaseUnderThrowIsDeferred) {
    const std::string errors{"enum DecodeError {\n"
                             "    truncated,\n"
                             "}\n"
                             "fn f() {\n"};
    const Checked checked = check_one(errors + "    throw DecodeError.nothing\n"
                                               "    throw DecodeError.bad(1)\n"
                                               "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "nothing"), DeferReason::later_rule);
    EXPECT_EQ(deferred_reason(checked, "main", "bad"), DeferReason::later_rule);
    EXPECT_EQ(reported(check_one("fn f() {\n    throw Nothing.x\n}\n")),
              Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(reported(check_one(errors + "    print(DecodeError.nothing)\n}\n")),
              Diagnostics{unresolved("main", 5)});
}

TEST(NamesBodies, ThrowOfAStaticFnResolvesIt) {
    const Checked checked = check_one("enum E {\n"
                                      "    a,\n"
                                      "}\n"
                                      "interface Make {\n"
                                      "    static fn make() -> E\n"
                                      "}\n"
                                      "impl Make for E {\n"
                                      "    static fn make() -> E {\n"
                                      "        return E.a\n"
                                      "    }\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    throw E.make()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "make", 2)).kind, SymbolKind::method);
}

// Only the thrown path, and one call of it, may name a case that does not exist (NX0503, slice 5),
// with parentheses or without. A further call does not pass that on to the path inside.
TEST(NamesBodies, TheThrowExceptionReachesOneCallAndNoFurther) {
    const Checked checked = check_one("enum E {\n"
                                      "    a,\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    throw E.one\n"
                                      "    throw (E.two)\n"
                                      "    throw E.three()\n"
                                      "    throw (E.four)()\n"
                                      "    throw (E.five())\n"
                                      "    throw E.call1()()\n"
                                      "    throw (E.call2())()\n"
                                      "    throw ((E.call3()))(E.a)\n"
                                      "    throw E.call4()()()\n"
                                      "    throw E.six(E.argument)\n"
                                      "    throw E.a()()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 10), unresolved("main", 11), unresolved("main", 12),
                           unresolved("main", 13), unresolved("main", 14)}));
    for (const std::string_view excused : {"one", "two", "three", "four", "five", "six"}) {
        EXPECT_EQ(deferred_reason(checked, "main", excused), DeferReason::later_rule) << excused;
    }
    for (const std::string_view nested : {"call1", "call2", "call3", "call4"}) {
        EXPECT_TRUE(
            std::holds_alternative<nex::names::Failed>(use_of(checked, "main", nested).outcome))
            << nested;
    }
}

TEST(NamesBodies, CasePatterns) {
    const Checked checked = check_one(std::string{kLookup} + "fn f(l: Lookup) -> u8 {\n"
                                                             "    return match l {\n"
                                                             "        Lookup.found(x) => x,\n"
                                                             "        Lookup.gone => 0,\n"
                                                             "    }\n"
                                                             "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 8)});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "found", 1)).kind, SymbolKind::enum_case);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "Lookup", 2)).kind, SymbolKind::enum_type);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "x", 1)).kind, SymbolKind::local);
}

TEST(NamesBodies, CasePatternPathIsATypePosition) {
    const Checked checked = check_one("struct S {\n"
                                      "    n: u8,\n"
                                      "}\n"
                                      "fn g() {\n"
                                      "}\n"
                                      "fn f<T>(p: u8) {\n"
                                      "    match p {\n"
                                      "        S.n(a) => print(a),\n"
                                      "        g.x(b) => print(b),\n"
                                      "        T.y(c) => print(c),\n"
                                      "        Option.some(d) => print(d),\n"
                                      "        Option.most => print(p),\n"
                                      "        AllocError.other(f) => print(f),\n"
                                      "        str.len => print(p),\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 8), unresolved("main", 9), unresolved("main", 14)}));
    // The library defines the other members of a built-in type.
    EXPECT_EQ(deferred_reason(checked, "main", "most"), DeferReason::library_member);
    EXPECT_EQ(deferred_reason(checked, "main", "other"), DeferReason::library_member);
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "y"), DeferReason::unknown_receiver);
    EXPECT_FALSE(has_use(checked, "x"));
}

TEST(NamesBodies, PoisonedBindingIsSilent) {
    const Checked checked = check_one("import missing.{x}\n"
                                      "fn f() {\n"
                                      "    x()\n"
                                      "    x.y()\n"
                                      "    let a = x { z: 1 }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 1)});
}

TEST(NamesBodies, FailedSegmentStopsThePath) {
    const Checked checked = check_one("fn f() {\n    print(nothing.a.b)\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 2)});
    EXPECT_FALSE(has_use(checked, "a"));
    EXPECT_FALSE(has_use(checked, "b"));
}

TEST(NamesBodies, GenericParameterInAnExpressionIsDeferred) {
    const Checked checked = check_one("fn f<T>() {\n    T.make()\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "make"), DeferReason::unknown_receiver);
}

// A generic parameter shadows a package type, an import and the prelude in an expression, as it
// does in a type position. It is no value, so nothing resolves to it, and what follows is deferred.
TEST(NamesBodies, AGenericParameterShadowsAPackageTypeInAnExpression) {
    const Checked checked = check_one("struct T {\n"
                                      "    n: u8,\n"
                                      "}\n"
                                      "fn f<T>(x: [u8; T.size]) {\n"
                                      "    let v = T\n"
                                      "    let a = T.nope\n"
                                      "    T.more.deeper()\n"
                                      "    let b = v.field\n"
                                      "}\n"
                                      "fn g() {\n"
                                      "    let c = T.nope\n"
                                      "}\n");
    // Only where no generic parameter has the name is it the struct.
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 11)});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 2), DeferReason::generic_type);  // the length
    EXPECT_EQ(deferred_reason(checked, "main", "T", 3), DeferReason::generic_type);  // the value
    EXPECT_EQ(deferred_reason(checked, "main", "T", 4), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "more"), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "deeper"), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "field"), DeferReason::unknown_receiver);
}

TEST(NamesBodies, AGenericParameterShadowsAnImportAndThePrelude) {
    const Checked checked = check({{.path = "main",
                                    .text = "import other.{Item}\n"
                                            "fn f<Item, print, other>() {\n"
                                            "    let a = Item.nope\n"
                                            "    let b = print.nope\n"
                                            "    let c = other.nope\n"
                                            "}\n"},
                                   {.path = "other", .text = "pub struct Item {\n}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    for (const std::string_view name : {"Item", "print", "other"}) {
        EXPECT_EQ(deferred_reason(checked, "main", name, name == "print" ? 1 : 2),
                  DeferReason::generic_type)
            << name;
    }
}

// Locals, parameters and the fields of the receiver come before a generic parameter.
TEST(NamesBodies, LocalsAndReceiverFieldsComeBeforeAGenericParameter) {
    const Checked checked = check_one("struct S<F> {\n"
                                      "    F: u8,\n"
                                      "    fn get() {\n"
                                      "        print(F)\n"
                                      "    }\n"
                                      "}\n"
                                      "fn f<L, P>(P: u8) {\n"
                                      "    print(P)\n"
                                      "    if true {\n"
                                      "        let L = 1\n"
                                      "        print(L)\n"
                                      "    }\n"
                                      "    L.zero()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "F", 2)).kind, SymbolKind::field);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "P", 2)).kind, SymbolKind::param);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "L", 2)).kind, SymbolKind::local);
    EXPECT_EQ(deferred_reason(checked, "main", "L", 3), DeferReason::generic_type);
}

TEST(NamesBodies, GenericParameterInASignatureLengthOrADefaultIsDeferred) {
    const Checked checked = check_one("fn f<T>(a: [u8; T.size]) {\n"
                                      "}\n"
                                      "struct S<U> {\n"
                                      "    n: u8 = U.zero(),\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "U", 1), DeferReason::generic_type);
}

TEST(NamesBodies, ArrayLengthsInSignaturesUseModuleScope) {
    const Checked checked = check_one("fn f(a: [u8; n]) { }\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
    const Checked constant = check_one("const n: usize = 4\nfn f(a: [u8; n]) { }\n");
    EXPECT_EQ(reported(constant), Diagnostics{});
    EXPECT_FALSE(constant.resolution.signatures_rejected);
    // A parameter is not in scope there, and the bodies are not resolved after that.
    const Checked parameter = check_one("fn f(n: usize, a: [u8; n]) {\n    nope()\n}\n");
    EXPECT_EQ(reported(parameter), Diagnostics{unresolved("main", 1)});
}

TEST(NamesBodies, ArrayLengthsInABodyUseTheCurrentScope) {
    const Checked checked = check_one("fn f() {\n"
                                      "    const n: usize = 4\n"
                                      "    let a: [u8; n] = [0]\n"
                                      "    let b: [u8; m] = [0]\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 4)});
    EXPECT_FALSE(checked.resolution.signatures_rejected);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "n", 1)).kind, SymbolKind::local);
}

TEST(NamesBodies, DefaultsConstantsAndComptimeAsserts) {
    EXPECT_EQ(reported(check_one("struct C {\n    port: u16 = missing,\n}\n")),
              Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(reported(check_one("const a = missing\n")), Diagnostics{unresolved("main", 1)});
    EXPECT_EQ(reported(check_one("comptime assert(missing > 0)\n")),
              Diagnostics{unresolved("main", 1)});
    EXPECT_EQ(reported(check_one("fn f() {\n    comptime assert(missing > 0)\n}\n")),
              Diagnostics{unresolved("main", 2)});
    // A default sees the module, not the fields.
    EXPECT_EQ(reported(check_one("const max_retries: u8 = 3\n"
                                 "struct Config {\n"
                                 "    retries: u8 = max_retries,\n"
                                 "}\n")),
              Diagnostics{});
    EXPECT_EQ(reported(check_one("struct C {\n    a: u8,\n    b: u8 = a,\n}\n")),
              Diagnostics{unresolved("main", 3)});
}

TEST(NamesBodies, DuplicateDeclarationsAreNotResolvedFurther) {
    const Checked checked = check_one("fn f() {\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    nope()\n"
                                      "}\n"
                                      "const c = 1\n"
                                      "const c = nope\n"
                                      "struct S {\n"
                                      "    fn m() {\n"
                                      "    }\n"
                                      "    fn m() {\n"
                                      "        nope()\n"
                                      "    }\n"
                                      "}\n"
                                      "struct S {\n"
                                      "    n: u8 = nope,\n"
                                      "    fn m() {\n"
                                      "        nope()\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 3), duplicate("main", 7),
                                              duplicate("main", 11), duplicate("main", 15)}));
}

TEST(NamesBodies, ParameterMayShareANameWithAFunctionOrAType) {
    const Checked checked = check_one("fn count(count: usize) -> usize {\n"
                                      "    return count\n"
                                      "}\n"
                                      "fn g(u8: u8) -> u8 {\n"
                                      "    return u8\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "count", 2)).kind, SymbolKind::param);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "u8", 3)).kind, SymbolKind::param);
}

namespace {

// A text in which a backtick stands before the first character of every name that is a use. mark
// takes the backticks out and keeps the offsets of the names in the text that is left.
struct Marked {
    std::string text;
    std::vector<std::uint32_t> uses;
};

[[nodiscard]] Marked mark(std::string_view marked) {
    Marked result;
    for (const char character : marked) {
        if (character == '`') {
            result.uses.push_back(static_cast<std::uint32_t>(result.text.size()));
        } else {
            result.text.push_back(character);
        }
    }
    return result;
}

// The word that starts at the offset, and the offset: "count@42".
[[nodiscard]] std::string word_at(std::string_view text, std::uint32_t begin) {
    std::size_t end = begin;
    while (end < text.size() && names_fixture::is_word_character(text[end])) {
        ++end;
    }
    return std::format("{}@{}", text.substr(begin, end - begin), begin);
}

// The words at these offsets of the text, each with its offset.
[[nodiscard]] std::vector<std::string> words_at(std::string_view text,
                                                std::span<const std::uint32_t> offsets) {
    return offsets | std::views::transform([text](std::uint32_t at) { return word_at(text, at); }) |
           std::ranges::to<std::vector>();
}

// The recorded words are the expected ones, in order. The lists are long, so a gap is also shown
// by itself.
void expect_same_words(const std::vector<std::string>& recorded,
                       const std::vector<std::string>& expected) {
    std::vector<std::string> missing;
    std::vector<std::string> extra;
    std::vector<std::string> sorted_recorded = recorded;
    std::vector<std::string> sorted_expected = expected;
    std::ranges::sort(sorted_recorded);
    std::ranges::sort(sorted_expected);
    std::ranges::set_difference(sorted_expected, sorted_recorded, std::back_inserter(missing));
    std::ranges::set_difference(sorted_recorded, sorted_expected, std::back_inserter(extra));
    EXPECT_EQ(missing, std::vector<std::string>{});
    EXPECT_EQ(extra, std::vector<std::string>{});
    EXPECT_EQ(recorded, expected);
}

// The line of the first match of needle in text.
[[nodiscard]] std::uint64_t line_containing(std::string_view text, std::string_view needle) {
    const std::size_t at = text.find(needle);
    if (at == std::string_view::npos) {
        ADD_FAILURE() << "no " << needle;
        return 0;
    }
    return static_cast<std::uint64_t>(std::ranges::count(text.substr(0, at), '\n')) + 1;
}

// One of each construct that holds a name: the children of unary, binary, call, subscript (both
// bounds), member, propagate, array (with a spread), struct literal, catch, match and block
// expressions; of discard, assignment, binding, constant, return, for and expression statements;
// patterns with bindings; the array lengths of a signature and of a local type. Declarations and
// the names that bind (i, x, y, e) are not uses. The mistake is self in a function.
constexpr std::string_view kEveryKindOfUse{
    "import std.`fs.{`File}\n"
    "const n: `usize = 4\n"
    "enum Lookup {\n"
    "    found(`u8),\n"
    "    missing,\n"
    "}\n"
    "struct Counter {\n"
    "    count: `usize,\n"
    "    fn run(a: [`u8; `n], f: `File, k: `usize) -> `u8 {\n"
    "        var total: [`u8; `n] = [0, ..`a]\n"
    "        const m: `usize = 3\n"
    "        let w: [`u8; `m] = [0]\n"
    "        let l = `Lookup.`found(`a[0])\n"
    "        let c = `Counter { `count: `usize(`n) }\n"
    "        let part = `a[`k..`n]\n"
    "        `total[^1] += -`c.`count\n"
    "        for i in 0..`n {\n"
    "            _ = !(`i == `n)\n"
    "        }\n"
    "        `self.`count = `self.`count + `w[0]\n"
    "        let q = `count\n"
    "        match `l {\n"
    "            `Lookup.`found(x) => `print(`x),\n"
    "            .`missing => `print(`self.`count),\n"
    "        }\n"
    "        `f.`close()?\n"
    "        return `g(`total, `f) catch |e| match `l { `Lookup.`found(y) => `y, _ => `e }\n"
    "    }\n"
    "}\n"
    "fn g(a: [`u8; `n], f: `File) -> `u8 {\n"
    "    `print(`self.`only_in_g)\n"
    "    return 0\n"
    "}\n"};

}  // namespace

TEST(NamesBodies, EveryUseIsRecordedOnceInOrder) {
    const Checked checked =
        check_one("import std.fs.{File}\n" + std::string{kCounter} + std::string{kLookup} +
                  "const n: usize = 4\n"
                  "fn g(a: [u8; n], f: File) -> u8 {\n"
                  "    var total: [u8; n] = [0, ..a]\n"
                  "    let l = Lookup.found(a[0])\n"
                  "    let c = Counter { count: usize(n) }\n"
                  "    total[^1] += -c.count\n"
                  "    for i in 0..n {\n"
                  "        _ = !(i == n)\n"
                  "    }\n"
                  "    match l {\n"
                  "        Lookup.found(x) => print(x),\n"
                  "        .missing => print(self.a.b),\n"
                  "    }\n"
                  "    f.close()?\n"
                  "    return g(total, f) catch |e| e\n"
                  "}\n");
    // The one mistake: g is a function, so it has no self.
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 28)});
    for (const nex::names::ModuleResolution& module : checked.resolution.modules) {
        for (std::size_t at = 1; at < module.uses.size(); ++at) {
            EXPECT_LT(module.uses[at - 1].name.begin, module.uses[at].name.begin);
        }
    }
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "total", 1)).kind, SymbolKind::local);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "e", 1)).kind, SymbolKind::local);
}

// Completeness: the uses are exactly the names that kEveryKindOfUse marks, in order. The marks are
// written by hand and not read from the tree, so a child that the walk skips leaves a name out.
TEST(NamesBodies, EveryUseIsRecordedWhereItIsWritten) {
    const Marked source = mark(kEveryKindOfUse);
    const Checked checked = check_one(source.text);
    // The one mistake: g is a function, so it has no self.
    EXPECT_EQ(reported(checked),
              Diagnostics{unresolved("main", line_containing(source.text, "only_in_g"))});
    const std::vector<nex::names::NameUse>& uses = checked.resolution.modules.front().uses;
    const std::vector<std::uint32_t> begins =
        uses |
        std::views::transform([](const nex::names::NameUse& use) { return use.name.begin; }) |
        std::ranges::to<std::vector>();
    expect_same_words(words_at(source.text, begins), words_at(source.text, source.uses));
    // The same names at the same places, which the words alone would not tell apart.
    EXPECT_EQ(begins, source.uses);
    // Binding names do not look anything up, so they are not uses.
    EXPECT_FALSE(has_use(checked, "x", 0));
}

TEST(NamesBodies, RepeatedParameterIsNotBoundInTheBody) {
    // A repeated parameter rejects the signature, so only the stages show what a body would see.
    const Checked checked = check_one("fn f(a: u8, a: u16) {\n    print(a)\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{duplicate("main", 1)});
    const detail::Context context = through_bodies(checked);
    EXPECT_EQ(context.reports.size(), 1U);
    const auto& uses = context.result.modules.front().uses;
    const auto use = std::ranges::find_if(uses, [&checked](const nex::names::NameUse& each) {
        return checked.map.text(each.name.file)
                   .value_or("")
                   .substr(each.name.begin, each.name.end - each.name.begin) == "a";
    });
    ASSERT_NE(use, uses.end());
    const auto* outcome = std::get_if<nex::names::Resolved>(&use->outcome);
    ASSERT_NE(outcome, nullptr);
    EXPECT_EQ(nex::names::symbol(context.result, outcome->symbol).index, 0U);
}

TEST(NamesBodies, KnownTypesThatNoWalkFindsAreSet) {
    const Checked checked = check_one("struct S {\n"
                                      "    fn m() {\n"
                                      "    }\n"
                                      "}\n");
    const detail::Context context = through_bodies(checked);
    ASSERT_EQ(context.symbol_types.size(), context.result.symbols.size());
    const auto type_name = [&context](SymbolKind kind, std::string_view name) -> std::string {
        for (std::size_t index = 0; index < context.result.symbols.size(); ++index) {
            const Symbol& symbol = context.result.symbols[index];
            const std::optional<detail::KnownType>& known = context.symbol_types[index];
            if (symbol.kind == kind && symbol.name == name && known) {
                return nex::names::symbol(context.result, known->type).name;
            }
        }
        return {};
    };
    EXPECT_EQ(type_name(SymbolKind::self_value, "self"), "S");
    EXPECT_EQ(type_name(SymbolKind::test_context, "expect"), "expect");
    EXPECT_EQ(type_name(SymbolKind::field, "len"), "usize");
}

// ----- One NX0301 for each missing name -----

TEST(NamesBodies, RepeatedUnresolvedNameIsReportedOnceAtItsFirstMention) {
    const Checked checked = check_one("fn f() {\n    x()\n}\nfn g() {\n    x()\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 2)});
    for (std::size_t occurrence = 0; occurrence < 2; ++occurrence) {
        EXPECT_EQ(use_of(checked, "main", "x", occurrence).outcome,
                  nex::names::Outcome{nex::names::Failed{}})
            << occurrence;
    }
}

TEST(NamesBodies, RepeatedUnresolvedTypeInTwoSignaturesIsReportedOnce) {
    const Checked checked = check_one("fn f(a: Nope) { }\nfn g(b: Nope) { }\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
    EXPECT_EQ(use_of(checked, "main", "Nope", 1).outcome,
              nex::names::Outcome{nex::names::Failed{}});
}

TEST(NamesBodies, ExpressionAndTypePositionsShareOneMissingName) {
    const Checked checked = check_one("fn f() {\n    let a: Nope = 1\n    Nope()\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 2)});
}

TEST(NamesBodies, SameMemberMissingFromTwoTypesIsReportedForEach) {
    const Checked checked = check_one("struct A {\n    p: u8,\n}\n"
                                      "struct B {\n    p: u8,\n}\n"
                                      "fn f(a: A, b: B) {\n"
                                      "    print(a.x)\n"
                                      "    print(b.x)\n"
                                      "    print(a.x)\n"
                                      "    A.x()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 8), unresolved("main", 9)}));
}

TEST(NamesBodies, RepeatedMemberOfAModuleIsReportedOnce) {
    const Checked checked = check({{.path = "a", .text = "pub fn f() { }\n"},
                                   {.path = "main",
                                    .text = "import a\n"
                                            "import a.{nothing}\n"
                                            "fn g() {\n"
                                            "    a.nothing()\n"
                                            "    let v: a.nothing = 1\n"
                                            "    a.other()\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 2), unresolved("main", 6)}));
}

TEST(NamesBodies, TwoModulesThatMissOneNameGetOneEach) {
    const Checked checked = check({{.path = "a", .text = "fn f() {\n    x()\n    x()\n}\n"},
                                   {.path = "b", .text = "fn g() {\n    x()\n    x()\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("a", 2), unresolved("b", 2)}));
}

// The dropped mention in the signature still stops the check before the bodies.
TEST(NamesBodies, ConstAnnotationBeforeASignatureMentionStillRejectsTheSignature) {
    const Checked checked = check_one("const c: Nope = 1\nfn f(a: Nope) {\n    missing()\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

TEST(NamesBodies, RepeatedAttributeSelfAndModulePathAreReportedOnce) {
    const Checked attributes = check_one("@nope\nfn f() { }\n@nope\nfn g() { }\n");
    EXPECT_EQ(reported(attributes), Diagnostics{unresolved("main", 1)});

    const Checked self = check_one("fn f() {\n    self.a()\n}\nfn g() {\n    self.b()\n}\n");
    EXPECT_EQ(reported(self), Diagnostics{unresolved("main", 2)});

    const Checked paths = check_one("import none.{a}\nimport none.{b}\n");
    EXPECT_EQ(reported(paths), Diagnostics{unresolved("main", 1)});
}

// An attribute is not looked up where a bare name is, so the two are two mistakes.
TEST(NamesBodies, AttributeAndBareNameOfOneSpellingAreTwoMissingNames) {
    const Checked checked = check_one("@nope\nfn f() {\n    nope()\n}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1), unresolved("main", 3)}));
}

TEST(NamesBodies, TheLimitCountsAfterRepeatsAreDropped) {
    const std::string text{"fn f() {\n    x()\n    x()\n    x()\n    y()\n}\n"};
    const Checked both = check({{.path = "main", .text = text}}, false, 2);
    EXPECT_EQ(reported(both), (Diagnostics{unresolved("main", 2), unresolved("main", 5)}));

    const Checked one = check({{.path = "main", .text = text}}, false, 1);
    ASSERT_EQ(one.resolution.diagnostics.size(), 2U);
    EXPECT_EQ(one.resolution.diagnostics.back().message, "1 further error was not reported");
    EXPECT_EQ(reported(one).back().line, 5U);
}

// ----- Messages -----

namespace {

// The message of the only diagnostic.
[[nodiscard]] std::string only_message(const Checked& checked) {
    if (checked.resolution.diagnostics.size() != 1) {
        ADD_FAILURE() << "expected one diagnostic";
        return {};
    }
    return checked.resolution.diagnostics.front().message;
}

}  // namespace

TEST(NamesMessages, ATypeThatIsNotDeclaredSaysSo) {
    EXPECT_EQ(only_message(check_one("fn f(a: Nope) { }\n")), "`Nope` is not declared");
    EXPECT_EQ(only_message(check_one("fn f(a: u8) {\n    match a {\n"
                                     "        Nope.one => 1,\n        _ => 2,\n    }\n}\n")),
              "`Nope` is not declared");
    EXPECT_EQ(only_message(check_one("fn g() { }\nfn f(a: g) { }\n")), "`g` is not a type");
    EXPECT_EQ(only_message(check_one("fn g() { }\nfn f(a: u8) {\n    match a {\n"
                                     "        g.one => 1,\n        _ => 2,\n    }\n}\n")),
              "`g` is not a type");
}

// A visible value is declared, so in a type position it is a name of the wrong kind.
TEST(NamesMessages, AValueUsedAsATypeSaysItIsNotAType) {
    struct Use {
        std::string_view text;
        std::uint64_t line{};
    };

    constexpr std::array kUses{
        Use{.text = "fn f() {\n    let n = 1\n    let x: n = 2\n}\n", .line = 3},
        Use{.text = "fn f(n: u8) {\n    let x: n = 2\n}\n", .line = 2},
        Use{.text = "struct S {\n    n: u8,\n    fn f() {\n        let x: n = 2\n    }\n}\n",
            .line = 4},
        Use{.text =
                "fn f(n: u8) {\n    match n {\n        n.one => 1,\n        _ => 2,\n    }\n}\n",
            .line = 3},
        Use{.text = "fn f(n: u8) {\n    let x = n { }\n}\n", .line = 2},
        Use{.text = "fn f(n: u8) {\n    let x: View<n> = 2\n}\n", .line = 2},
        Use{.text = "fn f(n: u8) {\n    let x: n.other = 2\n}\n", .line = 2},
    };
    for (const auto& [text, line] : kUses) {
        const Checked checked = check_one(std::string{text});
        EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", line)}) << text;
        EXPECT_EQ(only_message(checked), "`n` is not a type") << text;
    }
}

// A local of another function or of a closed block is not visible, nor is a name in its own
// annotation, a field in a static fn or a parameter in a signature.
TEST(NamesMessages, AValueThatIsNotVisibleIsNotDeclared) {
    constexpr std::array<std::string_view, 5> kTexts{
        "fn g() {\n    let n = 1\n}\nfn f() {\n    let x: n = 2\n}\n",
        "fn f() {\n    {\n        let n = 1\n    }\n    let x: n = 2\n}\n",
        "fn f() {\n    let n: n = 1\n}\n",
        "struct S {\n    n: u8,\n    static fn f() {\n        let x: n = 2\n    }\n}\n",
        "fn f(n: u8, x: n) { }\n",
    };
    for (const std::string_view text : kTexts) {
        EXPECT_EQ(only_message(check_one(std::string{text})), "`n` is not declared") << text;
    }
}

// A name of the wrong kind is reported at each use and is no missing name.
TEST(NamesMessages, AValueUsedAsATypeDoesNotHideAMissingName) {
    const Checked checked = check_one("fn f(n: u8) {\n    let a: n = 1\n    let b: n = 2\n}\n"
                                      "fn g() {\n    n()\n}\n");
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 2), unresolved("main", 3), unresolved("main", 6)}));
}

TEST(NamesMessages, ASecondMemberNamesItsType) {
    EXPECT_EQ(only_message(check_one("struct S {\n    a: u8,\n    a: u8,\n}\n")),
              "`a` is already a member of `S`");
    EXPECT_EQ(only_message(check_one("enum E {\n    a,\n    a,\n}\n")),
              "`a` is already a member of `E`");
    EXPECT_EQ(only_message(check_one("interface I {\n    fn f()\n    fn f()\n}\n")),
              "`f` is already a member of `I`");
    EXPECT_EQ(only_message(check_one("interface I {\n    fn len() -> usize\n}\n"
                                     "impl I for str {\n    fn len() -> usize {\n"
                                     "        return 1\n    }\n}\n")),
              "`len` is already a member of `str`");
    EXPECT_EQ(only_message(check_one("fn f(a: u8, a: u8) { }\n")),
              "`a` is already declared in this scope");
}
