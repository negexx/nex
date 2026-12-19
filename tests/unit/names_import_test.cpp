// Imports and re-exports (slice 4 spec, Imports and Visibility): the module of a path, the items of
// a list, the chains of pub imports, the dependency edges and the import cycles.
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/imports.hpp"
#include "names/lookup.hpp"
#include "names/name_codes.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <optional>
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
using names_fixture::resolved;
using names_fixture::use_of;
using nex::names::ModuleId;
using nex::names::Symbol;
using nex::names::SymbolId;
using nex::names::UseKind;
using Diagnostics = std::vector<Reported>;
using Strings = std::vector<std::string>;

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

[[nodiscard]] Reported cycle(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kImportCycle.text(), .module = std::move(module), .line = line};
}

[[nodiscard]] Reported ambiguous(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kAmbiguousRoot.text(), .module = std::move(module), .line = line};
}

// The path of the module that declares a symbol, or "-" for a built-in and std.fs.
[[nodiscard]] std::string home_of(const Checked& checked, const Symbol& named) {
    return named.module ? checked.resolution.modules[named.module->index].path : std::string{"-"};
}

// A symbol as "<kind> <name> in <module>".
[[nodiscard]] std::string describe(const Checked& checked, const Symbol& named) {
    constexpr std::array<std::string_view, 19> kKinds{
        "module",   "function", "method",     "struct",    "enum",        "interface", "type_alias",
        "constant", "field",    "case",       "generic",   "param",       "local",     "self",
        "import",   "builtin",  "constraint", "attribute", "test_context"};
    return std::format("{} {} in {}", kKinds.at(std::to_underlying(named.kind)), named.name,
                       home_of(checked, named));
}

// The names that the module's namespace holds, in source order.
[[nodiscard]] Strings scope_of(const Checked& checked, std::string_view module) {
    Strings names;
    for (const nex::names::ModuleResolution& resolution : checked.resolution.modules) {
        if (resolution.path == module) {
            for (const SymbolId id : resolution.scope) {
                names.push_back(nex::names::symbol(checked.resolution, id).name);
            }
        }
    }
    return names;
}

// What the binding of that name in that module stands for: its target, "poisoned" when it has none,
// and "unbound" when the module's namespace has no such name.
[[nodiscard]] std::string target_of(const Checked& checked, std::string_view module,
                                    std::string_view name) {
    for (const nex::names::ModuleResolution& resolution : checked.resolution.modules) {
        if (resolution.path != module) {
            continue;
        }
        for (const SymbolId id : resolution.scope) {
            const Symbol& binding = nex::names::symbol(checked.resolution, id);
            if (binding.name != name) {
                continue;
            }
            return binding.target
                       ? describe(checked, nex::names::symbol(checked.resolution, *binding.target))
                       : std::string{"poisoned"};
        }
    }
    return "unbound";
}

// The dependency edges as "<from> -> <to>".
[[nodiscard]] Strings edges_of(const Checked& checked) {
    Strings edges;
    for (const nex::names::DependencyEdge& edge : checked.resolution.edges) {
        edges.push_back(std::format("{} -> {}", checked.resolution.modules[edge.from.index].path,
                                    nex::names::symbol(checked.resolution, edge.to).name));
    }
    return edges;
}

// A span as "<module>:<line>:<column>+<length>".
[[nodiscard]] std::string place(const Checked& checked, nex::Span span) {
    const auto found = std::ranges::find(
        checked.package.modules, span.file,
        [](const nex::names::ParsedModule& parsed) { return parsed.tree.file(); });
    const std::string module = found != checked.package.modules.end() ? found->path : "?";
    const nex::LineColumn at =
        checked.map.locate(span.file, span.begin).value_or(nex::LineColumn{});
    return std::format("{}:{}:{}+{}", module, at.line, at.column, span.end - span.begin);
}

// The first diagnostic as "<primary>: <message>", then each related location the same way.
[[nodiscard]] Strings explained(const Checked& checked) {
    Strings lines;
    if (checked.resolution.diagnostics.empty()) {
        return lines;
    }
    const nex::Diagnostic& diagnostic = checked.resolution.diagnostics.front();
    if (const auto* span = std::get_if<nex::Span>(&diagnostic.primary)) {
        lines.push_back(std::format("{}: {}", place(checked, *span), diagnostic.message));
    }
    for (const nex::RelatedLocation& related : diagnostic.related) {
        lines.push_back(std::format("{}: {}", place(checked, related.span), related.message));
    }
    return lines;
}

