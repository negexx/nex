// Declaration collection (slice 4 spec, Declarations and scopes): the module and member namespaces,
// NX0303, the symbols that stage 3 makes, and the order and limit of the diagnostics.
#include "frontend/syntax.hpp"
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace detail = nex::names::detail;

using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;
using nex::names::ModuleId;
using nex::names::Symbol;
using nex::names::SymbolId;
using nex::names::SymbolKind;
using Diagnostics = std::vector<Reported>;

[[nodiscard]] Reported duplicate(std::string module, std::uint64_t line) {
    return Reported{.code = nex::names::kDuplicateDeclaration.text(),
                    .module = std::move(module),
                    .line = line};
}

// The context of the package after stage 3 alone.
[[nodiscard]] detail::Context collected(const Checked& checked) {
    detail::Context context = detail::make_context(checked.map, checked.package);
    detail::collect_declarations(context);
    return context;
}

[[nodiscard]] const Symbol& symbol_of(const detail::Context& context, std::optional<SymbolId> id) {
    if (!id) {
        ADD_FAILURE() << "no symbol";
        return context.result.symbols.front();
    }
    return nex::names::symbol(context.result, *id);
}

// The related location of the first diagnostic, as a line, with its message.
[[nodiscard]] std::pair<std::uint64_t, std::string> first_related(const Checked& checked) {
    if (checked.resolution.diagnostics.empty() ||
        checked.resolution.diagnostics.front().related.size() != 1) {
        ADD_FAILURE() << "expected a diagnostic with one related location";
        return {};
    }
    const nex::RelatedLocation& related = checked.resolution.diagnostics.front().related.front();
    const auto at = checked.map.locate(related.span.file, related.span.begin);
    return {at.value_or(nex::LineColumn{}).line, related.message};
}

// The number of diagnostics that stage 3 finds in the text, and whether one of them rejects a
// signature.
[[nodiscard]] std::pair<std::size_t, bool> found_by_stage_three(std::string text) {
    const Checked checked = check_one(std::move(text));
    const detail::Context context = collected(checked);
    return {context.reports.size(), detail::has_signature_error(context)};
}

// One symbol as a line: kind, "pub" and "static" when set, the name of its parent, its site.
[[nodiscard]] std::string describe(const detail::Context& context, std::optional<SymbolId> id) {
    constexpr std::array<std::string_view, 19> kKinds{
        "module",   "function", "method",     "struct",    "enum",        "interface", "type_alias",
        "constant", "field",    "case",       "generic",   "param",       "local",     "self",
        "import",   "builtin",  "constraint", "attribute", "test_context"};
    constexpr std::array<std::string_view, 12> kSites{
        "none",   "DeclId", "FnId",  "StructId", "EnumId", "InterfaceId",
        "ImplId", "Member", "SigId", "StmtId",   "ExprId", "PatternId"};
    const Symbol& symbol = symbol_of(context, id);
    std::string line{kKinds.at(std::to_underlying(symbol.kind))};
    if (symbol.is_pub) {
        line += " pub";
    }
    if (symbol.is_static) {
        line += " static";
    }
    if (symbol.parent) {
        line += std::format(" of {}", nex::names::symbol(context.result, *symbol.parent).name);
    }
    return std::format("{} at {}", line, kSites.at(symbol.site.index()));
}

}  // namespace

TEST(NamesCollect, SecondFunctionOfOneNameIsNx0303) {
    const Checked checked = check_one("fn parse(input: View<u8>) -> u8 {\n"
                                      "    return input[0]\n"
                                      "}\n"
                                      "\n"
                                      "fn parse(input: View<u8>, i: usize) -> u8 {\n"
                                      "    return input[i]\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 5)}));
    EXPECT_EQ(first_related(checked),
              (std::pair<std::uint64_t, std::string>{1U, "first declared here"}));
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(checked.resolution.diagnostics.front().severity, nex::Severity::error);
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              "`parse` is already declared in this scope");
}