// A module_member result as "<access>, <binding>, <target>".
[[nodiscard]] std::string member_text(const Checked& checked, const detail::Context& context,
                                      const detail::ModuleMember& member) {
    constexpr std::array<std::string_view, 3> kAccess{"found", "private", "absent"};
    const auto text = [&](std::optional<SymbolId> id) {
        return id ? describe(checked, nex::names::symbol(context.result, *id)) : std::string{"-"};
    };
    return std::format("{}, {}, {}", kAccess.at(std::to_underlying(member.access)),
                       text(member.binding), text(member.target));
}

constexpr std::string_view kEmptyFunction = "pub fn x() { }\n";

}  // namespace

TEST(NamesImports, PlainImportBindsTheLastSegment) {
    const Checked checked = check(
        {{.path = "main", .text = "import network.http\n"}, {.path = "network.http", .text = ""}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(scope_of(checked, "main"), (Strings{"http"}));
    EXPECT_EQ(target_of(checked, "main", "http"), "module network.http in network.http");
}

TEST(NamesImports, AliasedImportBindsTheAlias) {
    const Checked checked = check({{.path = "main", .text = "import network.http as web\n"},
                                   {.path = "network.http", .text = ""}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(scope_of(checked, "main"), (Strings{"web"}));
    EXPECT_EQ(target_of(checked, "main", "web"), "module network.http in network.http");
    // The use is at the last segment of the path, not at the alias.
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "http")).name, "network.http");
}

TEST(NamesImports, ListImportBindsTheItemsNotTheModule) {
    const Checked checked =
        check({{.path = "main", .text = "import records.{payload, DecodeError as Error}\n"},
               {.path = "records",
                .text = "pub enum DecodeError { truncated }\npub fn payload() { }\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(scope_of(checked, "main"), (Strings{"payload", "Error"}));
    EXPECT_EQ(target_of(checked, "main", "payload"), "function payload in records");
    EXPECT_EQ(target_of(checked, "main", "Error"), "enum DecodeError in records");
    EXPECT_EQ(describe(checked, resolved(checked, use_of(checked, "main", "DecodeError"))),
              "enum DecodeError in records");
    EXPECT_EQ(use_of(checked, "main", "DecodeError").kind, UseKind::import_item);
}

TEST(NamesImports, PathThatNamesNoModuleIsNx0301) {
    const Checked absent = check_one("import nothing\n");
    EXPECT_EQ(reported(absent), (Diagnostics{unresolved("main", 1)}));
    EXPECT_EQ(explained(absent), (Strings{"main:1:8+7: module `nothing` does not exist"}));
    EXPECT_EQ(target_of(absent, "main", "nothing"), "poisoned");
    EXPECT_EQ(use_of(absent, "main", "nothing").outcome, nex::names::Outcome{nex::names::Failed{}});

    // A directory with no file of its own is no module.
    const Checked directory =
        check({{.path = "main", .text = "import network\n"}, {.path = "network.http", .text = ""}});
    EXPECT_EQ(reported(directory), (Diagnostics{unresolved("main", 1)}));

    // The primary location runs from the first segment to the last.
    const Checked dotted = check_one("import network.ftp\n");
    EXPECT_EQ(explained(dotted), (Strings{"main:1:8+11: module `network.ftp` does not exist"}));
}

TEST(NamesImports, ItemsOfAFailedPathAreFailedAndSayNothing) {
    const Checked checked = check_one("import nothing.{a, b as c}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1)}));
    EXPECT_EQ(target_of(checked, "main", "a"), "poisoned");
    EXPECT_EQ(target_of(checked, "main", "c"), "poisoned");
    EXPECT_EQ(use_of(checked, "main", "b").outcome, nex::names::Outcome{nex::names::Failed{}});
}

TEST(NamesImports, MissingItemIsNx0301AtTheItem) {
    const Checked checked = check(
        {{.path = "main", .text = "import records.{nothing}\n"}, {.path = "records", .text = ""}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1)}));
    EXPECT_EQ(explained(checked), (Strings{"main:1:17+7: module `records` has no item `nothing`"}));
    EXPECT_EQ(target_of(checked, "main", "nothing"), "poisoned");
    EXPECT_EQ(use_of(checked, "main", "nothing").outcome,
              nex::names::Outcome{nex::names::Failed{}});
}

TEST(NamesImports, PrivateDeclarationIsNx0302) {
    const Checked checked =
        check({{.path = "main", .text = "import records.{helper}\n"},
               {.path = "records", .text = "fn helper() -> u32 {\n    return 1\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{private_item("main", 1)}));
    EXPECT_EQ(explained(checked), (Strings{"main:1:17+6: `helper` is private to module `records`",
                                           "records:1:4+6: declared here without pub"}));
    EXPECT_EQ(target_of(checked, "main", "helper"), "poisoned");
}

// The reference's example: api imports version without pub.
TEST(NamesImports, PrivateImportIsNx0302) {
    const Checked checked =
        check({{.path = "version", .text = "pub fn version() -> u32 {\n    return 1\n}\n"},
               {.path = "api", .text = "import version.{version}\n"},
               {.path = "main",
                .text = "import api.{version}\n\nfn main() {\n    print(version())\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{private_item("main", 1)}));
    EXPECT_EQ(explained(checked), (Strings{"main:1:13+7: `version` is private to module `api`",
                                           "api:1:17+7: declared here without pub"}));
}

TEST(NamesImports, PubImportReExportsAndChainsAreFollowed) {
    const Checked checked = check({{.path = "a", .text = "pub import b.{x}\n"},
                                   {.path = "b", .text = "pub import c.{x}\n"},
                                   {.path = "c", .text = std::string{kEmptyFunction}},
                                   {.path = "main", .text = "import a.{x}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(target_of(checked, "main", "x"), "function x in c");
    EXPECT_EQ(target_of(checked, "a", "x"), "function x in c");
    EXPECT_EQ(describe(checked, resolved(checked, use_of(checked, "main", "x"))),
              "function x in c");
}

TEST(NamesImports, PubImportOfAModuleReExportsTheModuleName) {
    const Checked checked = check({{.path = "api", .text = "pub import decoder\n"},
                                   {.path = "decoder", .text = ""},
                                   {.path = "main", .text = "import api.{decoder}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(target_of(checked, "main", "decoder"), "module decoder in decoder");
}

TEST(NamesImports, APoisonedReExportIsSilentWhereItIsImported) {
    const Checked checked = check({{.path = "a", .text = "pub import nothing.{x}\n"},
                                   {.path = "main", .text = "import a.{x}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("a", 1)}));
    EXPECT_EQ(target_of(checked, "main", "x"), "poisoned");
    EXPECT_EQ(use_of(checked, "main", "x").outcome, nex::names::Outcome{nex::names::Failed{}});
}

TEST(NamesImports, StdFsIsTheOneStandardModule) {
    const Checked items = check_one("import std.fs.{File, IoError}\n");
    EXPECT_EQ(reported(items), Diagnostics{});
    EXPECT_EQ(target_of(items, "main", "File"), "builtin File in -");
    EXPECT_EQ(target_of(items, "main", "IoError"), "builtin IoError in -");
    EXPECT_EQ(edges_of(items), (Strings{"main -> std.fs"}));

    const Checked module = check_one("import std.fs\n");
    EXPECT_EQ(reported(module), Diagnostics{});
    EXPECT_EQ(target_of(module, "main", "fs"), "module std.fs in -");
}

TEST(NamesImports, EveryOtherStdPathAndItemIsNx0301) {
    for (const std::string_view text : {"import std\n", "import std.io\n",
                                        "import std.fs.{Missing}\n", "import std.fs.{str}\n"}) {
        EXPECT_EQ(reported(check_one(std::string{text})), (Diagnostics{unresolved("main", 1)}))
            << text;
    }
}

TEST(NamesImports, PackageModuleStdMakesStdImportsNx0305) {
    const Checked checked = check({{.path = "std", .text = "pub fn f() { }\n"},
                                   {.path = "main", .text = "import std.fs.{File}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{ambiguous("main", 1)}));
    const Strings lines = explained(checked);
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(lines.front().substr(0, 12), "main:1:1+20:");
    EXPECT_EQ(target_of(checked, "main", "File"), "poisoned");
    EXPECT_EQ(use_of(checked, "main", "File").outcome, nex::names::Outcome{nex::names::Failed{}});
    EXPECT_EQ(edges_of(checked), Strings{});

    // A module under std does the same, also for a path that names a module of the package.
    const Checked nested =
        check({{.path = "std.io", .text = ""}, {.path = "main", .text = "import std.io\n"}});
    EXPECT_EQ(reported(nested), (Diagnostics{ambiguous("main", 1)}));

    // A module whose name only starts with the same letters does not.
    const Checked other = check(
        {{.path = "stdio", .text = ""}, {.path = "main", .text = "import std.fs\nimport stdio\n"}});
    EXPECT_EQ(reported(other), Diagnostics{});
}

TEST(NamesImports, StandaloneFileImportsOnlyStd) {
    const Checked other = check({{.path = "t", .text = "import other\n"}}, true);
    EXPECT_EQ(reported(other), (Diagnostics{unresolved("t", 1)}));
    // Not even itself.
    const Checked itself = check({{.path = "t", .text = "import t\n"}}, true);
    EXPECT_EQ(reported(itself), (Diagnostics{unresolved("t", 1)}));
    EXPECT_EQ(edges_of(itself), Strings{});

    EXPECT_EQ(reported(check({{.path = "t", .text = "import std.fs.{File}\n"}}, true)),
              Diagnostics{});
    EXPECT_EQ(reported(check({{.path = "std", .text = "import std.fs\n"}}, true)), Diagnostics{});
}

TEST(NamesImports, EdgesListEveryImportOfAPackageModule) {
    const Checked checked =
        check({{.path = "main", .text = "import records.{nothing}\nimport records\n"},
               {.path = "records", .text = ""}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1)}));
    EXPECT_EQ(edges_of(checked), (Strings{"main -> records", "main -> records"}));
}

// Plan, D8: a duplicate binding is not resolved further, and its import keeps its edge.
TEST(NamesImports, DuplicateImportKeepsItsEdgeAndItsItemsAreNotLookedUp) {
    const Checked checked =
        check({{.path = "main", .text = "import records.{nothing}\nimport records.{nothing}\n"},
               {.path = "records", .text = ""}});
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1), duplicate("main", 2)}));
    EXPECT_EQ(edges_of(checked), (Strings{"main -> records", "main -> records"}));
    EXPECT_EQ(use_of(checked, "main", "nothing", 1).outcome,
              nex::names::Outcome{nex::names::Failed{}});
}

TEST(NamesImports, ImportUsesAreRecordedAtTheirNames) {
    const Checked checked = check(
        {{.path = "main", .text = "import network.http\n"}, {.path = "network.http", .text = ""}});
    const nex::names::NameUse use = use_of(checked, "main", "http");
    EXPECT_EQ(use.kind, UseKind::import_path);
    EXPECT_EQ(describe(checked, resolved(checked, use)), "module network.http in network.http");
    ASSERT_EQ(checked.resolution.modules.size(), 2U);
    EXPECT_EQ(checked.resolution.modules[0].uses.size(), 1U);
}

// The lookup that later stages use: what a module's namespace holds, as seen from another module.
TEST(NamesImports, ModuleMemberTellsFoundPrivateAndAbsentApart) {
    const Checked checked = check({{.path = "main", .text = ""},
                                   {.path = "other", .text = std::string{kEmptyFunction}},
                                   {.path = "records",
                                    .text = "pub fn open() { }\nfn hidden() { }\n"
                                            "pub import other.{x}\nimport other.{x as y}\n"}});
    detail::Context context = detail::make_context(checked.map, checked.package);
    detail::collect_declarations(context);
    detail::resolve_imports(context);
    const ModuleId main{.index = 0};
    const ModuleId records{.index = 2};
    const SymbolId module = context.result.modules[records.index].symbol;
    const SymbolId std_fs = detail::std_module(context, "std.fs").value_or(SymbolId{});

    // "<access>, <binding>, <target>".
    const auto member = [&](SymbolId of, std::string_view name, ModuleId from) {
        return member_text(checked, context, detail::module_member(context, of, name, from));
    };
    EXPECT_EQ((Strings{member(module, "open", main), member(module, "hidden", main),
                       member(module, "hidden", records), member(module, "x", main),
                       member(module, "y", main), member(module, "nothing", main),
                       member(std_fs, "File", main), member(std_fs, "str", main)}),
              (Strings{"found, function open in records, function open in records",
                       "private, function hidden in records, function hidden in records",
                       "found, function hidden in records, function hidden in records",
                       "found, import x in records, function x in other",
                       "private, import y in records, function x in other", "absent, -, -",
                       "found, builtin File in -, builtin File in -", "absent, -, -"}));

    const SymbolId text_type = detail::builtin(context, "str").value_or(SymbolId{});
    EXPECT_TRUE(detail::is_visible(context, text_type, main));
}

TEST(NamesCycles, TwoModulesAreReportedInTheOneThatSortsLast) {
    const Checked checked =
        check({{.path = "a", .text = "import b\n"}, {.path = "b", .text = "import a\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("b", 1)}));
    EXPECT_EQ(explained(checked), (Strings{"b:1:1+8: import cycle: `b` -> `a` -> `b`",
                                           "a:1:1+8: the cycle continues here"}));
}

TEST(NamesCycles, ThreeModulesAreReportedAtTheImportOfC) {
    const Checked checked = check({{.path = "a", .text = "import b\n"},
                                   {.path = "b", .text = "import c\n"},
                                   {.path = "c", .text = "import a\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("c", 1)}));
    EXPECT_EQ(explained(checked),
              (Strings{"c:1:1+8: import cycle: `c` -> `a` -> `b` -> `c`",
                       "a:1:1+8: the cycle continues here", "b:1:1+8: the cycle continues here"}));
}

TEST(NamesCycles, SelfImportIsACycle) {
    const Checked checked = check({{.path = "a", .text = "import a\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("a", 1)}));
    EXPECT_EQ(explained(checked), (Strings{"a:1:1+8: import cycle: `a` -> `a`"}));

    // An item that only this import binds names itself: the chain is silent.
    const Checked item = check({{.path = "a", .text = "import a.{x}\n"}});
    EXPECT_EQ(reported(item), (Diagnostics{cycle("a", 1)}));
    EXPECT_EQ(target_of(item, "a", "x"), "poisoned");
}

TEST(NamesCycles, ShortestCycleThroughTheLastModuleWins) {
    const Checked checked = check({{.path = "c", .text = "import a\nimport b\n"},
                                   {.path = "a", .text = "import b\n"},
                                   {.path = "b", .text = "import c\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("c", 2)}));
    EXPECT_EQ(explained(checked), (Strings{"c:2:1+8: import cycle: `c` -> `b` -> `c`",
                                           "b:1:1+8: the cycle continues here"}));
}

TEST(NamesCycles, TiesGoToTheFirstImportInSourceOrder) {
    const Checked checked = check({{.path = "c", .text = "import b\nimport a\n"},
                                   {.path = "a", .text = "import c\n"},
                                   {.path = "b", .text = "import c\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("c", 1)}));
    EXPECT_EQ(explained(checked), (Strings{"c:1:1+8: import cycle: `c` -> `b` -> `c`",
                                           "b:1:1+8: the cycle continues here"}));
}

TEST(NamesCycles, EachComponentIsReportedOnce) {
    const Checked checked = check({{.path = "a", .text = "import b\n"},
                                   {.path = "b", .text = "import a\n"},
                                   {.path = "c", .text = "import d\n"},
                                   {.path = "d", .text = "import c\nimport a\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("b", 1), cycle("d", 1)}));
}

TEST(NamesCycles, ReExportChainThroughACycleIsSilent) {
    const Checked checked = check({{.path = "a", .text = "pub import b.{x}\n"},
                                   {.path = "b", .text = "pub import a.{x}\n"},
                                   {.path = "main", .text = "import a.{x}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("b", 1)}));
    EXPECT_EQ(target_of(checked, "main", "x"), "poisoned");
    EXPECT_EQ(use_of(checked, "main", "x").outcome, nex::names::Outcome{nex::names::Failed{}});
}

// The edges are the imports, whether or not their items resolve; std.fs takes no part.
TEST(NamesCycles, ImportsWithFailedItemsStillMakeACycle) {
    const Checked checked = check({{.path = "a", .text = "import std.fs\nimport b.{gone}\n"},
                                   {.path = "b", .text = "import a.{missing}\n"}});
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("a", 2), cycle("b", 1), unresolved("b", 1)}));
}

// ----- A failed import poisons its binding, whichever module sorts first -----

namespace {

// The module that supplies a name through an import that fails, and the one that uses the name,
// under two pairs of names: the supplier sorts first, and it sorts last.
struct Naming {
    std::string_view supplier;
    std::string_view consumer;
};

constexpr std::array<Naming, 3> kNamings{Naming{.supplier = "a", .consumer = "b"},
                                         Naming{.supplier = "m", .consumer = "c"},
                                         Naming{.supplier = "z", .consumer = "k"}};

}  // namespace

// The reviewer's reproduction: the supplier's import fails and its binding is private, so the
// consumer's use is poisoned and says nothing.
TEST(NamesImports, ItemOfAFailedPrivateImportIsSilentWhicheverModuleSortsFirst) {
    for (const auto& [supplier_name, consumer_name] : kNamings) {
        const std::string supplier{supplier_name};
        const std::string consumer{consumer_name};
        const Checked checked =
            check({{.path = supplier, .text = "import gone.{x}\n"},
                   {.path = consumer, .text = std::format("import {}.{{x}}\n", supplier)}});
        EXPECT_EQ(reported(checked), (Diagnostics{unresolved(supplier, 1)}))
            << supplier << " supplies " << consumer;
        EXPECT_EQ(target_of(checked, consumer, "x"), "poisoned");
        EXPECT_EQ(use_of(checked, consumer, "x").outcome,
                  nex::names::Outcome{nex::names::Failed{}});
    }
}

TEST(NamesImports, QualifiedUseOfAFailedPrivateImportIsSilentWhicheverModuleSortsFirst) {
    for (const auto& [supplier_name, consumer_name] : kNamings) {
        const std::string supplier{supplier_name};
        const std::string consumer{consumer_name};
        const Checked checked = check(
            {{.path = supplier, .text = "import gone.{x}\n"},
             {.path = consumer,
              .text = std::format("import {}\nfn f() {{\n    {}.x()\n}}\n", supplier, supplier)}});
        EXPECT_EQ(reported(checked), (Diagnostics{unresolved(supplier, 1)}))
            << supplier << " supplies " << consumer;
    }
}

TEST(NamesImports, FailedPublicReExportIsSilentWhicheverModuleSortsFirst) {
    for (const auto& [supplier_name, consumer_name] : kNamings) {
        const std::string supplier{supplier_name};
        const std::string consumer{consumer_name};
        const Checked checked =
            check({{.path = supplier, .text = "pub import gone.{x}\n"},
                   {.path = consumer, .text = std::format("import {}.{{x}}\n", supplier)}});
        EXPECT_EQ(reported(checked), (Diagnostics{unresolved(supplier, 1)}))
            << supplier << " supplies " << consumer;
    }
}

// Each hop is private, and the first import fails: the one NX0301 is all that is said, whichever
// way the three modules sort.
TEST(NamesImports, ChainOfFailedPrivateImportsIsSilentInEveryOrderOfThreeModules) {
    constexpr std::array<std::array<std::string_view, 3>, 6> kOrders{{{"a", "b", "c"},
                                                                      {"a", "c", "b"},
                                                                      {"b", "a", "c"},
                                                                      {"b", "c", "a"},
                                                                      {"c", "a", "b"},
                                                                      {"c", "b", "a"}}};
    for (const auto& [first, second, third] : kOrders) {
        for (const std::string_view hop : {"import", "pub import"}) {
            const Checked checked = check(
                {{.path = std::string{first}, .text = "import gone.{x}\n"},
                 {.path = std::string{second}, .text = std::format("{} {}.{{x}}\n", hop, first)},
                 {.path = std::string{third}, .text = std::format("import {}.{{x}}\n", second)}});
            EXPECT_EQ(reported(checked), (Diagnostics{unresolved(std::string{first}, 1)}))
                << first << " " << second << " " << third << " " << hop;
            EXPECT_EQ(target_of(checked, third, "x"), "poisoned");
        }
    }
}

// A private import that is valid is still NX0302 for the consumer, with the binding as its related
// location, whichever of the three modules sorts first.
TEST(NamesImports, ValidPrivateImportIsNx0302WhicheverModuleSortsFirst) {
    constexpr std::array<std::array<std::string_view, 3>, 6> kOrders{{{"a", "b", "c"},
                                                                      {"a", "c", "b"},
                                                                      {"b", "a", "c"},
                                                                      {"b", "c", "a"},
                                                                      {"c", "a", "b"},
                                                                      {"c", "b", "a"}}};
    for (const auto& [origin, middle, consumer] : kOrders) {
        const Checked checked = check(
            {{.path = std::string{origin}, .text = "pub fn x() { }\n"},
             {.path = std::string{middle}, .text = std::format("import {}.{{x}}\n", origin)},
             {.path = std::string{consumer}, .text = std::format("import {}.{{x}}\n", middle)}});
        EXPECT_EQ(reported(checked), (Diagnostics{private_item(std::string{consumer}, 1)}))
            << origin << " " << middle << " " << consumer;
        EXPECT_EQ(explained(checked),
                  (Strings{std::format("{}:1:{}+1: `x` is private to module `{}`", consumer,
                                       10 + middle.size(), middle),
                           std::format("{}:1:{}+1: declared here without pub", middle,
                                       10 + origin.size())}))
            << origin << " " << middle << " " << consumer;
        EXPECT_EQ(target_of(checked, consumer, "x"), "poisoned");
    }
}

// A private declaration is NX0302 as before, and a poisoned binding next to it stays silent.
TEST(NamesImports, PrivateDeclarationAndFailedImportAreToldApartInOneSupplier) {
    for (const auto& [supplier_name, consumer_name] : kNamings) {
        const std::string supplier{supplier_name};
        const std::string consumer{consumer_name};
        const Checked checked =
            check({{.path = supplier, .text = "import gone.{y}\nfn x() { }\n"},
                   {.path = consumer, .text = std::format("import {}.{{x, y}}\n", supplier)}});
        // The diagnostics are in the order of the module paths.
        const Diagnostics expected =
            supplier < consumer ? Diagnostics{unresolved(supplier, 1), private_item(consumer, 1)}
                                : Diagnostics{private_item(consumer, 1), unresolved(supplier, 1)};
        EXPECT_EQ(reported(checked), expected) << supplier << " supplies " << consumer;
    }
}

// ----- Bad paths, cycle selection and private bindings in a cycle -----

// Both imports bind x and name no module. The first path is NX0301 once, the second binding is
// NX0303, and neither adds an edge.
TEST(NamesImports, DuplicateImportWithABadModulePathIsOneNx0301AndOneNx0303) {
    const Checked checked = check_one("import gone.x\nimport gone.x\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1), duplicate("main", 2)}));
    EXPECT_EQ(edges_of(checked), Strings{});
    EXPECT_EQ(use_of(checked, "main", "x", 0).outcome, nex::names::Outcome{nex::names::Failed{}});
    EXPECT_EQ(use_of(checked, "main", "x", 1).outcome, nex::names::Outcome{nex::names::Failed{}});

    // The same with a list: the bad path is one name, and each repeated item is a duplicate.
    const Checked list = check_one("import gone.{x, y}\nimport gone.{x, y}\n");
    EXPECT_EQ(reported(list),
              (Diagnostics{unresolved("main", 1), duplicate("main", 2), duplicate("main", 2)}));

    // A module that exists, and an item that does not, is the item's NX0301 and a duplicate.
    const Checked item = check({{.path = "main", .text = "import m.{nope}\nimport m.{nope}\n"},
                                {.path = "m", .text = ""}});
    EXPECT_EQ(reported(item), (Diagnostics{unresolved("main", 1), duplicate("main", 2)}));
    EXPECT_EQ(edges_of(item), (Strings{"main -> m", "main -> m"}));
}

// The last module of the second component imports a module of the first one before it imports
// its own component. The first component was measured before: the arc that leaves the second
// must not start its cycle, however near the module that it reaches is.
TEST(NamesCycles, AnEarlierImportThatLeavesTheComponentDoesNotStartTheCycle) {
    const Checked checked = check({{.path = "a", .text = "import b\n"},
                                   {.path = "b", .text = "import a\n"},
                                   {.path = "c", .text = "import d\n"},
                                   {.path = "d", .text = "import b\nimport c\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("b", 1), cycle("d", 2)}));
    EXPECT_EQ(explained(checked), (Strings{"b:1:1+8: import cycle: `b` -> `a` -> `b`",
                                           "a:1:1+8: the cycle continues here"}));
    // The report of d is the second diagnostic.
    ASSERT_EQ(checked.resolution.diagnostics.size(), 2U);
    const nex::Diagnostic& second = checked.resolution.diagnostics.back();
    EXPECT_EQ(second.message, "import cycle: `d` -> `c` -> `d`");
    ASSERT_EQ(second.related.size(), 1U);
    EXPECT_EQ(place(checked, std::get<nex::Span>(second.primary)), "d:2:1+8");
    EXPECT_EQ(place(checked, second.related.front().span), "c:1:1+8");
}

// Two shortest routes lead back to the last module; the one that its first import in source order
// starts is the one that is shown, not the one of the module that sorts first.
TEST(NamesCycles, TiesInsideTheShortestPathGoToTheFirstImportInSourceOrder) {
    const Checked checked = check({{.path = "a", .text = "import c\nimport b\n"},
                                   {.path = "b", .text = "import d\n"},
                                   {.path = "c", .text = "import d\n"},
                                   {.path = "d", .text = "import a\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{cycle("d", 1)}));
    EXPECT_EQ(explained(checked),
              (Strings{"d:1:1+8: import cycle: `d` -> `a` -> `c` -> `d`",
                       "a:1:1+8: the cycle continues here", "c:1:1+8: the cycle continues here"}));
    // The same package with the imports of a written the other way round.
    const Checked swapped = check({{.path = "a", .text = "import b\nimport c\n"},
                                   {.path = "b", .text = "import d\n"},
                                   {.path = "c", .text = "import d\n"},
                                   {.path = "d", .text = "import a\n"}});
    EXPECT_EQ(explained(swapped),
              (Strings{"d:1:1+8: import cycle: `d` -> `a` -> `b` -> `d`",
                       "a:1:1+8: the cycle continues here", "b:1:1+8: the cycle continues here"}));
}

namespace {

// Two modules of these names that import x from each other, and a third that uses it.
void expect_only_the_cycle(std::string_view first_name, std::string_view second_name) {
    const std::string first{first_name};
    const std::string second{second_name};
    const Checked checked =
        check({{.path = first, .text = std::format("import {}.{{x}}\n", second)},
               {.path = second, .text = std::format("import {}.{{x}}\n", first)},
               {.path = "outside",
                .text = std::format("import {}.{{x}}\nimport {}\n"
                                    "fn f() {{\n    x()\n    {}.x()\n}}\n",
                                    first, second, second)}});
    const std::string last = std::max(first, second);
    EXPECT_EQ(reported(checked), (Diagnostics{cycle(last, 1)})) << first << " " << second;
    EXPECT_EQ(target_of(checked, first, "x"), "poisoned");
    EXPECT_EQ(target_of(checked, second, "x"), "poisoned");
    EXPECT_EQ(target_of(checked, "outside", "x"), "poisoned");
    EXPECT_EQ(use_of(checked, "outside", "x", 1).outcome,
              nex::names::Outcome{nex::names::Failed{}});
}

}  // namespace

// Each module of a cycle imports x from the other one, privately. The bindings are poisoned, as
// those of a pub chain are, so the cycle is the only thing reported, whatever the modules are
// called and whoever uses x.
TEST(NamesCycles, PrivateImportBindingsInsideABindingChainCycleAreSilentApartFromTheCycle) {
    for (const auto& [first_name, second_name] :
         {std::pair<std::string_view, std::string_view>{"a", "b"}, {"m", "c"}, {"z", "k"}}) {
        expect_only_the_cycle(first_name, second_name);
    }
}