TEST(NamesCollect, ImportAndDeclarationShareTheModuleNamespace) {
    const Checked checked =
        check({{.path = "records", .text = "pub fn version() -> u32 {\n    return 2\n}\n"},
               {.path = "main",
                .text = "import records.{version}\nfn version() -> u32 {\n    return 1\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 2)}));
}

TEST(NamesCollect, TwoImportsThatBindOneNameAreNx0303AtTheSecond) {
    const Checked checked =
        check({{.path = "main", .text = "import records.{version}\nimport other.{version}\n"},
               {.path = "other", .text = "pub fn version() -> u32 {\n    return 2\n}\n"},
               {.path = "records", .text = "pub fn version() -> u32 {\n    return 1\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 2)}));
}

TEST(NamesCollect, EveryKindOfDeclarationSharesTheNamespace) {
    for (const std::string_view text : {"struct X { }\nenum X { a }\n", "const X = 1\nfn X() { }\n",
                                        "type X = u8\ninterface X { }\n"}) {
        EXPECT_EQ(reported(check_one(std::string{text})), (Diagnostics{duplicate("main", 2)}))
            << text;
    }
}

TEST(NamesCollect, TestImplAndComptimeAssertBindNothing) {
    const Checked checked = check_one("test \"a\" { }\n"
                                      "test \"a\" { }\n"
                                      "comptime assert(true)\n"
                                      "comptime assert(true)\n"
                                      "interface Show {\n"
                                      "    fn show() -> u8\n"
                                      "}\n"
                                      "struct A { }\n"
                                      "impl Show for A { }\n"
                                      "impl Show for A { }\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
}

TEST(NamesCollect, FieldAndMethodShareTheMemberNamespace) {
    const Checked checked = check_one("struct S {\n"
                                      "    a: u8,\n"
                                      "    fn a() -> u8 {\n"
                                      "        return 1\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 3)}));
}

TEST(NamesCollect, RepeatedCaseAndRepeatedSignatureAreNx0303) {
    EXPECT_EQ(reported(check_one("enum E { x, x }\n")), (Diagnostics{duplicate("main", 1)}));
    EXPECT_EQ(reported(check_one("interface I {\n    fn f()\n    fn f()\n}\n")),
              (Diagnostics{duplicate("main", 3)}));
}

// Only a repeated field is at a place that rejects the signature (plan, D9).
TEST(NamesCollect, OnlyARepeatedFieldIsASignatureError) {
    using Found = std::pair<std::size_t, bool>;
    EXPECT_EQ(found_by_stage_three("struct S {\n    fn a() -> u8 {\n        return 1\n    }\n"
                                   "    a: u8,\n}\n"),
              (Found{1U, true}));
    EXPECT_EQ(found_by_stage_three("struct S {\n    a: u8,\n    fn a() -> u8 {\n"
                                   "        return 1\n    }\n}\n"),
              (Found{1U, false}));
    EXPECT_EQ(found_by_stage_three("enum E { x, x }\n"), (Found{1U, false}));
    EXPECT_EQ(found_by_stage_three("fn f() { }\nfn f() { }\n"), (Found{1U, false}));
}

TEST(NamesCollect, ScopeListsTheModuleNamespaceInSourceOrder) {
    const Checked checked =
        check({{.path = "main",
                .text = "import records\nstruct Header { }\nconst limit = 4\nfn Header() { }\n"},
               {.path = "records", .text = ""}});
    ASSERT_EQ(checked.resolution.modules.size(), 2U);
    EXPECT_EQ(checked.resolution.modules[0].path, "main");
    std::vector<std::string> names;
    for (const SymbolId id : checked.resolution.modules[0].scope) {
        names.push_back(nex::names::symbol(checked.resolution, id).name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"records", "Header", "limit"}));
}

TEST(NamesCollect, SymbolsSharingASiteAreFoundByKindAndIndex) {
    const Checked checked =
        check({{.path = "main", .text = "import records.{x, y}\nenum E { a, b }\n"},
               {.path = "records", .text = "pub fn x() { }\npub fn y() { }\n"}});
    const detail::Context context = collected(checked);
    const ModuleId main{.index = 0};
    const nex::SyntaxTree& tree = detail::tree(context, main);
    ASSERT_EQ(tree.items().size(), 2U);
    const nex::DeclId import_decl = tree.items()[0];
    const auto* enum_id = std::get_if<nex::EnumId>(&tree.decl(tree.items()[1]).data);
    ASSERT_NE(enum_id, nullptr);

    const auto name_of = [&](SymbolKind kind, nex::names::SymbolSite site, std::uint32_t index) {
        return symbol_of(context, detail::declared_symbol(context, main, kind, site, index)).name;
    };
    EXPECT_EQ((std::vector<std::string>{name_of(SymbolKind::enum_type, *enum_id, 0),
                                        name_of(SymbolKind::enum_case, *enum_id, 0),
                                        name_of(SymbolKind::enum_case, *enum_id, 1),
                                        name_of(SymbolKind::import_binding, import_decl, 0),
                                        name_of(SymbolKind::import_binding, import_decl, 1)}),
              (std::vector<std::string>{"E", "a", "b", "x", "y"}));
    EXPECT_FALSE(detail::declared_symbol(context, main, SymbolKind::enum_case, *enum_id, 2));
}

// The symbol table of the plan: parent, site, visibility and the static flag.
TEST(NamesCollect, SymbolsCarryTheirParentVisibilityAndForm) {
    const Checked checked = check({{.path = "main",
                                    .text = "pub import other as o\n"
                                            "import deep.other\n"
                                            "pub struct S {\n"
                                            "    pub a: u8,\n"
                                            "    b: u8,\n"
                                            "    pub static fn make() -> u8 {\n"
                                            "        return 1\n"
                                            "    }\n"
                                            "    fn get() -> u8 {\n"
                                            "        return 2\n"
                                            "    }\n"
                                            "}\n"
                                            "pub enum E { x }\n"
                                            "interface I {\n"
                                            "    static fn f()\n"
                                            "}\n"},
                                   {.path = "other", .text = ""},
                                   {.path = "deep.other", .text = ""}});
    EXPECT_EQ(reported(checked), (Diagnostics{}));
    const detail::Context context = collected(checked);
    const ModuleId main = detail::find_module(context, "main").value_or(ModuleId{});
    const auto item = [&](std::string_view name) {
        return describe(context, detail::module_binding(context, main, name));
    };
    const auto member = [&](std::string_view type, std::string_view name) {
        const SymbolId of = detail::module_binding(context, main, type).value_or(SymbolId{});
        return describe(context, detail::member_of(context, of, name));
    };

    EXPECT_EQ((std::vector<std::string>{item("o"), item("other"), item("S"), item("E"), item("I")}),
              (std::vector<std::string>{"import pub at DeclId", "import at DeclId",
                                        "struct pub at StructId", "enum pub at EnumId",
                                        "interface at InterfaceId"}));
    EXPECT_EQ((std::vector<std::string>{member("S", "a"), member("S", "b"), member("S", "make"),
                                        member("S", "get"), member("E", "x"), member("I", "f")}),
              (std::vector<std::string>{"field pub of S at Member", "field of S at Member",
                                        "method pub static of S at Member", "method of S at Member",
                                        "case pub of E at EnumId", "method static of I at SigId"}));
}

// Every symbol that the source declares has its module and the span of its name, and an import
// has no target before stage 4.
TEST(NamesCollect, DeclaredSymbolsNameTheirModuleAndSpan) {
    const Checked checked = check({{.path = "main", .text = "import other\nstruct S { a: u8 }\n"},
                                   {.path = "other", .text = ""}});
    const detail::Context context = collected(checked);
    const ModuleId main{.index = 0};
    const SymbolId type = detail::module_binding(context, main, "S").value_or(SymbolId{});
    const Symbol& field = symbol_of(context, detail::member_of(context, type, "a"));
    EXPECT_EQ(field.module, main);
    EXPECT_EQ(
        field.name_span.transform([&](nex::Span span) { return detail::spelling(context, span); }),
        "a");
    EXPECT_FALSE(symbol_of(context, detail::module_binding(context, main, "other")).target);
}

TEST(NamesCollect, AMemberClashKeepsTheFirstUntilItIsReplaced) {
    const Checked checked = check_one("struct S {\n    a: u8,\n    b: u8,\n}\n");
    detail::Context context = collected(checked);
    const SymbolId type = detail::module_binding(context, ModuleId{}, "S").value_or(SymbolId{});
    const SymbolId field_a = detail::member_of(context, type, "a").value_or(SymbolId{});
    const SymbolId field_b = detail::member_of(context, type, "b").value_or(SymbolId{});

    Symbol again = nex::names::symbol(context.result, field_b);
    again.name = "a";
    const SymbolId later = detail::add_symbol(context, again);
    EXPECT_EQ(detail::add_member(context, type, later), field_a);
    EXPECT_EQ(detail::member_of(context, type, "a"), field_a);
    detail::replace_member(context, type, later);
    EXPECT_EQ(detail::member_of(context, type, "a"), later);

    const SymbolId built_in = detail::builtin(context, "u8").value_or(SymbolId{});
    EXPECT_TRUE(detail::earlier(context, field_a, field_b));
    EXPECT_FALSE(detail::earlier(context, field_b, field_a));
    EXPECT_FALSE(detail::earlier(context, field_a, field_a));
    EXPECT_TRUE(detail::earlier(context, built_in, field_a));
    EXPECT_FALSE(detail::earlier(context, field_a, built_in));
}

TEST(NamesCollect, FinishSortsUsesAndDeferredLookupsByName) {
    const Checked checked =
        check({{.path = "a", .text = "const x = y\n"}, {.path = "b", .text = "const z = w\n"}});
    detail::Context context = detail::make_context(checked.map, checked.package);
    const ModuleId a{.index = 0};
    const ModuleId b{.index = 1};
    const auto span_at = [&](ModuleId module, std::uint32_t begin) {
        return detail::span_in(context, module, {.begin = begin, .end = begin + 1});
    };

    detail::defer(context, b, nex::names::UseKind::path, nex::ExprId{}, span_at(b, 10),
                  nex::names::DeferReason::wrong_kind);
    detail::defer(context, a, nex::names::UseKind::member, nex::ExprId{}, span_at(a, 10),
                  nex::names::DeferReason::unknown_receiver);
    detail::record_use(context, a, nex::names::UseKind::path, span_at(a, 6), nex::names::Failed{});
    detail::finish(context, 0);

    const auto uses =
        context.result.modules[0].uses |
        std::views::transform([](const nex::names::NameUse& use) { return use.name.begin; }) |
        std::ranges::to<std::vector>();
    EXPECT_EQ(uses, (std::vector<std::uint32_t>{6, 10}));
    EXPECT_EQ(nex::names::use_at(context.result.modules[0], 10)
                  .transform([](const nex::names::NameUse& use) { return use.kind; }),
              nex::names::UseKind::member);
    EXPECT_FALSE(nex::names::use_at(context.result.modules[0], 7));

    std::vector<std::string> deferred;
    deferred.reserve(context.result.deferred.size());
    for (const nex::names::DeferredLookup& lookup : context.result.deferred) {
        deferred.push_back(std::format("{} {} {}", lookup.module.index, lookup.member,
                                       std::to_underlying(lookup.reason)));
    }
    EXPECT_EQ(deferred, (std::vector<std::string>{"0 y 0", "1 w 4"}));
}

TEST(NamesCollect, DiagnosticsAreOrderedByModulePathThenOffset) {
    const Checked checked = check({{.path = "b", .text = "fn x() { }\nfn x() { }\n"},
                                   {.path = "a", .text = "fn x() { }\nfn x() { }\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("a", 2), duplicate("b", 2)}));
}

TEST(NamesCollect, PackageLimitKeepsTheFirstAndEndsWithOneNote) {
    const std::vector<names_fixture::Module> modules{
        {.path = "b", .text = "fn x() { }\nfn x() { }\n"},
        {.path = "a", .text = "fn x() { }\nfn x() { }\n"}};

    const Checked limited = check(modules, false, 1);
    EXPECT_EQ(reported(limited),
              (Diagnostics{duplicate("a", 2), {.code = "NX0105", .module = "b", .line = 2}}));
    ASSERT_EQ(limited.resolution.diagnostics.size(), 2U);
    EXPECT_EQ(limited.resolution.diagnostics.back().severity, nex::Severity::note);
    EXPECT_EQ(limited.resolution.diagnostics.back().message, "1 further error was not reported");

    EXPECT_EQ(reported(check(modules, false, 0)),
              (Diagnostics{duplicate("a", 2), duplicate("b", 2)}));
}

TEST(NamesCollect, TheNoteCountsEveryErrorThatWasLeftOut) {
    const Checked checked = check({{.path = "main", .text = "enum E { x, x, x, x }\n"}}, false, 1);
    ASSERT_EQ(checked.resolution.diagnostics.size(), 2U);
    EXPECT_EQ(checked.resolution.diagnostics.back().message, "2 further errors were not reported");
}

namespace {

// Module "a" holds one body mistake before a repeated name; module "b" holds the repeated name
// before its body mistake. The stages find the repeated names (stage 3) before the missing ones
// (stage 7), so the order in which they were found is not the order of the source.
[[nodiscard]] std::vector<names_fixture::Module> two_modules_found_out_of_order() {
    return {{.path = "b", .text = "fn h() { }\nfn h() { }\nfn f() {\n    nope()\n}\n"},
            {.path = "a", .text = "fn f() {\n    nope()\n}\nfn g() { }\nfn g() { }\n"}};
}

[[nodiscard]] Reported unresolved(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

// The diagnostics of a limit, and the message of the note at their end.
void expect_limited(const std::vector<names_fixture::Module>& modules, std::size_t limit,
                    const Diagnostics& expected, std::string_view note) {
    SCOPED_TRACE(limit);
    const Checked checked = check(modules, false, limit);
    EXPECT_EQ(reported(checked), expected);
    ASSERT_FALSE(checked.resolution.diagnostics.empty());
    EXPECT_EQ(checked.resolution.diagnostics.back().message, note);
}

}  // namespace

TEST(NamesCollect, StageDiscoveryOrderIsNotTheDiagnosticOrder) {
    const std::string text{"fn f() {\n    nope()\n}\nfn g() { }\nfn g() { }\n"};
    // Stage 3 alone finds the repeated g, which is on line 5, after the missing name on line 2.
    EXPECT_EQ(found_by_stage_three(text), (std::pair<std::size_t, bool>{1U, false}));
    EXPECT_EQ(reported(check_one(text)),
              (Diagnostics{unresolved("main", 2), duplicate("main", 5)}));
}

TEST(NamesCollect, DiagnosticsOfSeveralModulesFollowModulePathThenSourceOrder) {
    const Checked checked = check(two_modules_found_out_of_order());
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("a", 2), duplicate("a", 5),
                                              duplicate("b", 2), unresolved("b", 4)}));
}

TEST(NamesCollect, TheLimitKeepsTheFirstInSourceOrderNotTheFirstFound) {
    const std::vector<names_fixture::Module> modules = two_modules_found_out_of_order();
    const auto note = [](std::string module, std::uint64_t line) {
        return Reported{.code = "NX0105", .module = std::move(module), .line = line};
    };

    expect_limited(modules, 1, {unresolved("a", 2), note("a", 5)},
                   "3 further errors were not reported");
    expect_limited(modules, 2, {unresolved("a", 2), duplicate("a", 5), note("b", 2)},
                   "2 further errors were not reported");
    expect_limited(modules, 3,
                   {unresolved("a", 2), duplicate("a", 5), duplicate("b", 2), note("b", 4)},
                   "1 further error was not reported");

    EXPECT_EQ(reported(check(modules, false, 0)), reported(check(modules)));
}

// ----- The members of a duplicate type are not collected -----

namespace {

// The count of symbols of that kind with that name.
[[nodiscard]] std::size_t symbols_named(const Checked& checked, std::string_view name) {
    return static_cast<std::size_t>(
        std::ranges::count(checked.resolution.symbols, name, &nex::names::Symbol::name));
}

}  // namespace

TEST(NamesCollect, TheMembersOfADuplicateTypeAreNotCollected) {
    const Checked structs = check_one("struct S {}\n"
                                      "struct S {\n"
                                      "    x: u8\n"
                                      "    x: u8\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    bad()\n"
                                      "}\n");
    EXPECT_EQ(reported(structs), (Diagnostics{duplicate("main", 2), unresolved("main", 7)}));
    EXPECT_FALSE(structs.resolution.signatures_rejected);
    EXPECT_EQ(symbols_named(structs, "x"), 0U);

    const Checked enums = check_one("enum E {\n"
                                    "    a,\n"
                                    "}\n"
                                    "enum E {\n"
                                    "    x,\n"
                                    "    x,\n"
                                    "}\n"
                                    "fn f() {\n"
                                    "    bad()\n"
                                    "}\n");
    EXPECT_EQ(reported(enums), (Diagnostics{duplicate("main", 4), unresolved("main", 9)}));
    EXPECT_EQ(symbols_named(enums, "x"), 0U);

    const Checked interfaces = check_one("interface I {\n"
                                         "}\n"
                                         "interface I {\n"
                                         "    fn x()\n"
                                         "    fn x()\n"
                                         "}\n"
                                         "fn f() {\n"
                                         "    bad()\n"
                                         "}\n");
    EXPECT_EQ(reported(interfaces), (Diagnostics{duplicate("main", 3), unresolved("main", 8)}));
    EXPECT_EQ(symbols_named(interfaces, "x"), 0U);
}

// The members of the retained type are checked as before: a repeated field rejects the signatures,
// and the first holders and the dependency edges do not change.
TEST(NamesCollect, TheRetainedTypeAndTheEdgesOfADuplicateAreUnchanged) {
    const Checked retained = check_one("struct S {\n"
                                       "    x: u8\n"
                                       "    x: u8\n"
                                       "}\n"
                                       "struct S {}\n"
                                       "fn f() {\n"
                                       "    bad()\n"
                                       "}\n");
    EXPECT_EQ(reported(retained), (Diagnostics{duplicate("main", 3), duplicate("main", 5)}));
    EXPECT_TRUE(retained.resolution.signatures_rejected);

    const Checked imports = check({{.path = "a",
                                    .text = "import b.{x}\n"
                                            "import b.{x}\n"},
                                   {.path = "b",
                                    .text = "import a\n"
                                            "pub const x = 1\n"}});
    EXPECT_EQ(imports.resolution.edges.size(), 3U);
}

// A module's names are looked up after the symbols have moved many times as they grew, so every one
// is still found: names that a string holds in itself, and names that it allocates.
TEST(NamesCollect, EveryModuleNameIsFoundAfterTheSymbolsHaveMoved) {
    constexpr std::size_t kPairs = 500;
    constexpr std::string_view kLong{"a_name_too_long_to_be_held_in_the_string_itself_"};
    std::string text;
    std::vector<std::string> names;
    for (std::size_t index = 0; index < kPairs; ++index) {
        names.push_back(std::format("s{}", index));
        names.push_back(std::format("{}{}", kLong, index));
    }
    for (const std::string& name : names) {
        text += std::format("const {}: u8 = 1\n", name);
    }
    text += std::format("const s0: u8 = 2\nconst {}0: u8 = 2\n", kLong);
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", (2 * kPairs) + 1),
                                              duplicate("main", (2 * kPairs) + 2)}));

    const detail::Context context = collected(checked);
    const nex::names::ModuleId module{.index = 0};
    for (const std::string& name : names) {
        EXPECT_EQ(symbol_of(context, detail::module_binding(context, module, name)).name, name);
    }
}
